# LineageOS 19.1 (Android 12L), Android Go, for the iPhone 5 (GSM): 1 GB of RAM.
# No telephony: the baseband has no Linux driver yet.
$(call inherit-product, $(SRC_TARGET_DIR)/product/go_defaults.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base.mk)
$(call inherit-product, device/apple/n41/device.mk)

PRODUCT_TYPE := go
$(call inherit-product, vendor/lineage/config/common_mini_tablet_wifionly.mk)

PRODUCT_NAME := lineage_n41
PRODUCT_DEVICE := n41
PRODUCT_BRAND := Apple
PRODUCT_MODEL := iPhone 5
PRODUCT_MANUFACTURER := Apple
