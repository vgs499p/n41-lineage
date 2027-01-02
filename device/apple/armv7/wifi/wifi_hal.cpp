/*
 * Copyright 2026 the n41-lineage authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The part of Android's Wi-Fi HAL that is left to the vendor, for a mainline cfg80211
 * driver (brcmfmac). Scanning and connecting go through wificond and wpa_supplicant over
 * nl80211; this only tells Android which interface exists. Everything not set here keeps
 * the "not supported" stub it came with.
 */
#define LOG_TAG "wifi-hal-armv7"

#include <errno.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mutex>

#include <hardware_legacy/wifi_hal.h>
#include <log/log.h>

struct wifi_interface_info {
    const char* name;
};

struct wifi_info {
    wifi_interface_info wlan{"wlan0"};
    wifi_interface_handle ifaces[1]{&wlan};
    int stop_fd = -1;
    std::mutex lock;
    wifi_cleaned_up_handler stopped = nullptr;
};

namespace {

wifi_error initialize(wifi_handle* handle) {
    if (!handle) return WIFI_ERROR_INVALID_ARGS;
    auto* info = new wifi_info;
    if (!if_nametoindex(info->wlan.name)) {
        ALOGE("no %s: the driver found no chip or no firmware", info->wlan.name);
        delete info;
        return WIFI_ERROR_NOT_AVAILABLE;
    }
    info->stop_fd = eventfd(0, EFD_CLOEXEC);
    if (info->stop_fd < 0) {
        ALOGE("eventfd: %s", strerror(errno));
        delete info;
        return WIFI_ERROR_UNKNOWN;
    }
    *handle = info;
    return WIFI_SUCCESS;
}

// There are no vendor events; Android still wants a thread that lives until wifi_cleanup.
void event_loop(wifi_handle handle) {
    uint64_t n;
    while (read(handle->stop_fd, &n, sizeof(n)) < 0 && errno == EINTR) {
    }
    wifi_cleaned_up_handler stopped;
    {
        std::lock_guard<std::mutex> guard(handle->lock);
        stopped = handle->stopped;
    }
    if (stopped) stopped(handle);
    close(handle->stop_fd);
    delete handle;
}

void cleanup(wifi_handle handle, wifi_cleaned_up_handler handler) {
    // Held until after the write, so that event_loop cannot free the handle under it.
    std::lock_guard<std::mutex> guard(handle->lock);
    handle->stopped = handler;
    const uint64_t one = 1;
    if (write(handle->stop_fd, &one, sizeof(one)) < 0) ALOGE("stop: %s", strerror(errno));
}

wifi_error get_ifaces(wifi_handle handle, int* num, wifi_interface_handle** ifaces) {
    if (!handle || !num || !ifaces) return WIFI_ERROR_INVALID_ARGS;
    *num = 1;
    *ifaces = handle->ifaces;
    return WIFI_SUCCESS;
}

wifi_error get_iface_name(wifi_interface_handle iface, char* name, size_t size) {
    if (!iface || !name) return WIFI_ERROR_INVALID_ARGS;
    return strlcpy(name, iface->name, size) < size ? WIFI_SUCCESS : WIFI_ERROR_INVALID_ARGS;
}

wifi_error get_features(wifi_interface_handle iface, feature_set* set) {
    if (!iface || !set) return WIFI_ERROR_INVALID_ARGS;
    *set = WIFI_FEATURE_INFRA | WIFI_FEATURE_INFRA_5G;
    return WIFI_SUCCESS;
}

wifi_error driver_info(wifi_interface_handle iface, ethtool_drvinfo* info) {
    if (!iface) return WIFI_ERROR_INVALID_ARGS;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return WIFI_ERROR_UNKNOWN;
    ifreq req = {};
    memset(info, 0, sizeof(*info));
    info->cmd = ETHTOOL_GDRVINFO;
    strlcpy(req.ifr_name, iface->name, sizeof(req.ifr_name));
    req.ifr_data = reinterpret_cast<char*>(info);
    int ret = ioctl(fd, SIOCETHTOOL, &req);
    close(fd);
    return ret < 0 ? WIFI_ERROR_UNKNOWN : WIFI_SUCCESS;
}

wifi_error get_firmware_version(wifi_interface_handle iface, char* buf, int size) {
    ethtool_drvinfo info;
    if (!buf || size <= 0) return WIFI_ERROR_INVALID_ARGS;
    wifi_error err = driver_info(iface, &info);
    if (err == WIFI_SUCCESS) snprintf(buf, size, "%.*s", (int)sizeof(info.fw_version), info.fw_version);
    return err;
}

wifi_error get_driver_version(wifi_interface_handle iface, char* buf, int size) {
    ethtool_drvinfo info;
    if (!buf || size <= 0) return WIFI_ERROR_INVALID_ARGS;
    wifi_error err = driver_info(iface, &info);
    if (err == WIFI_SUCCESS)
        snprintf(buf, size, "%.*s %.*s", (int)sizeof(info.driver), info.driver,
                 (int)sizeof(info.version), info.version);
    return err;
}

}  // namespace

wifi_error init_wifi_vendor_hal_func_table(wifi_hal_fn* fn) {
    if (!fn) return WIFI_ERROR_INVALID_ARGS;
    fn->wifi_initialize = initialize;
    fn->wifi_cleanup = cleanup;
    fn->wifi_event_loop = event_loop;
    fn->wifi_get_ifaces = get_ifaces;
    fn->wifi_get_iface_name = get_iface_name;
    fn->wifi_get_supported_feature_set = get_features;
    fn->wifi_get_firmware_version = get_firmware_version;
    fn->wifi_get_driver_version = get_driver_version;
    return WIFI_SUCCESS;
}
