/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The driver commands of Android in wpa_supplicant and hostapd, for a driver
 * with plain nl80211. Without a library of this kind they all fail, the country
 * among them: the kernel keeps the channels that are open everywhere, and no
 * access point can use the 5 GHz band.
 */

#include "includes.h"

#include "common.h"
#include "linux_ioctl.h"
#include "driver_nl80211.h"

int wpa_driver_nl80211_driver_cmd(void *priv, char *cmd, char *buf, size_t buf_len)
{
	struct i802_bss *bss = priv;
	u8 addr[ETH_ALEN];

	if (os_strncasecmp(cmd, "COUNTRY ", 8) == 0 && os_strlen(cmd) == 10)
		return wpa_driver_nl80211_ops.set_country(priv, cmd + 8);

	if (os_strcasecmp(cmd, "MACADDR") == 0) {
		if (linux_get_ifhwaddr(bss->drv->global->ioctl_sock, bss->ifname, addr))
			return -1;
		return os_snprintf(buf, buf_len, "Macaddr = " MACSTR "\n", MAC2STR(addr));
	}

	/*
	 * The others set up what the firmware does by itself: Bluetooth
	 * coexistence, packet filters and power saving with the screen off
	 */
	return 0;
}

int wpa_driver_set_p2p_noa(void *priv, u8 count, int start, int duration)
{
	return -1;
}

int wpa_driver_get_p2p_noa(void *priv, u8 *buf, size_t len)
{
	return 0;
}

int wpa_driver_set_p2p_ps(void *priv, int legacy_ps, int opp_ps, int ctwindow)
{
	return -1;
}

int wpa_driver_set_ap_wps_p2p_ie(void *priv, const struct wpabuf *beacon,
				 const struct wpabuf *proberesp,
				 const struct wpabuf *assocresp)
{
	return 0;
}
