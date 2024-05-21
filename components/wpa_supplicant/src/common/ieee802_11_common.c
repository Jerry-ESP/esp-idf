/*
 * IEEE 802.11 Common routines
 * Copyright (c) 2002-2019, Jouni Malinen <j@w1.fi>
 *
 * This software may be distributed under the terms of the BSD license.
 * See README for more details.
 */

#include "includes.h"

#include "common.h"
#include "defs.h"
#include "ieee802_11_defs.h"
#include "ieee802_11_common.h"
#include "common/wpa_supplicant_i.h"

/**
 * get_ie - Fetch a specified information element from IEs buffer
 * @ies: Information elements buffer
 * @len: Information elements buffer length
 * @eid: Information element identifier (WLAN_EID_*)
 * Returns: Pointer to the information element (id field) or %NULL if not found
 *
 * This function returns the first matching information element in the IEs
 * buffer or %NULL in case the element is not found.
 */
const u8 * get_ie(const u8 *ies, size_t len, u8 eid)
{
	const struct element *elem;

	if (!ies)
		return NULL;

	for_each_element_id(elem, eid, ies, len)
		return &elem->id;

	return NULL;
}

int ieee802_11_ie_count(const u8 *ies, size_t ies_len)
{
	const struct element *elem;
	int count = 0;

	if (ies == NULL)
		return 0;

	for_each_element(elem, ies, ies_len)
		count++;

	return count;
}



const u8 * get_vendor_ie(const u8 *ies, size_t len, u32 vendor_type)
{
	const struct element *elem;

	for_each_element_id(elem, WLAN_EID_VENDOR_SPECIFIC, ies, len) {
		if (elem->datalen >= 4 &&
				vendor_type == WPA_GET_BE32(elem->data))
			return &elem->id;
	}

	return NULL;
}


size_t mbo_add_ie(u8 *buf, size_t len, const u8 *attr, size_t attr_len)
{
	/*
	 * MBO IE requires 6 bytes without the attributes: EID (1), length (1),
	 * OUI (3), OUI type (1).
	 */
	if (len < 6 + attr_len) {
		wpa_printf(MSG_DEBUG,
			   "MBO: Not enough room in buffer for MBO IE: buf len = %zu, attr_len = %zu",
			   len, attr_len);
		return 0;
	}

	*buf++ = WLAN_EID_VENDOR_SPECIFIC;
	*buf++ = attr_len + 4;
	WPA_PUT_BE24(buf, OUI_WFA);
	buf += 3;
	*buf++ = MBO_OUI_TYPE;
	os_memcpy(buf, attr, attr_len);

	return 6 + attr_len;
}

