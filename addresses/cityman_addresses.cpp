/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// Gives the Wi-Fi and Bluetooth controllers the addresses assigned to this
// phone, kept in the DPP partition. Without them both come up with the
// placeholder of their board data, the same on every phone. A phone with an
// empty DPP gets local addresses made from its serial number.
//
// The DPP names the model too: the one with two SIM slots has its property set
// here, and init.cityman_mainline.rc turns the second one on.

#define LOG_TAG "cityman_addresses"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>

using android::base::ReadFileToString;
using android::base::SetProperty;
using android::base::StringPrintf;
using android::base::Trim;
using android::base::unique_fd;
using android::base::WriteStringToFile;
using namespace std::chrono_literals;

namespace {

using Address = std::array<uint8_t, 6>;

constexpr char kDppPath[] = "/mnt/vendor/dpp/QCOM/";
constexpr char kProductPath[] = "/mnt/vendor/dpp/Nokia/product.dat";
constexpr char kDriverPath[] = "/sys/bus/pci/drivers/ath10k_pci/";
constexpr char kParameterPath[] = "/sys/module/ath10k_core/parameters/mac_addr";

std::string ToString(const Address& a) {
    return StringPrintf("%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
}

std::optional<Address> FromDpp(const std::string& name, size_t offset) {
    std::string content;
    if (!ReadFileToString(kDppPath + name, &content) || content.size() < offset + 6) {
        return std::nullopt;
    }
    Address a;
    std::copy_n(content.begin() + offset, a.size(), a.begin());
    bool blank = std::all_of(a.begin(), a.end(), [](uint8_t b) { return b == 0; });
    // Neither blank nor a group address, erased flash (all ones) included
    if (blank || (a[0] & 1)) return std::nullopt;
    return a;
}

// The line "TYPE: RM-1116" of the factory data: a Lumia 950 XL Dual SIM
bool HasTwoSims() {
    std::string content;
    if (!ReadFileToString(kProductPath, &content)) {
        PLOG(ERROR) << "Cannot read the model";
        return false;
    }
    size_t type = content.find("TYPE:");
    if (type == std::string::npos) return false;
    return content.substr(type, content.find_first_of("\r\n", type) - type).find("RM-1116") !=
           std::string::npos;
}

Address FromSerial(const std::string& serial, const std::string& salt) {
    uint64_t hash = 0xcbf29ce484222325;  // FNV-1a
    for (unsigned char c : serial + salt) {
        hash = (hash ^ c) * 0x100000001b3;
    }
    Address a{0x02};
    for (size_t i = 1; i < a.size(); i++) a[i] = hash >> (8 * i);
    return a;
}

// The driver takes the address when it probes, and it is built in: probe again
void SetWifi(const Address& address) {
    if (!WriteStringToFile(ToString(address), kParameterPath)) {
        PLOG(ERROR) << "Cannot write " << kParameterPath;
        return;
    }
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(kDriverPath, ec)) {
        const std::string device = entry.path().filename();
        if (device.find(':') == std::string::npos) continue;
        std::string current;
        if (ReadFileToString(entry.path() / "net/wlan0/address", &current) &&
            Trim(current) == ToString(address)) {
            return;
        }
        if (!WriteStringToFile(device, std::string(kDriverPath) + "unbind") ||
            !WriteStringToFile(device, std::string(kDriverPath) + "bind")) {
            PLOG(ERROR) << "Cannot probe " << device << " again";
        }
        return;
    }
    LOG(ERROR) << "No Wi-Fi device";
}

// Bluetooth management interface of the kernel, Documentation/networking of BlueZ
struct sockaddr_hci {
    sa_family_t family;
    uint16_t dev;
    uint16_t channel;
};

struct __attribute__((packed)) MgmtHeader {
    uint16_t opcode;
    uint16_t index;
    uint16_t len;
};

struct __attribute__((packed)) SetPublicAddress {
    MgmtHeader header;
    uint8_t address[6];
};

struct __attribute__((packed)) MgmtReply {
    MgmtHeader header;
    uint16_t opcode;
    uint8_t status;
    uint8_t data[512];
};

constexpr int kBtprotoHci = 1;
constexpr uint16_t kHciDevNone = 0xffff;
constexpr uint16_t kHciChannelControl = 3;
constexpr uint16_t kOpSetPublicAddress = 0x0039;
constexpr uint16_t kEvCmdComplete = 0x0001;
constexpr uint16_t kEvCmdStatus = 0x0002;
constexpr uint8_t kStatusInvalidIndex = 0x11;

// The status of the command, or -1
int SendPublicAddress(int fd, const Address& address) {
    SetPublicAddress cmd = {.header = {kOpSetPublicAddress, 0, sizeof(cmd.address)}};
    std::reverse_copy(address.begin(), address.end(), cmd.address);
    if (TEMP_FAILURE_RETRY(write(fd, &cmd, sizeof(cmd))) != sizeof(cmd)) return -1;

    pollfd pfd = {.fd = fd, .events = POLLIN};
    while (TEMP_FAILURE_RETRY(poll(&pfd, 1, 2000)) > 0) {
        MgmtReply reply;
        ssize_t n = TEMP_FAILURE_RETRY(read(fd, &reply, sizeof(reply)));
        if (n < static_cast<ssize_t>(offsetof(MgmtReply, data))) continue;
        if ((reply.header.opcode == kEvCmdComplete || reply.header.opcode == kEvCmdStatus) &&
            reply.opcode == kOpSetPublicAddress) {
            return reply.status;
        }
    }
    return -1;
}

void SetBluetooth(const Address& address) {
    unique_fd fd(socket(PF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, kBtprotoHci));
    sockaddr_hci sa = {.family = AF_BLUETOOTH, .dev = kHciDevNone, .channel = kHciChannelControl};
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) < 0) {
        PLOG(ERROR) << "Cannot open the Bluetooth management socket";
        return;
    }
    // The controller has no index while the driver sets it up
    int status = -1;
    for (int i = 0; i < 50; i++) {
        status = SendPublicAddress(fd, address);
        if (status != kStatusInvalidIndex) break;
        std::this_thread::sleep_for(100ms);
    }
    if (status != 0) LOG(ERROR) << "Bluetooth address refused, status " << status;
}

}  // namespace

// The argument is the serial number of the phone
int main(int argc, char** argv) {
    android::base::InitLogging(argv, android::base::KernelLogger);
    const std::string serial = argc > 1 ? argv[1] : "";

    if (HasTwoSims()) {
        LOG(INFO) << "Two SIM slots";
        SetProperty("ro.vendor.cityman.dual_sim", "true");
    }

    auto wifi = FromDpp("WLAN.PROVISION", 3);
    auto bluetooth = FromDpp("BT.PROVISION", 2);
    LOG(INFO) << "Wi-Fi address from the " << (wifi ? "DPP" : "serial number") << ", Bluetooth from the "
              << (bluetooth ? "DPP" : "serial number");

    std::thread thread([&] { SetBluetooth(bluetooth.value_or(FromSerial(serial, "bluetooth"))); });
    SetWifi(wifi.value_or(FromSerial(serial, "wifi")));
    thread.join();
    return 0;
}
