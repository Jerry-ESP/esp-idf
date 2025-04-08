/*
 * SPDX-FileCopyrightText: 2020-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_wifi.h"
#include "esp_check.h"
#include "esp_nan_usd.h"
#include "common/nan_de.h"
#include "esp_wifi_driver.h"
#include "common/ieee802_11_common.h"
#include "utils/eloop.h"

struct nan_de *g_nan_de = NULL;

#define GLOBAL_OPERATING_CLASS_81 81
#define ESP_USD_SUBSCRIBE_DEFAULT_PARAMS() { \
    .active = false, \
    .ttl = 0, \
    .freq = NAN_USD_DEFAULT_FREQ, \
    .query_period = 0, \
};

#define ESP_USD_PUBLISH_DEFAULT_PARAMS() { \
    .unsolicited = true, \
    .solicited = true, \
    .ttl = 100, \
    .fsd = true, \
    .freq = NAN_USD_DEFAULT_FREQ, \
    .freq_list = NULL, \
};

static const char *nan_reason_txt(enum nan_de_reason reason)
{
    switch (reason) {
    case NAN_DE_REASON_TIMEOUT:
        return "timeout";
    case NAN_DE_REASON_USER_REQUEST:
        return "user-request";
    case NAN_DE_REASON_FAILURE:
        return "failure";
    }

    return "unknown";
}

static void nan_de_tx_event_handler(void *arg, esp_event_base_t event_base,
                                    int32_t event_id, void *event_data)
{
    if (event_id == WIFI_EVENT_ACTION_TX_STATUS) {
        wifi_event_action_tx_status_t *evt = (wifi_event_action_tx_status_t *)event_data;
        if (evt->status == WIFI_ACTION_TX_DONE) {
            int freq = ieee80211_chan_to_freq_global(GLOBAL_OPERATING_CLASS_81, evt->channel);
            if (freq == -1) {
                wpa_printf(MSG_ERROR, "Invalid channel received from Action Tx handler");
                return;
            }
            nan_de_tx_status(g_nan_de, freq, NULL);
        } else if (evt->status == WIFI_ACTION_TX_DURATION_COMPLETED) {
            nan_de_tx_wait_ended(g_nan_de);
        }
    } else if (event_id == WIFI_EVENT_ROC_DONE) {
        wifi_event_roc_done_t *evt = (wifi_event_roc_done_t *)event_data;
        int freq = ieee80211_chan_to_freq_global(GLOBAL_OPERATING_CLASS_81, evt->channel);
        if (freq == -1) {
            wpa_printf(MSG_ERROR, "Invalid channel received from ROC done handler");
        }
        nan_de_listen_ended(g_nan_de, freq);
    }
}

#define NAN_CATEGORY_CODE  0x04  // Public Action Frame category
#define NAN_PUBLIC_ACTION  0x09  // NAN Public Action Field
#define NAN_OUI            { 0x50, 0x6F, 0x9A }  // Wi-Fi Alliance OUI
#define NAN_OUI_TYPE       0x13  // NAN Service Discovery Frame type
int esp_nan_de_rx_action(uint8_t *hdr, uint8_t *payload, size_t len, uint8_t channel)
{
    struct ieee80211_hdr *rx_hdr = (struct ieee80211_hdr *)hdr;
    int freq;
    uint8_t expected_oui[3] = NAN_OUI;

    if (len < 6) {
        /* Frame too short for NAN-SDF frame */
        return 0;
    }
    /* NAN SDF
     * Category code - 1 byte
     * Public Action - 1 byte
     * OUI - 3 bytes
     * WFA subtype - 1 byte
     * NAN PROTOCOL - Variable */

    uint8_t category = payload[0];
    uint8_t public_action = payload[1];
    uint8_t oui[3] = { payload[2], payload[3], payload[4] };
    uint8_t oui_type = payload[5];

    if (category == NAN_CATEGORY_CODE &&
            public_action == NAN_PUBLIC_ACTION &&
            memcmp(oui, expected_oui, 3) == 0 &&
            oui_type == NAN_OUI_TYPE) {
        /* Received a valid NAN Service Discovery Frame */
    } else {
        /* Frame is not a NAN SDF frame */
        return 0;
    }

    payload += 1 + 1 + 3 + 1;

    freq = ieee80211_chan_to_freq_global(GLOBAL_OPERATING_CLASS_81, channel);
    if (freq == -1) {
        wpa_printf(MSG_ERROR, "Invalid channel from Rx action frame");
        return -1;
    }

    nan_de_rx_sdf(g_nan_de, rx_hdr->addr2, rx_hdr->addr3, freq, payload, len - 6);
    return 0;
}