int ieee802_11_parse_candidate_list(const char *pos, u8 *nei_rep,
				    size_t nei_rep_len)
{
	u8 *nei_pos = nei_rep;
	const char *end;

	/*
	 * BSS Transition Candidate List Entries - Neighbor Report elements
	 * neighbor=<BSSID>,<BSSID Information>,<Operating Class>,
	 * <Channel Number>,<PHY Type>[,<hexdump of Optional Subelements>]
	 */
	while (pos) {
		u8 *nei_start;
		long int val;
		char *endptr, *tmp;

		pos = os_strstr(pos, " neighbor=");
		if (!pos)
			break;
		if (nei_pos + 15 > nei_rep + nei_rep_len) {
			wpa_printf(MSG_DEBUG,
				   "Not enough room for additional neighbor");
			return -1;
		}
		pos += 10;

		nei_start = nei_pos;
		*nei_pos++ = WLAN_EID_NEIGHBOR_REPORT;
		nei_pos++; /* length to be filled in */

		if (hwaddr_aton2(pos, nei_pos) < 0) {
			wpa_printf(MSG_DEBUG, "Invalid BSSID");
			return -1;
		}
		nei_pos += ETH_ALEN;
		pos += 17;
		if (*pos != ',') {
			wpa_printf(MSG_DEBUG, "Missing BSSID Information");
			return -1;
		}
		pos++;

		val = strtol(pos, &endptr, 0);
		WPA_PUT_LE32(nei_pos, val);
		nei_pos += 4;
		if (*endptr != ',') {
			wpa_printf(MSG_DEBUG, "Missing Operating Class");
			return -1;
		}
		pos = endptr + 1;

		*nei_pos++ = atoi(pos); /* Operating Class */
		pos = os_strchr(pos, ',');
		if (pos == NULL) {
			wpa_printf(MSG_DEBUG, "Missing Channel Number");
			return -1;
		}
		pos++;

		*nei_pos++ = atoi(pos); /* Channel Number */
		pos = os_strchr(pos, ',');
		if (pos == NULL) {
			wpa_printf(MSG_DEBUG, "Missing PHY Type");
			return -1;
		}
		pos++;

		*nei_pos++ = atoi(pos); /* PHY Type */
		end = os_strchr(pos, ' ');
		tmp = os_strchr(pos, ',');
		if (tmp && (!end || tmp < end)) {
			/* Optional Subelements (hexdump) */
			size_t len;

			pos = tmp + 1;
			end = os_strchr(pos, ' ');
			if (end)
				len = end - pos;
			else
				len = os_strlen(pos);
			if (nei_pos + len / 2 > nei_rep + nei_rep_len) {
				wpa_printf(MSG_DEBUG,
					   "Not enough room for neighbor subelements");
				return -1;
			}
			if (len & 0x01 ||
			    hexstr2bin(pos, nei_pos, len / 2) < 0) {
				wpa_printf(MSG_DEBUG,
					   "Invalid neighbor subelement info");
				return -1;
			}
			nei_pos += len / 2;
			pos = end;
		}

		nei_start[1] = nei_pos - nei_start - 2;
	}

	return nei_pos - nei_rep;
}

#ifdef CONFIG_SAE_PK
static int ieee802_11_parse_vendor_specific(struct wpa_supplicant *wpa_s, const struct element *elem, const u8* pos)
{
	u32 oui;
	oui = WPA_GET_BE24(pos);
	switch (oui) {
	case OUI_WFA:
		switch (pos[3]) {
		case SAE_PK_OUI_TYPE:
			wpa_s->sae_pk_elems.sae_pk_len = elem->datalen - 4;
			wpa_s->sae_pk_elems.sae_pk = (u8*)os_zalloc(sizeof(u8)*(elem->datalen-4));
			if (!wpa_s->sae_pk_elems.sae_pk) {
			    wpa_printf(MSG_EXCESSIVE, "Can not allocate memory for sae_pk");
			    return -1;
			}
			os_memcpy(wpa_s->sae_pk_elems.sae_pk, pos+4, elem->datalen-4);
			break;
		default:
			wpa_printf(MSG_EXCESSIVE, "Unknown WFA "
				"information element ignored "
				"(type=%d len=%lu)",
				pos[3], (unsigned long) elem->datalen);
			return -1;
		}
		break;
	default:
		 wpa_printf(MSG_EXCESSIVE, "unknown vendor specific "
			"information element ignored (vendor OUI "
			"%02x:%02x:%02x len=%lu)",
			pos[0], pos[1], pos[2], (unsigned long) elem->datalen);
		return -1;
	}

	return 0;
}

static int ieee802_11_parse_extension(struct wpa_supplicant *wpa_s, const struct element *elem, const u8* pos){
	// do not consider extension_id element len in datalen
	if (elem->datalen < 1) {
		wpa_printf(MSG_DEBUG,
			"short information element (Ext)");
		return -1;
	}
	u8 ext_id;
	ext_id = *pos++;
	switch (ext_id) {
	case WLAN_EID_EXT_FILS_KEY_CONFIRM:
		wpa_s->sae_pk_elems.fils_key_confirm_len = elem->datalen - 1;
		wpa_s->sae_pk_elems.fils_key_confirm = (u8*)os_zalloc(sizeof(u8)*(elem->datalen - 1));
		os_memcpy(wpa_s->sae_pk_elems.fils_key_confirm, pos, elem->datalen - 1);
		break;
	case WLAN_EID_EXT_FILS_PUBLIC_KEY:
		wpa_s->sae_pk_elems.fils_pk_len = elem->datalen - 1;
		wpa_s->sae_pk_elems.fils_pk = (u8*)os_zalloc(sizeof(u8)*(elem->datalen - 1));
		os_memcpy(wpa_s->sae_pk_elems.fils_pk, pos, elem->datalen - 1);
		break;
	default:
		wpa_printf(MSG_EXCESSIVE,
			"IEEE 802.11 element parsing ignored unknown element extension (ext_id=%u elen=%u)",
		   ext_id, (unsigned int) elem->datalen-1);
		return -1;
	}

	return 0;
}
#endif /* CONFIG_SAE_PK */

