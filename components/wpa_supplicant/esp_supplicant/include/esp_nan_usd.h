/*
 * SPDX-FileCopyrightText: 2020-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ESP_NAN_USD_H
#define ESP_NAN_USD_H

#ifdef __cplusplus
extern "C" {
#endif

#include "common/nan_de.h"
#include "esp_wifi_types.h"

// TODO-Sarvesh: Make usd specific APIs private.
// User needs to only use APIs from 'wifi_apps/nan_app/include/esp_nan.h'
esp_err_t esp_nan_usd_init(void);

esp_err_t esp_nan_usd_deinit(void);

int esp_nan_usd_publish(const wifi_nan_publish_cfg_t *publish_cfg);

esp_err_t esp_nan_usd_cancel_publish(int publish_id);

int esp_nan_usd_subscribe(const wifi_nan_subscribe_cfg_t *subscribe_cfg);

esp_err_t esp_nan_usd_cancel_subscribe(int subscribe_id);

esp_err_t esp_nan_usd_transmit(int handle, const uint8_t *ssi, uint16_t ssi_len,
                               const uint8_t *peer_addr, uint8_t req_instance_id);

#endif