static int esp_nan_de_tx(void *ctx, unsigned int freq, unsigned int wait_time,
                         const u8 *dst, const u8 *src, const  u8 *bssid,
                         const struct wpabuf *buf)
{
    int buf_len = buf->used;
    enum hostapd_hw_mode mode;

    wifi_action_tx_req_t *req = os_zalloc(sizeof(*req) + buf_len);
    if (!req) {
        wpa_printf(MSG_ERROR, "Allocation for tx request failed");
        return ESP_FAIL;
    }

    req->ifx = WIFI_IF_STA;
    req->type = WIFI_OFFCHAN_TX_REQ;
    req->wait_time_ms = wait_time;
    memcpy(req->dest_mac, dst, ETH_ALEN);
    req->no_ack = false;
    req->data_len = buf_len;
    req->rx_cb = esp_nan_de_rx_action;
    memcpy(req->data, buf->buf, buf_len);

    mode = ieee80211_freq_to_chan(freq, &req->channel);
    if (mode == NUM_HOSTAPD_MODES) {
        wpa_printf(MSG_ERROR, "Could not determine channel for freq %d", freq);
        return ESP_FAIL;
    }

    if (esp_wifi_action_tx_req(req) != ESP_OK) {
        wpa_printf(MSG_ERROR, "Offchannel tx request failed");
        os_free(req);
        return ESP_FAIL;
    }

    os_free(req);
    return ESP_OK;
}

static int esp_nan_de_listen(void *ctx, unsigned int freq, unsigned int duration)
{
    u8 channel;
    enum hostapd_hw_mode mode;

    mode = ieee80211_freq_to_chan(freq, &channel);
    if (mode == NUM_HOSTAPD_MODES) {
        wpa_printf(MSG_ERROR, "Could not determine channel for freq %d", freq);
        return ESP_FAIL;
    }

    wifi_roc_req_t *req = os_zalloc(sizeof(wifi_roc_req_t));
    if (req == NULL) {
        wpa_printf(MSG_ERROR, "Failed to allocate for ROC request");
        return ESP_FAIL;
    }
    req->ifx = WIFI_IF_STA;
    req->type = WIFI_ROC_REQ;
    req->channel = channel;
    req->wait_time_ms = duration;
    req->rx_cb = esp_nan_de_rx_action;
    req->done_cb = NULL;
    req->no_broadcast = false;

    if (esp_wifi_remain_on_channel(req) != ESP_OK) {
        //TODO-Sarvesh, wpa_printf will only be enabled when supplicant
        //debug is enabled. can we make below error logs independant of
        //wpa_supplicant debug
        wpa_printf(MSG_ERROR, "ROC request failure");
        return ESP_FAIL;
    }

    nan_de_listen_started(g_nan_de, freq, duration);
    os_free(req);
    return ESP_OK;
}