/**
 * ieee802_11_parse_elems - Parse information elements in management frames
 * @start: Pointer to the start of IEs
 * @len: Length of IE buffer in octets
 * @elems: Data structure for parsed elements
 * @show_errors: Whether to show parsing errors in debug log
 * Returns: Parsing result
 */
int ieee802_11_parse_elems(struct wpa_supplicant *wpa_s, const u8 *start, size_t len)
{
#if defined(CONFIG_RRM) || defined(CONFIG_WNM) || defined(CONFIG_SAE_PK)
	const struct element *elem;
	u8 unknown = 0;

	if (!start)
		return 0;

	for_each_element(elem, start, len) {
		u8 id = elem->id;
		const u8 *pos = elem->data;
		switch (id) {
#ifdef CONFIG_RRM
		case WLAN_EID_RRM_ENABLED_CAPABILITIES:
			os_memcpy(wpa_s->rrm_ie, pos, 5);
			wpa_s->rrm.rrm_used = true;
			break;
#endif
#ifdef CONFIG_SAE_PK
		case WLAN_EID_EXTENSION:
			if(ieee802_11_parse_extension(wpa_s, elem, pos) != 0){
				unknown++;
			}
			break;
		case WLAN_EID_VENDOR_SPECIFIC:
			if(ieee802_11_parse_vendor_specific(wpa_s, elem, pos) != 0){
				unknown++;
			}
			break;
#endif /*CONFIG_SAE_PK*/
#ifdef CONFIG_WNM
		case WLAN_EID_EXT_CAPAB:
			/* extended caps can go beyond 8 octacts but we aren't using them now */
			os_memcpy(wpa_s->extend_caps, pos, 5);
			break;
#endif
		default:
			break;

		}
	}
	if (unknown)
		return -1;

#endif /* defined(CONFIG_RRM) || defined(CONFIG_WNM) || defined(CONFIG_SAE_PK) */
	return 0;
}

struct wpabuf * ieee802_11_vendor_ie_concat(const u8 *ies, size_t ies_len,
					    u32 oui_type)
{
	struct wpabuf *buf;
	const struct element *elem, *found = NULL;

	for_each_element_id(elem, WLAN_EID_VENDOR_SPECIFIC, ies, ies_len) {
		if (elem->datalen >= 4 &&
				WPA_GET_BE32(elem->data) == oui_type) {
			found = elem;
			break;
		}
	}

	if (!found)
		return NULL; /* No specified vendor IE found */

	buf = wpabuf_alloc(ies_len);
	if (buf == NULL)
		return NULL;

	/*
	 * There may be multiple vendor IEs in the message, so need to
	 * concatenate their data fields.
	 */
	for_each_element_id(elem, WLAN_EID_VENDOR_SPECIFIC, ies, ies_len) {
		if (elem->datalen >= 4 && WPA_GET_BE32(elem->data) == oui_type)
			wpabuf_put_data(buf, elem->data + 4, elem->datalen - 4);
	}

	return buf;
}

int ieee802_11_ext_capab(const u8 *ie, unsigned int capab)
{
	if (!ie || ie[1] <= capab / 8)
		return 0;
	return !!(ie[2 + capab / 8] & BIT(capab % 8));
}

