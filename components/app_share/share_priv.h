// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

#define SHARE_HOSTNAME      "naturecam"

esp_err_t share_http_start(httpd_handle_t *out);
void share_http_stop(httpd_handle_t server);
