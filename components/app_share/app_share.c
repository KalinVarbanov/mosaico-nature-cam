// SPDX-License-Identifier: Apache-2.0
/* Wi-Fi session for photo sharing: credentials from Vibe Mode, station
 * connect with a timeout, mDNS name, QR code and the HTTP server lifetime. */
#include "app_share.h"

#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/platform_util.h"
#include "mdns.h"
#include "nvs.h"            /* ESP_ERR_NVS_NOT_FOUND from app_config */
#include "qrcode.h"
#include "share_priv.h"

#define CONNECT_TIMEOUT_US      (20 * 1000 * 1000)
#define RETRY_LIMIT             8

static const char *TAG = "app_share";

/* Module-owned session state. `status` is guarded by `lock`; the rest is
 * touched from start/stop (any task, serialised by `lock`) and the default
 * event-loop task. */
static struct {
    SemaphoreHandle_t lock;
    bool wifi_ready;                /* driver and netif initialised once */
    bool active;                    /* between start and stop */
    bool mdns_added;
    esp_netif_t *netif;
    httpd_handle_t http;
    esp_timer_handle_t timeout;
    int retries;
    char ssid[33];
    app_nc_share_status_t status;
} s;

static void set_state(app_nc_share_state_t state, const char *message)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.status.state = state;
    if (message) {
        snprintf(s.status.message, sizeof(s.status.message), "%s", message);
    }
    xSemaphoreGive(s.lock);
}

/* qrcode hands the matrix to a callback; copy it into the status bitmap. */
static app_nc_share_status_t *s_qr_target;

static void qr_capture(esp_qrcode_handle_t qr)
{
    const int n = esp_qrcode_get_size(qr);
    if (!s_qr_target || n <= 0 || n > APP_NC_QR_MAX) {
        return;
    }
    memset(s_qr_target->qr, 0, sizeof(s_qr_target->qr));
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            if (esp_qrcode_get_module(qr, x, y)) {
                const int bit = y * n + x;
                s_qr_target->qr[bit >> 3] |= (uint8_t)(0x80 >> (bit & 7));
            }
        }
    }
    s_qr_target->qr_size = (uint8_t)n;
}

static void on_ready(const esp_ip4_addr_t *ip)
{
    char addr[48];
    snprintf(addr, sizeof(addr), "http://" IPSTR, IP2STR(ip));
    if (!s.http && share_http_start(&s.http) != ESP_OK) {
        set_state(APP_NC_SHARE_FAILED, "Web server failed to start");
        return;
    }
    if (!s.mdns_added) {
        /* ESP-Iris may already own mDNS (and the device hostname): add our
         * name as a delegate host so neither overrides the other. */
        const esp_err_t init = mdns_init();
        if (init == ESP_OK || init == ESP_ERR_INVALID_STATE) {
            mdns_ip_addr_t a = { 0 };
            a.addr.type = ESP_IPADDR_TYPE_V4;
            a.addr.u_addr.ip4.addr = ip->addr;
            if (mdns_delegate_hostname_add(SHARE_HOSTNAME, &a) == ESP_OK) {
                (void)mdns_service_add_for_host("Nature Cam", "_http", "_tcp", SHARE_HOSTNAME, 80, NULL, 0);
                s.mdns_added = true;
            }
        }
    }
    xSemaphoreTake(s.lock, portMAX_DELAY);
    snprintf(s.status.host, sizeof(s.status.host), "%s.local", SHARE_HOSTNAME);
    snprintf(s.status.address, sizeof(s.status.address), "%s", addr);
    snprintf(s.status.message, sizeof(s.status.message), "%s", s.ssid);
    /* The QR code carries the numeric address: phones resolve it without mDNS. */
    char url[56];
    snprintf(url, sizeof(url), "%s/", addr);
    s_qr_target = &s.status;
    esp_qrcode_config_t qcfg = ESP_QRCODE_CONFIG_DEFAULT();
    qcfg.display_func = qr_capture;
    qcfg.max_qrcode_version = 10;
    qcfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
    if (esp_qrcode_generate(&qcfg, url) != ESP_OK) {
        s.status.qr_size = 0;
    }
    s_qr_target = NULL;
    s.status.state = APP_NC_SHARE_READY;
    xSemaphoreGive(s.lock);
    esp_timer_stop(s.timeout);
    ESP_LOGI(TAG, "sharing at %s (%s.local)", addr, SHARE_HOSTNAME);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (!s.active) {
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        (void)esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s.status.state == APP_NC_SHARE_READY || ++s.retries <= RETRY_LIMIT) {
            if (s.status.state == APP_NC_SHARE_READY) {
                set_state(APP_NC_SHARE_CONNECTING, s.ssid);
            }
            (void)esp_wifi_connect();
        } else {
            char msg[64];
            snprintf(msg, sizeof(msg), "Cannot join %s", s.ssid);
            set_state(APP_NC_SHARE_FAILED, msg);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s.retries = 0;
        on_ready(&((const ip_event_got_ip_t *)data)->ip_info.ip);
    }
}