u8 get_operating_class(u8 chan, int sec_channel)
{
	u8 op_class = 0;

	if (chan >= 1 && chan < 14) {
		if (sec_channel == 1)
			op_class = 83;
		else if (sec_channel == -1)
			op_class = 84;
		else
			op_class = 81;
	}

	if (chan == 14)
		op_class = 82;

#if CONFIG_SOC_WIFI_SUPPORT_5G
	if (chan >= 36 && chan <= 48) {
		if (sec_channel == 1)
			op_class = 116;
		else if (sec_channel == -1)
			op_class = 117;
		else
			op_class = 115;
	}
	if (chan >= 52 && chan <= 64) {
		if (sec_channel == 1)
			op_class = 119;
		else if (sec_channel == -1)
			op_class = 120;
		else
			op_class = 118;
	}
	if (chan >= 149 && chan <= 177) {
		if (sec_channel == 1)
			op_class = 126;
		else if (sec_channel == -1)
			op_class = 127;
		else
			op_class = 125;
	}
	if (chan >= 100 && chan <= 144) {
		if (sec_channel == 1)
			op_class = 122;
		else if (sec_channel == -1)
			op_class = 123;
		else
			op_class = 121;
	}
#endif

	return op_class;
}

enum hostapd_hw_mode
ieee80211_freq_to_channel_ext(unsigned int freq, int sec_channel,
                              enum oper_chan_width chanwidth,
                              u8 *op_class, u8 *channel)
{
        u8 vht_opclass;

        /* TODO: more operating classes */

        if (sec_channel > 1 || sec_channel < -1)
                return NUM_HOSTAPD_MODES;

        if (freq >= 2412 && freq <= 2472) {
                if ((freq - 2407) % 5)
                        return NUM_HOSTAPD_MODES;

                if (chanwidth)
                        return NUM_HOSTAPD_MODES;

                /* 2.407 GHz, channels 1..13 */
                if (sec_channel == 1)
                        *op_class = 83;
                else if (sec_channel == -1)
                        *op_class = 84;
                else
                        *op_class = 81;

                *channel = (freq - 2407) / 5;

                return HOSTAPD_MODE_IEEE80211G;
        }

        if (freq == 2484) {
                if (sec_channel || chanwidth)
                        return NUM_HOSTAPD_MODES;

                *op_class = 82; /* channel 14 */
                *channel = 14;

                return HOSTAPD_MODE_IEEE80211B;
        }

        if (freq >= 4900 && freq < 5000) {
                if ((freq - 4000) % 5)
                        return NUM_HOSTAPD_MODES;
                *channel = (freq - 4000) / 5;
                *op_class = 0; /* TODO */
                return HOSTAPD_MODE_IEEE80211A;
        }
        switch (chanwidth) {
        case CONF_OPER_CHWIDTH_80MHZ:
                vht_opclass = 128;
                break;
        case CONF_OPER_CHWIDTH_160MHZ:
                vht_opclass = 129;
                break;
        case CONF_OPER_CHWIDTH_80P80MHZ:
                vht_opclass = 130;
                break;
        default:
                vht_opclass = 0;
                break;
        }

        /* 5 GHz, channels 36..48 */
        if (freq >= 5180 && freq <= 5240) {
                if ((freq - 5000) % 5)
                        return NUM_HOSTAPD_MODES;

                if (vht_opclass)
                        *op_class = vht_opclass;
                else if (sec_channel == 1)
                        *op_class = 116;
                else if (sec_channel == -1)
                        *op_class = 117;
                else
                        *op_class = 115;

                *channel = (freq - 5000) / 5;

                return HOSTAPD_MODE_IEEE80211A;
        }

        /* 5 GHz, channels 52..64 */
        if (freq >= 5260 && freq <= 5320) {
                if ((freq - 5000) % 5)
                        return NUM_HOSTAPD_MODES;

                if (vht_opclass)
                        *op_class = vht_opclass;
                else if (sec_channel == 1)
                        *op_class = 119;
                else if (sec_channel == -1)
                        *op_class = 120;
                else
                        *op_class = 118;

                *channel = (freq - 5000) / 5;

                return HOSTAPD_MODE_IEEE80211A;
        }
       /* 5 GHz, channels 149..177 */
        if (freq >= 5745 && freq <= 5885) {
                if ((freq - 5000) % 5)
                        return NUM_HOSTAPD_MODES;

                if (vht_opclass)
                        *op_class = vht_opclass;
                else if (sec_channel == 1)
                        *op_class = 126;
                else if (sec_channel == -1)
                        *op_class = 127;
                else if (freq <= 5805)
                        *op_class = 124;
                else
                        *op_class = 125;

                *channel = (freq - 5000) / 5;

                return HOSTAPD_MODE_IEEE80211A;
        }

        /* 5 GHz, channels 100..144 */
        if (freq >= 5500 && freq <= 5720) {
                if ((freq - 5000) % 5)
                        return NUM_HOSTAPD_MODES;

                if (vht_opclass)
                        *op_class = vht_opclass;
                else if (sec_channel == 1)
                        *op_class = 122;
                else if (sec_channel == -1)
                        *op_class = 123;
                else
                        *op_class = 121;

                *channel = (freq - 5000) / 5;

                return HOSTAPD_MODE_IEEE80211A;
        }

        if (freq >= 5000 && freq < 5900) {
                if ((freq - 5000) % 5)
                        return NUM_HOSTAPD_MODES;
                *channel = (freq - 5000) / 5;
                *op_class = 0; /* TODO */
                return HOSTAPD_MODE_IEEE80211A;
        }
        if (freq > 5950 && freq <= 7115) {
                if ((freq - 5950) % 5)
                        return NUM_HOSTAPD_MODES;

                switch (chanwidth) {
                case CONF_OPER_CHWIDTH_80MHZ:
                        *op_class = 133;
                        break;
                case CONF_OPER_CHWIDTH_160MHZ:
                        *op_class = 134;
                        break;
                case CONF_OPER_CHWIDTH_80P80MHZ:
                        *op_class = 135;
                        break;
                case CONF_OPER_CHWIDTH_320MHZ:
                        *op_class = 137;
                        break;
                default:
                        if (sec_channel)
                                *op_class = 132;
                        else
                                *op_class = 131;
                        break;
                }

                *channel = (freq - 5950) / 5;
                return HOSTAPD_MODE_IEEE80211A;
        }

        if (freq == 5935) {
                *op_class = 136;
                *channel = (freq - 5925) / 5;
                return HOSTAPD_MODE_IEEE80211A;
        }

                /* 56.16 GHz, channel 1..6 */
        if (freq >= 56160 + 2160 * 1 && freq <= 56160 + 2160 * 6) {
                if (sec_channel)
                        return NUM_HOSTAPD_MODES;

                switch (chanwidth) {
                case CONF_OPER_CHWIDTH_USE_HT:
                case CONF_OPER_CHWIDTH_2160MHZ:
                        *channel = (freq - 56160) / 2160;
                        *op_class = 180;
                        break;
                case CONF_OPER_CHWIDTH_4320MHZ:
                        /* EDMG channels 9 - 13 */
                        if (freq > 56160 + 2160 * 5)
                                return NUM_HOSTAPD_MODES;

                        *channel = (freq - 56160) / 2160 + 8;
                        *op_class = 181;
                        break;
                case CONF_OPER_CHWIDTH_6480MHZ:
                        /* EDMG channels 17 - 20 */
                        if (freq > 56160 + 2160 * 4)
                                return NUM_HOSTAPD_MODES;

                        *channel = (freq - 56160) / 2160 + 16;
                        *op_class = 182;
                        break;
                case CONF_OPER_CHWIDTH_8640MHZ:
                        /* EDMG channels 25 - 27 */
                        if (freq > 56160 + 2160 * 3)
                                return NUM_HOSTAPD_MODES;

                        *channel = (freq - 56160) / 2160 + 24;
                        *op_class = 183;
                        break;
                default:
                        return NUM_HOSTAPD_MODES;
                }

                return HOSTAPD_MODE_IEEE80211AD;
        }

        return NUM_HOSTAPD_MODES;
}

