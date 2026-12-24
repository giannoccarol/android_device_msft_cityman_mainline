#!/vendor/bin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Bring-up only: leaves a boot that hangs without USB. The kernel log stays in
# ramoops, the system log in pmsg; both are read from TWRP.

# The first start after an update compiles the apps of the user
sleep 1200
[ "$(getprop sys.boot_completed)" = 1 ] && exit 0
state=$(cat /sys/class/udc/*/state 2>/dev/null)
echo "cityman_bootguard: boot not completed after 1200 s, udc: $state" > /dev/kmsg
[ "$state" = configured ] && exit 0
echo "cityman_bootguard: no USB host, rebooting" > /dev/kmsg
setprop sys.powerctl reboot,recovery
sleep 30
echo b > /proc/sysrq-trigger
