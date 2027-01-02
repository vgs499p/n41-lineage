# What every device of the platform has. A device's own makefile adds its audio.primary and audio
# policy, motion sensors, screen density and modem, and the vibrator (vibrator/) if it has one.
PRODUCT_SHIPPING_API_LEVEL := 31
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false
PRODUCT_CHARACTERISTICS := default
PRODUCT_AAPT_CONFIG := normal

$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)

# Graphics
PRODUCT_PACKAGES += \
    android.hardware.graphics.allocator@4.0-service.minigbm \
    android.hardware.graphics.mapper@4.0-impl.minigbm \
    android.hardware.graphics.composer@2.4-service \
    gralloc.minigbm \
    hwcomposer.drm_minigbm

PRODUCT_COPY_FILES += \
    $(call find-copy-subdir-files,*.so,vendor/apple-mesa/lib,$(TARGET_COPY_OUT_VENDOR)/lib)

# OpenGL ES 2.0 is all these GPUs have. SurfaceFlinger composes into BGRA (5),
# the only order the display reads.
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.egl=mesa \
    ro.hardware.gralloc=minigbm \
    ro.hardware.hwcomposer=drm_minigbm \
    ro.opengles.version=131072 \
    ro.surface_flinger.default_composition_pixel_format=5 \
    ro.surface_flinger.supports_background_blur=0 \
    ro.surface_flinger.max_frame_buffer_acquired_buffers=3 \
    debug.renderengine.backend=gles \
    debug.hwui.renderer=skiagl

# Two cores and little memory: the first start is busy for minutes, and System UI misses the
# usual 20 s to start. Give everything three times as long before it counts as hung.
PRODUCT_VENDOR_PROPERTIES += ro.hw_timeout_multiplier=3

# Mainline Linux has no ashmem
PRODUCT_SYSTEM_PROPERTIES += sys.use_memfd=true

# Services Android does not start without
PRODUCT_PACKAGES += \
    android.hardware.audio.service \
    android.hardware.audio@7.0-impl \
    android.hardware.audio.effect@7.0-impl \
    audio.r_submix.default \
    android.hardware.gatekeeper@1.0-service.software \
    android.hardware.health@2.1-impl \
    android.hardware.health@2.1-service \
    android.hardware.keymaster@4.1-service \
    android.hardware.light-service.armv7 \
    android.hardware.power-service.example

AP := frameworks/av/services/audiopolicy/config
PRODUCT_COPY_FILES += \
    $(AP)/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    $(AP)/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml \
    $(AP)/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml \
    $(AP)/surround_sound_configuration_5_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/surround_sound_configuration_5_0.xml \
    frameworks/av/media/libeffects/data/audio_effects.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects.xml

PRODUCT_COPY_FILES += \
    device/apple/armv7/etc/init.armv7.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.armv7.rc \
    device/apple/armv7/etc/ueventd.rc:$(TARGET_COPY_OUT_VENDOR)/ueventd.rc \
    device/apple/armv7/etc/firmware-goes-here:$(TARGET_COPY_OUT_VENDOR)/firmware/README \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.xml

PRODUCT_COPY_FILES += \
    device/apple/armv7/seccomp/mediaextractor.policy:$(TARGET_COPY_OUT_VENDOR)/etc/seccomp_policy/mediaextractor.policy

# Time for a frame, 20 ms each for the app and for SurfaceFlinger. Over two refreshes in all, so
# apps get a fourth buffer: with three they waited for one, and drew every other refresh
PRODUCT_VENDOR_PROPERTIES += \
    debug.sf.use_phase_offsets_as_durations=1 \
    debug.sf.late.sf.duration=20000000 \
    debug.sf.late.app.duration=20000000 \
    debug.sf.early.sf.duration=20000000 \
    debug.sf.early.app.duration=20000000 \
    debug.sf.earlyGl.sf.duration=20000000 \
    debug.sf.earlyGl.app.duration=20000000

# Wi-Fi
PRODUCT_PACKAGES += \
    android.hardware.wifi@1.0-service \
    wificond \
    wpa_supplicant

PRODUCT_COPY_FILES += \
    external/wpa_supplicant_8/wpa_supplicant/wpa_supplicant_template.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf \
    device/apple/armv7/wifi/wpa_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant_overlay.conf \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml

PRODUCT_VENDOR_PROPERTIES += wifi.interface=wlan0

# Bluetooth (bluetooth/), with sound for headphones: Android encodes it, the chip only sends
PRODUCT_PACKAGES += \
    android.hardware.bluetooth@1.1-service.armv7 \
    android.hardware.bluetooth.audio@2.1-impl \
    audio.bluetooth.default

PRODUCT_COPY_FILES += \
    $(AP)/bluetooth_audio_policy_configuration_7_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration.xml \
    frameworks/native/data/etc/android.hardware.bluetooth.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth.xml \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml

# Cameras (camera/), found by this name
PRODUCT_VENDOR_PROPERTIES += ro.hardware.camera=armv7
PRODUCT_PACKAGES += \
    android.hardware.camera.provider@2.4-impl \
    android.hardware.camera.provider@2.4-service \
    camera.armv7

PRODUCT_COPY_FILES += \
    device/apple/armv7/camera/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml \
    frameworks/native/data/etc/android.hardware.camera.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.xml

# USB debugging asks on the screen for every computer but the one that installed Android, if that
# was chosen: the installer writes the choice and the key to /data.

DEVICE_PACKAGE_OVERLAYS += device/apple/armv7/overlay

# The Home button wakes the screen
PRODUCT_COPY_FILES += \
    device/apple/armv7/keys/gpio-keys.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/gpio-keys.kl
