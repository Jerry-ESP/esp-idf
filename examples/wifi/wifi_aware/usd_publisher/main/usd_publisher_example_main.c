/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */
/*  USD Publisher Example

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_nan.h"
#include "esp_mac.h"
#include "esp_event.h"
#include "esp_check.h"
#include "esp_log.h"
#include "nvs_flash.h"

#define MAC_ADDR_LEN 6

#define EXAMPLE_USD_SVC_NAME CONFIG_ESP_WIFI_USD_PUB_SVC_NAME
#define EXAMPLE_USD_TTL CONFIG_ESP_WIFI_USD_PUB_TTL
#define EXAMPLE_USD_DEFAULT_PUB_CHANNEL CONFIG_ESP_WIFI_USD_DEFAULT_CHAN
#define EXAMPLE_USD_SVC_INFO CONFIG_ESP_WIFI_USD_SVC_SPECIFIC_INFO
#define EXAMPLE_USD_SERVICE_PROTOCOL CONFIG_ESP_WIFI_USD_SERVICE_PROTOCOL

static EventGroupHandle_t s_nan_event_group;
static int NAN_RECEIVE = BIT0;
const char *TAG = "usd_publisher";
uint8_t g_peer_inst_id;
uint8_t g_peer_mac[MAC_ADDR_LEN];

static void nan_receive_event_handler(void *arg, esp_event_base_t event_base,
                                      int32_t event_id, void *event_data)
{
    wifi_event_nan_receive_t *evt = (wifi_event_nan_receive_t *)event_data;
    if (evt == NULL) {
        return;
    }
    g_peer_inst_id = evt->peer_inst_id;
    memcpy(g_peer_mac, evt->peer_if_mac, MAC_ADDR_LEN);
    /* ToDo : Use something like wpa_hexdump to print the received ssi */
    ESP_LOGI(TAG, "Received message from peer with ID %d and MAC "MACSTR"",
                evt->peer_inst_id, MAC2STR(evt->peer_if_mac));
    if (evt->ssi_len) {
        ESP_LOGI(TAG, "SSI len - %d SSI - '%.*s'", evt->ssi_len, evt->ssi_len, (char *)evt->ssi);
    } else {
        ESP_LOGI(TAG, "SSI - [NULL]");
    }
    xEventGroupSetBits(s_nan_event_group, NAN_RECEIVE);
}

void wifi_usd_publish(void)
{
    uint8_t publish_id;
    s_nan_event_group = xEventGroupCreate();
    esp_event_handler_instance_t instance_any_id;

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                    WIFI_EVENT_NAN_RECEIVE,
                    &nan_receive_event_handler,
                    NULL,
                    &instance_any_id));

    wifi_nan_config_t nan_cfg;
    nan_cfg.usd_enabled = true;
    ESP_RETURN_VOID_ON_ERROR(esp_wifi_nan_start(&nan_cfg), TAG, "Starting USD failed");

    uint8_t chan_list[] = {1,6,11};
    wifi_nan_publish_cfg_t publish_cfg = {
        .service_name = EXAMPLE_USD_SVC_NAME,
        .ttl = EXAMPLE_USD_TTL,
        .ssi = (uint8_t *)EXAMPLE_USD_SVC_INFO,
        .ssi_len = strlen(EXAMPLE_USD_SVC_INFO),
        .protocol = EXAMPLE_USD_SERVICE_PROTOCOL,
        .usd_default_publish_channel = EXAMPLE_USD_DEFAULT_PUB_CHANNEL,
        .usd_chan_list = chan_list,
        .usd_chan_list_len = sizeof(chan_list),
    };

    publish_id = esp_wifi_nan_publish_service(&publish_cfg, 0);
    if (publish_id == 0) {
        ESP_LOGE(TAG, "Publishing to %s failed", publish_cfg.service_name);
        return;
    }

    EventBits_t bits = xEventGroupWaitBits(s_nan_event_group, NAN_RECEIVE, pdFALSE, pdFALSE, portMAX_DELAY);
    if (bits & NAN_RECEIVE) {
        xEventGroupClearBits(s_nan_event_group, NAN_RECEIVE);
        wifi_nan_followup_params_t fup = {
            .inst_id = publish_id,
            .peer_inst_id = g_peer_inst_id,
            .ssi = (uint8_t *)EXAMPLE_USD_SVC_INFO,
            .ssi_len = strlen(EXAMPLE_USD_SVC_INFO),
            .protocol = EXAMPLE_USD_SERVICE_PROTOCOL,
        };
        memcpy(fup.peer_mac, g_peer_mac, MAC_ADDR_LEN);
        ESP_RETURN_VOID_ON_ERROR(esp_wifi_nan_send_message(&fup), TAG, "Sending message to peer with ID %d failed!", g_peer_inst_id);
    }
}

void initialise_wifi(void)
{
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM) );
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    initialise_wifi();
    wifi_usd_publish();
    return;
}
