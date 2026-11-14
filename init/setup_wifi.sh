#!/vendor/bin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# The QCA6174 comes up with the address in its calibration data, which is not
# the address of the phone: that one is in wlan_mac.bin on the persist partition.

mac=$(sed -n 's/^Intf0MacAddress=\([0-9A-Fa-f]\{12\}\).*/\1/p' /mnt/vendor/persist/wlan_mac.bin)
[ -n "$mac" ] || exit 0
mac=$(echo "$mac" | sed 's/../&:/g; s/:$//')

i=0
while [ ! -e /sys/class/net/wlan0 ]; do
    i=$((i + 1))
    [ $i -gt 120 ] && exit 1
    sleep 0.5
done

ifconfig wlan0 hw ether "$mac"