enum hostapd_hw_mode ieee80211_freq_to_chan(int freq, u8 *channel)
{
        u8 op_class;

        return ieee80211_freq_to_channel_ext(freq, 0, CONF_OPER_CHWIDTH_USE_HT,
                                             &op_class, channel);
}

int ieee80211_chan_to_freq_global(u8 op_class, u8 chan)
{
        /* Table E-4 in IEEE Std 802.11-2020 - Global operating classes */
        switch (op_class) {
        case 81:
                /* channels 1..13 */
                if (chan < 1 || chan > 13)
                        return -1;
                return 2407 + 5 * chan;
        case 82:
                /* channel 14 */
                if (chan != 14)
                        return -1;
                return 2414 + 5 * chan;
        case 83: /* channels 1..9; 40 MHz */
        case 84: /* channels 5..13; 40 MHz */
                if (chan < 1 || chan > 13)
                        return -1;
                return 2407 + 5 * chan;
        case 115: /* channels 36,40,44,48; indoor only */
        case 116: /* channels 36,44; 40 MHz; indoor only */
        case 117: /* channels 40,48; 40 MHz; indoor only */
        case 118: /* channels 52,56,60,64; dfs */
        case 119: /* channels 52,60; 40 MHz; dfs */
        case 120: /* channels 56,64; 40 MHz; dfs */
                if (chan < 36 || chan > 64)
                        return -1;
                return 5000 + 5 * chan;
        case 121: /* channels 100-144 */
        case 122: /* channels 100-140; 40 MHz */
        case 123: /* channels 104-144; 40 MHz */
                if (chan < 100 || chan > 144)
                        return -1;
                return 5000 + 5 * chan;
        case 124: /* channels 149,153,157,161 */
                if (chan < 149 || chan > 161)
                        return -1;
                return 5000 + 5 * chan;
        case 125: /* channels 149,153,157,161,165,169,173,177 */
        case 126: /* channels 149,157,165,173; 40 MHz */
        case 127: /* channels 153,161,169,177; 40 MHz */
                if (chan < 149 || chan > 177)
                        return -1;
                return 5000 + 5 * chan;
        case 128: /* center freqs 42, 58, 106, 122, 138, 155, 171; 80 MHz */
        case 130: /* center freqs 42, 58, 106, 122, 138, 155, 171; 80 MHz */
                if (chan < 36 || chan > 177)
                        return -1;
                return 5000 + 5 * chan;
        case 129: /* center freqs 50, 114, 163; 160 MHz */
                if (chan < 36 || chan > 177)
                        return -1;
                return 5000 + 5 * chan;
        case 131: /* UHB channels, 20 MHz: 1, 5, 9.. */
        case 132: /* UHB channels, 40 MHz: 3, 11, 19.. */
        case 133: /* UHB channels, 80 MHz: 7, 23, 39.. */
        case 134: /* UHB channels, 160 MHz: 15, 47, 79.. */
        case 135: /* UHB channels, 80+80 MHz: 7, 23, 39.. */
        case 137: /* UHB channels, 320 MHz: 31, 63, 95, 127, 159, 191 */
                if (chan < 1 || chan > 233)
                        return -1;
                return 5950 + chan * 5;
        case 136: /* UHB channels, 20 MHz: 2 */
                if (chan == 2)
                        return 5935;
                return -1;
        case 180: /* 60 GHz band, channels 1..8 */
                if (chan < 1 || chan > 8)
                        return -1;
                return 56160 + 2160 * chan;
        case 181: /* 60 GHz band, EDMG CB2, channels 9..15 */
                if (chan < 9 || chan > 15)
                        return -1;
                return 56160 + 2160 * (chan - 8);
        case 182: /* 60 GHz band, EDMG CB3, channels 17..22 */
                if (chan < 17 || chan > 22)
                        return -1;
                return 56160 + 2160 * (chan - 16);
        case 183: /* 60 GHz band, EDMG CB4, channel 25..29 */
                if (chan < 25 || chan > 29)
                        return -1;
                return 56160 + 2160 * (chan - 24);
        default:
                return -1;
        }
}