static void esp_nan_de_discovery_result(void *ctx, int subscribe_id, enum nan_service_protocol_type srv_proto_type,
                                        const u8 *ssi, size_t ssi_len, int peer_publish_id, const u8 *peer_addr, bool fsd, bool fsd_gas)
{
    wpa_printf(MSG_INFO, "NAN_USD DISCOVERY_RESULT - subscribe_id = %d peer_publish_id = %d peer_address = "MACSTR" service_protocol_type = %d",
               subscribe_id, peer_publish_id, MAC2STR(peer_addr), srv_proto_type);

    wifi_event_nan_svc_match_t *evt = os_zalloc(sizeof(wifi_event_nan_svc_match_t) + ssi_len);
    if (evt == NULL) {
        return;
    }
    evt->subscribe_id = subscribe_id;
    evt->publish_id = peer_publish_id;
    memcpy(evt->pub_if_mac, peer_addr, ETH_ALEN);
    if (ssi && ssi_len) {
        memcpy(evt->ssi, ssi, ssi_len);
        evt->ssi_len = ssi_len;
    }
    esp_event_post(WIFI_EVENT, WIFI_EVENT_NAN_SVC_MATCH, evt, sizeof(wifi_event_nan_svc_match_t) + ssi_len, portMAX_DELAY);
    os_free(evt);
    evt = NULL;
}

static void esp_nan_de_replied(void *ctx, int publish_id, const u8 *peer_addr,
                               int peer_subscribe_id,
                               enum nan_service_protocol_type srv_proto_type,
                               const u8 *ssi, size_t ssi_len)
{

    wpa_printf(MSG_INFO, "NAN_USD REPLIED - publish_id = %d peer_subscribe_id = %d peer_address = "MACSTR" service_protocol_type = %d",
               publish_id, peer_subscribe_id, MAC2STR(peer_addr), srv_proto_type);

    wifi_event_nan_replied_t *evt = os_zalloc(sizeof(wifi_event_nan_replied_t) + ssi_len);
    if (evt == NULL) {
        return;
    }
    evt->publish_id = publish_id;
    evt->subscribe_id = peer_subscribe_id;
    memcpy(evt->sub_if_mac, peer_addr, ETH_ALEN);
    if (ssi && ssi_len) {
        memcpy(evt->ssi, ssi, ssi_len);
        evt->ssi_len = ssi_len;
    }
    esp_event_post(WIFI_EVENT, WIFI_EVENT_NAN_REPLIED, evt, sizeof(wifi_event_nan_replied_t) + ssi_len, portMAX_DELAY);
    os_free(evt);
    evt = NULL;
}

static void esp_nan_de_publish_terminated(void *ctx, int publish_id,
                                          enum nan_de_reason reason)
{
    wpa_printf(MSG_INFO, "NAN_USD PUBLISH_TERMINATED - publish_id = %d reason = %s", publish_id, nan_reason_txt(reason));
}

static void esp_nan_de_subscribe_terminated(void *ctx, int subscribe_id,
                                            enum nan_de_reason reason)
{
    wpa_printf(MSG_INFO, "NAN_USD SUBSCRIBE_TERMINATED - subscribe_id = %d reason = %s", subscribe_id, nan_reason_txt(reason));
}

static void esp_nan_de_receive(void *ctx, int id, int peer_instance_id,
                               const u8 *ssi, size_t ssi_len,
                               const u8 *peer_addr)
{
    wpa_hexdump(MSG_INFO, "NAN_RECEIVE", ssi, ssi_len);

    wifi_event_nan_receive_t *evt = os_zalloc(sizeof(wifi_event_nan_receive_t) + ssi_len);
    if (evt == NULL) {
        return;
    }
    evt->inst_id = id;
    evt->peer_inst_id = peer_instance_id;
    memcpy(evt->peer_if_mac, peer_addr, ETH_ALEN);
    if (ssi && ssi_len) {
        memcpy(evt->ssi, ssi, ssi_len);
        evt->ssi_len = ssi_len;
    }
    esp_event_post(WIFI_EVENT, WIFI_EVENT_NAN_RECEIVE, evt, sizeof(wifi_event_nan_receive_t) + ssi_len, portMAX_DELAY);
    os_free(evt);
    evt = NULL;
}

esp_err_t esp_nan_usd_deinit()
{
    if (!g_nan_de) {
        return ESP_FAIL;
    }
    nan_de_deinit(g_nan_de);
    g_nan_de = NULL;
    esp_event_handler_unregister(WIFI_EVENT, WIFI_EVENT_ACTION_TX_STATUS, &nan_de_tx_event_handler);
    esp_event_handler_unregister(WIFI_EVENT, WIFI_EVENT_ROC_DONE, &nan_de_tx_event_handler);

    return ESP_OK;
}

