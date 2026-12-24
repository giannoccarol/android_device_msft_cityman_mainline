#!/bin/bash
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Builds libprotobuf-cpp-lite.so of this folder: protobuf as it was in Android
# 8.1, which the Widevine library of the phone was linked with. Its messages are
# compiled for that version, the ones that came later miss what they call.
#
#   git clone --depth 1 -b android-8.1.0_r1 https://android.googlesource.com/platform/external/protobuf
#   build-protobuf.sh <that folder> <Android tree> <NDK> <libprotobuf-cpp-lite.so>
#
# The headers and the C libraries come from the NDK; the C++ library is the one of
# the platform, as its names are not those of the NDK (std::__1, not std::__ndk1).

set -e
SRC=$1 TOP=$2 NDK=$3 OUT=$(realpath -m "$4")
CLANG=$(ls -d "$TOP"/prebuilts/clang/host/linux-x86/clang-r* | tail -n 1)
CXX_LIB=$CLANG/android_libc++/platform/arm
SYSROOT=$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot
OBJ=$(mktemp -d)
trap 'rm -rf "$OBJ"' EXIT
TARGET=(--target=armv7a-linux-androideabi33 "--sysroot=$SYSROOT")

cd "$SRC"
# The sources of libprotobuf-cpp-lite-defaults in Android.bp
sed -n '/name: "libprotobuf-cpp-lite-defaults"/,/\]/p' Android.bp | grep -o 'src/[^"]*\.cc' |
	xargs -P "$(nproc)" -I{} sh -c '"$0" "$@" -c {} -o '"$OBJ"'/$(basename {} .cc).o' \
		"$CLANG/bin/clang++" "${TARGET[@]}" -march=armv7-a -mthumb -O2 -fPIC -fno-rtti -fno-exceptions \
		-DGOOGLE_PROTOBUF_NO_RTTI -DANDROID -w -std=gnu++14 -nostdinc++ \
		-isystem "$CXX_LIB/include/c++/v1" -isystem "$CLANG/include/c++/v1" -Iandroid -Isrc
"$CLANG/bin/clang++" "${TARGET[@]}" -shared -nostdlib++ -fuse-ld=lld \
	-Wl,-soname,libprotobuf-cpp-lite-3.9.1-vendorcompat.so -Wl,--build-id=none -s \
	-o "$OUT" "$OBJ"/*.o "$CXX_LIB/lib/libc++.so" -llog
