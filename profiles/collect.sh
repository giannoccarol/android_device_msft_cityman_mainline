#!/system/bin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Records on the phone the profiles of this folder: which code of each app runs
# when it starts and scrolls. The build compiles it (PRODUCT_DEX_PREOPT_PROFILE_DIR
# in device.mk). To be done again when the apps change: an old profile is not
# used, the build says "Profile out of date".
#
#   adb root; adb push collect.sh /data/local/tmp/; adb shell sh /data/local/tmp/collect.sh
#   adb pull /data/local/tmp/profs, then copy <package>.prof to <Module>.prof
#
# The screen has to be on and unlocked. Only the names of classes and methods of
# the apps are recorded, nothing of the user.

OUT=/data/local/tmp/profs
PROFMAN=/apex/com.android.art/bin/profman
mkdir -p $OUT

# Opens each app of the launcher, scrolls it and has it write its profile
cmd package query-activities --brief --user 0 -a android.intent.action.MAIN \
	-c android.intent.category.LAUNCHER | grep / | tr -d ' ' | sort -u > $OUT/launcher
while read -r activity <&3; do
	am start -W -n "$activity" > /dev/null 2>&1
	sleep 2
	input swipe 720 1900 720 900 200
	input swipe 720 900 720 1900 200
	sleep 1
	for pid in $(pidof "${activity%%/*}"); do kill -USR1 "$pid"; done
	sleep 1
	input keyevent KEYCODE_HOME
done 3< $OUT/launcher

# Joins the profile of these launches with the ones of the days before
for package in $(ls /data/misc/profiles/cur/0); do
	apk=$(pm path "$package" 2>/dev/null | head -n 1 | cut -d: -f2)
	case "$apk" in ""|/apex/*|/data/*) continue ;; esac
	set --
	for kind in cur/0 ref; do
		file=/data/misc/profiles/$kind/$package/primary.prof
		[ ! -s "$file" ] || set -- "$@" "--profile-file=$file"
	done
	[ $# -gt 0 ] || continue
	: > "$OUT/$package.prof"
	$PROFMAN "$@" --reference-profile-file="$OUT/$package.prof" --force-merge > /dev/null 2>&1
	echo "$package $(stat -c %s "$OUT/$package.prof") $apk"
done