static void on_timeout(void *arg)
{
    (void)arg;
    if (s.active && s.status.state == APP_NC_SHARE_CONNECTING) {
        char msg[64];
        snprintf(msg, sizeof(msg), "No connection to %s", s.ssid);
        set_state(APP_NC_SHARE_FAILED, msg);
    }
}

static esp_err_t wifi_init_once(void)
{
    if (s.wifi_ready) {
        return ESP_OK;
    }
    esp_err_t err = esp_netif_init();
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "netif init");
    err = esp_event_loop_create_default();
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "event loop");
    s.netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!s.netif) {
        s.netif = esp_netif_create_default_wifi_sta();
        ESP_RETURN_ON_FALSE(s.netif, ESP_ERR_NO_MEM, TAG, "sta netif");
    }
    (void)esp_netif_set_hostname(s.netif, SHARE_HOSTNAME);
    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "wifi init");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "wifi evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL), TAG, "ip evt");
    const esp_timer_create_args_t targs = { .callback = on_timeout, .name = "share_to" };
    ESP_RETURN_ON_ERROR(esp_timer_create(&targs, &s.timeout), TAG, "timer");
    s.wifi_ready = true;
    return ESP_OK;
}

esp_err_t app_share_start(void)
{
    if (!s.lock) {
        s.lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s.lock, ESP_ERR_NO_MEM, TAG, "lock");
    }
    if (s.active) {
        return ESP_OK;
    }
    memset(&s.status, 0, sizeof(s.status));
    app_config_wifi_t creds;
    esp_err_t err = app_config_load_wifi(&creds);
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(&creds, sizeof(creds));
        set_state(err == ESP_ERR_NVS_NOT_FOUND ? APP_NC_SHARE_NO_WIFI : APP_NC_SHARE_FAILED,
                  err == ESP_ERR_NVS_NOT_FOUND ? "Set up Wi-Fi in Vibe Mode" : "Saved Wi-Fi is unreadable");
        return err;
    }
    err = wifi_init_once();
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(&creds, sizeof(creds));
        set_state(APP_NC_SHARE_FAILED, "Wi-Fi is unavailable");
        return err;
    }
    snprintf(s.ssid, sizeof(s.ssid), "%s", creds.ssid);
    wifi_config_t wcfg = { 0 };
    memcpy(wcfg.sta.ssid, creds.ssid, strnlen(creds.ssid, sizeof(wcfg.sta.ssid)));
    memcpy(wcfg.sta.password, creds.password, strnlen(creds.password, sizeof(wcfg.sta.password)));
    wcfg.sta.threshold.authmode = creds.password[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    mbedtls_platform_zeroize(&creds, sizeof(creds));
    set_state(APP_NC_SHARE_CONNECTING, s.ssid);
    s.retries = 0;
    s.active = true;
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = esp_wifi_set_storage(WIFI_STORAGE_RAM);   /* never persist shared credentials */
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &wcfg);
    }
    mbedtls_platform_zeroize(&wcfg, sizeof(wcfg));
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err == ESP_OK) {
        (void)esp_wifi_set_ps(WIFI_PS_NONE);    /* faster transfers while sharing */
        (void)esp_timer_start_once(s.timeout, CONNECT_TIMEOUT_US);
    } else {
        s.active = false;
        set_state(APP_NC_SHARE_FAILED, "Wi-Fi failed to start");
    }
    return err;
}

void app_share_stop(void)
{
    if (!s.lock || !s.active) {
        return;
    }
    s.active = false;
    if (s.timeout) {
        esp_timer_stop(s.timeout);
    }
    if (s.http) {
        share_http_stop(s.http);
        s.http = NULL;
    }
    if (s.mdns_added) {
        (void)mdns_delegate_hostname_remove(SHARE_HOSTNAME);
        s.mdns_added = false;
    }
    (void)esp_wifi_disconnect();
    (void)esp_wifi_stop();
    set_state(APP_NC_SHARE_OFF, "");
    ESP_LOGI(TAG, "sharing stopped");
}

void app_share_status(app_nc_share_status_t *out)
{
    if (!out) {
        return;
    }
    if (!s.lock) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s.lock, portMAX_DELAY);
    *out = s.status;
    xSemaphoreGive(s.lock);
}