esp_err_t esp_nan_usd_init(void)
{
    struct nan_callbacks cb;
    uint8_t mac[ETH_ALEN];
#ifndef ESP_SUPPLICANT
    bool offload = wpa_s->drv_flags2 & WPA_DRIVER_FLAGS2_NAN_OFFLOAD;
#else
    bool offload = false;
#endif
    int max_listen = 1000; // default supplicant value; hardcoded for now

    os_memset(&cb, 0, sizeof(cb));
    cb.ctx = NULL;
    cb.tx = esp_nan_de_tx;
    cb.listen = esp_nan_de_listen;
    cb.discovery_result = esp_nan_de_discovery_result;
    cb.replied = esp_nan_de_replied;
    cb.publish_terminated = esp_nan_de_publish_terminated;
    cb.subscribe_terminated = esp_nan_de_subscribe_terminated;
    cb.receive = esp_nan_de_receive;

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), "NAN-USD", "Setting STA mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), "NAN-USD", "Starting WiFi failed");

    ESP_RETURN_ON_ERROR(esp_wifi_get_mac(WIFI_IF_STA, mac), "NAN-USD", "Fetching MAC of STA ifx failed");
    g_nan_de = nan_de_init(mac, offload, false, max_listen, &cb);
    if (!g_nan_de) {
        return ESP_FAIL;
    }
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_ACTION_TX_STATUS,
                               &nan_de_tx_event_handler, NULL);
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_ROC_DONE,
                               &nan_de_tx_event_handler, NULL);

    return ESP_OK;
}

int esp_nan_get_freq_list(int *freq_list, uint8_t *chan_list, uint8_t chan_list_len)
{
    int freq, freq_ind = 0;
    for (int i = 0; i < chan_list_len; i++) {
        freq = ieee80211_chan_to_freq_global(GLOBAL_OPERATING_CLASS_81, chan_list[i]);
        if (freq != -1) {
            freq_list[freq_ind++] = freq;
        }
    }
    freq_list[freq_ind++] = 0;
    return freq_ind;
}

static int esp_nan_usd_publish_internal(const char *service_name, enum nan_service_protocol_type srv_proto_type,
                                        unsigned int ttl, uint8_t *ssi, uint16_t ssi_len, uint8_t default_channel,
                                        uint8_t *chan_list, uint8_t chan_list_len)
{
    int publish_id;
    struct wpabuf *buf = NULL;
    int freq, freq_list_len = 0, *freq_list = NULL;
    struct nan_publish_params pub_params = ESP_USD_PUBLISH_DEFAULT_PARAMS();
    bool p2p = false;

    if (!g_nan_de) {
        return -1;
    }

    pub_params.ttl = ttl;
    if (ssi && ssi_len) {
        buf = wpabuf_alloc(ssi_len);
        wpabuf_put_data(buf, ssi, ssi_len);
    }

    freq = ieee80211_chan_to_freq_global(GLOBAL_OPERATING_CLASS_81, default_channel);
    if (freq != -1) {
        pub_params.freq = freq;
    } else {
        pub_params.freq = NAN_USD_DEFAULT_FREQ;
    }

    if (chan_list && chan_list_len) {
        freq_list = (int *)malloc(sizeof(int) * (chan_list_len + 1));
        if (freq_list) {
            freq_list_len = esp_nan_get_freq_list(freq_list, chan_list, chan_list_len);
            if (freq_list_len) {
                pub_params.freq_list = freq_list;
            }
        } else {
            wpa_printf(MSG_ERROR, "Allocating memory failed for frequency list");
        }
    }

    publish_id = nan_de_publish(g_nan_de, service_name, srv_proto_type,
                                buf, NULL, &pub_params, p2p);

    wpabuf_free(buf);
    if (freq_list) {
        os_free(freq_list);
    }
    return publish_id;
}

