/*
 * Copyright 2026 the n41-lineage authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The driver commands Android sends through wpa_supplicant. Vendor drivers take them as
 * private ioctls; brcmfmac has none, so the two that matter are done the standard way:
 * the country over nl80211 (it decides which channels are allowed) and the MAC address.
 */
#define LOG_TAG "wpa_supplicant"

#include <errno.h>
#include <linux/nl80211.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <log/log.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <netlink/netlink.h>

struct wpabuf;

static int set_country(const char *code)
{
	char alpha2[3] = { code[0], code[0] ? code[1] : 0, 0 };
	struct nl_sock *sk;
	struct nl_msg *msg = NULL;
	int family, ret = -1;

	if (!alpha2[0] || !alpha2[1])
		return -1;
	sk = nl_socket_alloc();
	if (!sk)
		return -1;
	if (genl_connect(sk) < 0)
		goto out;
	family = genl_ctrl_resolve(sk, "nl80211");
	msg = nlmsg_alloc();
	if (family < 0 || !msg)
		goto out;
	if (!genlmsg_put(msg, NL_AUTO_PID, NL_AUTO_SEQ, family, 0, 0,
			 NL80211_CMD_REQ_SET_REG, 0) ||
	    nla_put_string(msg, NL80211_ATTR_REG_ALPHA2, alpha2) < 0)
		goto out;
	if (nl_send_auto_complete(sk, msg) < 0)
		goto out;
	ret = nl_wait_for_ack(sk);
	if (ret > 0)
		ret = 0;
out:
	ALOGI("country %s: %d", alpha2, ret);
	if (msg)
		nlmsg_free(msg);
	nl_socket_free(sk);
	return ret;
}

static int get_mac(char *buf, size_t len)
{
	char mac[18] = "";
	FILE *f = fopen("/sys/class/net/wlan0/address", "re");
	int n;

	if (!f)
		return -1;
	n = fscanf(f, "%17s", mac);
	fclose(f);
	if (n != 1)
		return -1;
	n = snprintf(buf, len, "Macaddr = %s\n", mac);
	return n > 0 && (size_t)n < len ? n : -1;
}

int wpa_driver_nl80211_driver_cmd(void *priv, char *cmd, char *buf, size_t buf_len);
int wpa_driver_nl80211_driver_cmd(void *priv, char *cmd, char *buf, size_t buf_len)
{
	(void)priv;
	if (!strncasecmp(cmd, "COUNTRY ", 8))
		return set_country(cmd + 8);
	if (!strcasecmp(cmd, "MACADDR"))
		return get_mac(buf, buf_len);
	/* Power save, Bluetooth coexistence and packet filters are the firmware's own. */
	ALOGD("driver command not supported: %s", cmd);
	return -1;
}

int wpa_driver_set_p2p_noa(void *priv, uint8_t count, int start, int duration);
int wpa_driver_set_p2p_noa(void *priv, uint8_t count, int start, int duration)
{
	(void)priv; (void)count; (void)start; (void)duration;
	return 0;
}

int wpa_driver_get_p2p_noa(void *priv, uint8_t *buf, size_t len);
int wpa_driver_get_p2p_noa(void *priv, uint8_t *buf, size_t len)
{
	(void)priv; (void)buf; (void)len;
	return 0;
}

int wpa_driver_set_p2p_ps(void *priv, int legacy_ps, int opp_ps, int ctwindow);
int wpa_driver_set_p2p_ps(void *priv, int legacy_ps, int opp_ps, int ctwindow)
{
	(void)priv; (void)legacy_ps; (void)opp_ps; (void)ctwindow;
	return -1;
}

int wpa_driver_set_ap_wps_p2p_ie(void *priv, const struct wpabuf *beacon,
				 const struct wpabuf *proberesp, const struct wpabuf *assocresp);
int wpa_driver_set_ap_wps_p2p_ie(void *priv, const struct wpabuf *beacon,
				 const struct wpabuf *proberesp, const struct wpabuf *assocresp)
{
	(void)priv; (void)beacon; (void)proberesp; (void)assocresp;
	return 0;
}
