/*
 * GNSS HAL for the OnePlus 2: the modem's GNSS engine through QMI LOC.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#define LOG_TAG "gnss-qmi"

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Gnss.h"

using aidl::android::hardware::gnss::Gnss;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    auto gnss = ndk::SharedRefBase::make<Gnss>();
    oneplus2::gnss::LocClient::get().start(gnss.get());

    const std::string instance = std::string() + Gnss::descriptor + "/default";
    CHECK_EQ(AServiceManager_addService(gnss->asBinder().get(), instance.c_str()), STATUS_OK);

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
