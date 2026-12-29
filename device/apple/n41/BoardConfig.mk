# Apple A6: two Swift cores, ARMv7 with NEON and VFPv4
TARGET_ARCH := arm
TARGET_ARCH_VARIANT := armv7-a-neon
# Swift is no Android variant. cortex-a9 asks for nothing Swift lacks.
TARGET_CPU_VARIANT := cortex-a9
TARGET_CPU_ABI := armeabi-v7a
TARGET_CPU_ABI2 := armeabi
# Linux dropped the 32-bit binder interface long ago; without this a 32-bit build uses it.
TARGET_USES_64_BIT_BINDER := true

TARGET_BOARD_PLATFORM := s5l8950x
TARGET_BOOTLOADER_BOARD_NAME := n41
TARGET_NO_BOOTLOADER := true
# m1n1 starts our own kernel and first stage (kernel/, initramfs/)
TARGET_NO_KERNEL := true
TARGET_NO_RECOVERY := true

# No loop mounts for system modules: saves memory
TARGET_FLATTEN_APEX := true

TARGET_USERIMAGES_USE_EXT4 := true
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 1610612736
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_VENDORIMAGE_PARTITION_SIZE := 268435456
TARGET_COPY_OUT_VENDOR := vendor
BOARD_FLASH_BLOCK_SIZE := 4096

# A real vendor image with a VNDK version: libcutils only uses memfd when
# ro.vndk.version is set, and mainline has no ashmem to fall back on.
BOARD_VNDK_VERSION := current
PRODUCT_FULL_TREBLE_OVERRIDE := true
DEVICE_MANIFEST_FILE := device/apple/n41/manifest.xml
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE := device/apple/n41/framework_matrix.xml
BOARD_VENDOR_SEPOLICY_DIRS += device/apple/n41/sepolicy

TARGET_USES_HWC2 := true
# The SGX543's Mesa is built on its own (mesa/) and copied in
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true

# Wi-Fi: BCM4334 with mainline's brcmfmac (wifi/). BOARD_WLAN_DEVICE stays unset: it
# only picks a chip maker's HAL, and the default one makes the Wi-Fi service refuse to start.
LIB_WIFI_HAL := libwifi-hal-n41
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := lib_driver_cmd_n41
# No hotspot yet
WIFI_HIDL_FEATURE_DISABLE_AP := true

MALLOC_SVELTE := true