int esp_nan_usd_publish(const wifi_nan_publish_cfg_t *publish_cfg)
{
    return esp_nan_usd_publish_internal(publish_cfg->service_name, WIFI_SVC_PROTO_RESERVED, publish_cfg->ttl, publish_cfg->ssi,
                                        publish_cfg->ssi_len, publish_cfg->usd_publish_config.usd_default_channel, publish_cfg->usd_publish_config.usd_chan_list,
                                        publish_cfg->usd_publish_config.usd_chan_list_len);
}

esp_err_t esp_nan_usd_update_publish(int publish_id, uint8_t *ssi, uint16_t ssi_len)
{
    struct wpabuf *buf = NULL;
    esp_err_t ret;

    if (!g_nan_de) {
        return ESP_FAIL;
    }

    if (ssi && ssi_len) {
        buf = wpabuf_alloc(ssi_len);
        wpabuf_put_data(buf, ssi, ssi_len);
    }

    ret = nan_de_update_publish(g_nan_de, publish_id, buf);
    wpabuf_free(buf);
    return ret;
}

esp_err_t esp_nan_usd_cancel_publish(int publish_id)
{
    if (!g_nan_de) {
        return ESP_FAIL;
    }

    nan_de_cancel_publish(g_nan_de, publish_id);
    return ESP_OK;
}

static int esp_nan_usd_subscribe_internal(const char *service_name, enum nan_service_protocol_type srv_proto_type,
                                          unsigned int ttl, uint8_t default_channel, uint8_t *ssi, uint16_t ssi_len)
{
    int subscribe_id, freq;
    struct wpabuf *buf = NULL;
    // TODO-Sarvesh: What is user wants to configure this parameters ?
    struct nan_subscribe_params sub_params = ESP_USD_SUBSCRIBE_DEFAULT_PARAMS();
    bool p2p = false;

    if (!g_nan_de) {
        return -1;
    }

    sub_params.ttl = ttl;
    freq = ieee80211_chan_to_freq_global(GLOBAL_OPERATING_CLASS_81, default_channel);
    if (freq != -1) {
        sub_params.freq = freq;
    } else {
        sub_params.freq = NAN_USD_DEFAULT_FREQ;
    }

    if (ssi && ssi_len) {
        buf = wpabuf_alloc(ssi_len);
        wpabuf_put_data(buf, ssi, ssi_len);
    }

    subscribe_id = nan_de_subscribe(g_nan_de, service_name, srv_proto_type, buf, NULL, &sub_params, p2p);

    wpabuf_free(buf);
    return subscribe_id;
}

int esp_nan_usd_subscribe(const wifi_nan_subscribe_cfg_t *subscribe_cfg)
{
    return esp_nan_usd_subscribe_internal(subscribe_cfg->service_name, WIFI_SVC_PROTO_RESERVED, subscribe_cfg->ttl,
                                          subscribe_cfg->usd_subscribe_config.usd_default_channel, subscribe_cfg->ssi, subscribe_cfg->ssi_len);
}

esp_err_t esp_nan_usd_cancel_subscribe(int subscribe_id)
{
    if (!g_nan_de) {
        return ESP_FAIL;
    }

    nan_de_cancel_subscribe(g_nan_de, subscribe_id);
    return ESP_OK;
}

esp_err_t esp_nan_usd_transmit(int handle, const uint8_t *ssi, uint16_t ssi_len, const u8 *peer_addr, u8 req_instance_id)
{
    struct wpabuf *buf = NULL;
    esp_err_t ret;

    if (!g_nan_de || !peer_addr) {
        return ESP_FAIL;
    }

    if (ssi && ssi_len) {
        buf = wpabuf_alloc(ssi_len);
        if (!buf) {
            wpa_printf(MSG_ERROR, "Allocating memory failed for NaN-USD transmit");
            return ESP_FAIL;
        }
        wpabuf_put_data(buf, ssi, ssi_len);
    }

    ret = nan_de_transmit(g_nan_de, handle, buf, NULL, peer_addr, req_instance_id);

    wpabuf_free(buf);
    return ret;
}
