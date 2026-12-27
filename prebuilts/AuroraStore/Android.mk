# Aurora Store 4.8.6: apps from Google Play without a Google account. See README.md.
# Kept with the signature of AuroraOSS, so that it updates itself and the APK of their
# later releases installs over it: the build must not touch it. A normal app, with no
# privileged permission: Android asks before it installs something new.
LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := AuroraStore
LOCAL_MODULE_CLASS := APPS
LOCAL_MODULE_TAGS := optional
LOCAL_PRODUCT_MODULE := true
LOCAL_SRC_FILES := AuroraStore.apk
LOCAL_REPLACE_PREBUILT_APK_INSTALLED := $(LOCAL_PATH)/AuroraStore.apk
LOCAL_CERTIFICATE := PRESIGNED
LOCAL_DEX_PREOPT := false
LOCAL_OPTIONAL_USES_LIBRARIES := androidx.window.extensions androidx.window.sidecar
# The browser of the ROM is the one in browser/, not the one of LineageOS
LOCAL_OVERRIDES_PACKAGES := Jelly
include $(BUILD_PREBUILT)
