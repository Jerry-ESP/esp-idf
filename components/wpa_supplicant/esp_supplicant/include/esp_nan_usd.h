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

esp_err_t esp_nan_usd_init(void);

esp_err_t esp_nan_usd_deinit(void);

int esp_nan_usd_publish(const char *service_name, enum nan_service_protocol_type srv_proto_type, unsigned int ttl,
                        uint8_t *ssi, uint16_t ssi_len, uint8_t default_channel, uint8_t *chan_list, uint8_t chan_list_len);

esp_err_t esp_nan_usd_cancel_publish(int publish_id);

int esp_nan_usd_subscribe(const char *service_name, enum nan_service_protocol_type srv_proto_type,
                          unsigned int ttl, uint8_t default_channel, uint8_t *ssi, uint16_t ssi_len);

esp_err_t esp_nan_usd_cancel_subscribe(int subscribe_id);

esp_err_t esp_nan_usd_transmit(int handle, const uint8_t *ssi, uint16_t ssi_len,
                               const uint8_t *peer_addr, uint8_t req_instance_id);

#endif
