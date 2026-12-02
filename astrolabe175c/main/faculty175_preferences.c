#include "faculty175_preferences.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "faculty175_faces.h"
#include "faculty175_log.h"

#if __has_include("secrets.local.h")
#include "secrets.local.h"
#endif

#ifndef MYNAH_BRIDGE_URL
#define MYNAH_BRIDGE_URL ""
#endif
#ifndef MYNAH_BRIDGE_TOKEN
#define MYNAH_BRIDGE_TOKEN ""
#endif

static const char *TAG = "faculty175_prefs";

#define PREFS_PATH "/v1/astrolabe/preferences"
#define PREFS_SCHEMA "astrolabe.preferences.v1"
#define PREFS_URL_MAX 256
#define PREFS_BODY_MAX 192
#define PREFS_RESP_MAX 768
#define PREFS_SLUG_MAX 64
#define PREFS_INITIAL_DELAY_MS 30000
#define PREFS_RETRY_FIRST_MS 20000
#define PREFS_POLL_MS (60 * 1000)
#define PREFS_NVS_NS "prefs_sync"
#define PREFS_NVS_ACK_REV "ack_rev"

static SemaphoreHandle_t s_wake;
static TaskHandle_t s_task;
static volatile bool s_pending_change;
static volatile bool s_busy;
extern volatile bool s_voice_network_active;
extern volatile bool s_qa_stt_busy;
static int64_t s_ack_rev = -1;
static char s_url[PREFS_URL_MAX];
EXT_RAM_BSS_ATTR static char s_resp[PREFS_RESP_MAX];

static bool bridge_configured(void)
{
    return MYNAH_BRIDGE_URL[0] != '\0' && MYNAH_BRIDGE_TOKEN[0] != '\0' && s_url[0] != '\0';
}

bool faculty175_preferences_enabled(void)
{
    return bridge_configured();
}

static bool slug_valid(const char *slug)
{
    if (slug == NULL || slug[0] == '\0') {
        return false;
    }
    const size_t len = strlen(slug);
    if (len >= PREFS_SLUG_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        const char c = slug[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (i > 0 && c == '-'))) {
            return false;
        }
    }
    return true;
}

static void ack_rev_store(int64_t revision)
{
    s_ack_rev = revision;
    nvs_handle_t nvs;
    if (nvs_open(PREFS_NVS_NS, NVS_READWRITE, &nvs) == ESP_OK) {
        if (nvs_set_i64(nvs, PREFS_NVS_ACK_REV, revision) == ESP_OK) {
            (void)nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
}

static void ack_rev_load(void)
{
    nvs_handle_t nvs;
    if (nvs_open(PREFS_NVS_NS, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    int64_t stored = -1;
    if (nvs_get_i64(nvs, PREFS_NVS_ACK_REV, &stored) == ESP_OK) {
        s_ack_rev = stored;
    }
    nvs_close(nvs);
}

static bool current_shareable(const faculty175_face_desc_t **out)
{
    const faculty175_face_desc_t *face = faculty175_faces_current();
    if (out != NULL) {
        *out = face;
    }
    return face != NULL && slug_valid(face->slug) &&
           (face->categories & FACULTY175_FACE_CAT_SYSTEM) == 0;
}

static bool parse_preferences(const char *body, int64_t *out_rev, char *out_slug, size_t slug_cap)
{
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return false;
    }
    bool ok = false;
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(root, "schema");
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(root, "revision");
    const cJSON *slug = cJSON_GetObjectItemCaseSensitive(root, "selectedSlug");
    if (cJSON_IsString(schema) && schema->valuestring != NULL &&
        strcmp(schema->valuestring, PREFS_SCHEMA) == 0 &&
        cJSON_IsNumber(revision) && revision->valuedouble >= 0.0 &&
        revision->valuedouble <= 9007199254740992.0) {
        *out_rev = (int64_t)revision->valuedouble;
        out_slug[0] = '\0';
        if (cJSON_IsString(slug) && slug->valuestring != NULL) {
            if (slug_valid(slug->valuestring) && strlen(slug->valuestring) < slug_cap) {
                strlcpy(out_slug, slug->valuestring, slug_cap);
                ok = true;
            }
        } else if (cJSON_IsNull(slug)) {
            ok = true;
        }
    }
    cJSON_Delete(root);
    return ok;
}

static esp_err_t bridge_request(bool put, const char *body, size_t body_len, int *out_status, size_t *out_len)
{
    esp_http_client_config_t cfg = {
        .url = s_url,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
        .buffer_size = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (put) {
        esp_http_client_set_method(client, HTTP_METHOD_PUT);
    }
    esp_http_client_set_header(client, "Authorization", "Bearer " MYNAH_BRIDGE_TOKEN);
    esp_http_client_set_header(client, "User-Agent", "Astrolabe-Faculty175-Prefs/1");
    if (put) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
    }

    esp_err_t err = esp_http_client_open(client, put ? (int)body_len : 0);
    if (err == ESP_OK) {
        if (put) {
            int written = esp_http_client_write(client, body, (int)body_len);
            if (written < 0 || (size_t)written != body_len) {
                err = ESP_FAIL;
            }
        }
        if (err == ESP_OK) {
            (void)esp_http_client_fetch_headers(client);
            *out_status = esp_http_client_get_status_code(client);
            size_t total = 0;
            while (err == ESP_OK) {
                if (total + 1 >= *out_len) {
                    err = ESP_ERR_INVALID_SIZE;
                    break;
                }
                const int n = esp_http_client_read(client, s_resp + total, (int)(*out_len - 1 - total));
                if (n < 0) {
                    err = ESP_FAIL;
                    break;
                }
                if (n == 0) {
                    break;
                }
                total += (size_t)n;
            }
            if (err == ESP_OK) {
                s_resp[total] = '\0';
                *out_len = total;
            }
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

static void share_local(int64_t base_rev, const char *slug)
{
    if (slug == NULL || slug[0] == '\0') {
        return;
    }
    char body[PREFS_BODY_MAX];
    const int n = snprintf(body, sizeof(body), "{\"baseRevision\":%lld,\"selectedSlug\":\"%s\"}",
                           (long long)base_rev, slug);
    if (n <= 0 || (size_t)n >= sizeof(body)) {
        return;
    }
    size_t resp_cap = sizeof(s_resp);
    int status = 0;
    const esp_err_t err = bridge_request(true, body, (size_t)n, &status, &resp_cap);
    if (err != ESP_OK) {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "share failed: %s", esp_err_to_name(err));
        return;
    }
    if (status == 200) {
        int64_t rev = -1;
        char slug_out[PREFS_SLUG_MAX];
        if (parse_preferences(s_resp, &rev, slug_out, sizeof(slug_out))) {
            ack_rev_store(rev);
            FACULTY175_LOG_STAGE(TAG, "prefs", "shared %s rev %lld", slug, (long long)rev);
        } else {
            FACULTY175_LOG_STAGE_W(TAG, "prefs", "share reply malformed");
        }
    } else if (status == 409) {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "share conflict; register moved on");
    } else {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "share HTTP %d", status);
    }
}

static bool sync_once(void)
{
    const faculty175_face_desc_t *current = NULL;
    const bool shareable = current_shareable(&current);
    const char *current_slug = shareable ? current->slug : "";

    size_t resp_cap = sizeof(s_resp);
    int status = 0;
    esp_err_t err = bridge_request(false, NULL, 0, &status, &resp_cap);
    if (err != ESP_OK) {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "fetch failed: %s", esp_err_to_name(err));
        return false;
    }
    if (status != 200) {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "fetch HTTP %d", status);
        return false;
    }
    int64_t rev = -1;
    char remote_slug[PREFS_SLUG_MAX];
    if (!parse_preferences(s_resp, &rev, remote_slug, sizeof(remote_slug))) {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "register malformed");
        return false;
    }

    if (rev == s_ack_rev) {
        if (shareable && remote_slug[0] != '\0' && strcmp(remote_slug, current_slug) != 0) {
            share_local(rev, current_slug);
        }
        return true;
    }

    if (remote_slug[0] == '\0') {
        if (shareable) {
            share_local(rev, current_slug);
        }
        return true;
    }

    const faculty175_face_desc_t *remote = faculty175_faces_find(remote_slug);
    const bool adoptable = remote != NULL &&
                           (remote->categories & FACULTY175_FACE_CAT_SYSTEM) == 0 &&
                           faculty175_faces_enabled(remote->id);
    if (!adoptable) {
        if (shareable) {
            share_local(rev, current_slug);
        } else {
            FACULTY175_LOG_STAGE_W(TAG, "prefs", "register slug %s unavailable locally", remote_slug);
        }
        return true;
    }
    if (strcmp(remote_slug, current_slug) == 0) {
        ack_rev_store(rev);
        return true;
    }
    const esp_err_t set_err = faculty175_faces_set(remote->id);
    if (set_err != ESP_OK) {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "adopt %s failed: %s", remote_slug, esp_err_to_name(set_err));
        return false;
    }
    ack_rev_store(rev);
    FACULTY175_LOG_STAGE(TAG, "prefs", "adopted %s rev %lld", remote_slug, (long long)rev);
    return true;
}

static void prefs_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(PREFS_INITIAL_DELAY_MS));
    uint32_t delay_ms = PREFS_RETRY_FIRST_MS;
    for (;;) {
        const bool notified = xSemaphoreTake(s_wake, pdMS_TO_TICKS(delay_ms)) == pdTRUE;
        if (!bridge_configured()) {
            continue;
        }
        if (notified) {
            s_pending_change = false;
        }
        if (s_busy) {
            continue;
        }
        /* Voice latency is user-facing; defer optional preference sync until
         * a full STT/LLM/TTS turn has returned to listening. */
        if (s_voice_network_active || s_qa_stt_busy) {
            delay_ms = PREFS_RETRY_FIRST_MS;
            continue;
        }
        s_busy = true;
        const bool ok = sync_once();
        s_busy = false;
        /* A failed fetch usually means WiFi is still coming up; back off
         * quickly at first, then settle into the slow poll. */
        delay_ms = ok ? PREFS_POLL_MS : delay_ms >= PREFS_POLL_MS ? PREFS_POLL_MS : delay_ms * 4;
    }
}

esp_err_t faculty175_preferences_init(void)
{
    if (s_wake == NULL) {
        s_wake = xSemaphoreCreateBinary();
        if (s_wake == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    const size_t base_len = strlen(MYNAH_BRIDGE_URL);
    if (base_len == 0 || base_len + sizeof(PREFS_PATH) > sizeof(s_url)) {
        FACULTY175_LOG_STAGE_W(TAG, "prefs", "bridge url/token not configured; sync disabled");
        return ESP_OK;
    }
    snprintf(s_url, sizeof(s_url), "%s%s", MYNAH_BRIDGE_URL,
             base_len > 0 && MYNAH_BRIDGE_URL[base_len - 1] == '/' ? PREFS_PATH + 1 : PREFS_PATH);
    ack_rev_load();
    return ESP_OK;
}

void faculty175_preferences_start(void)
{
    if (s_task != NULL || !bridge_configured()) {
        return;
    }
    if (xTaskCreate(prefs_task, "prefs_sync", 6144, NULL, 3, &s_task) != pdPASS) {
        s_task = NULL;
        FACULTY175_LOG_STAGE_E(TAG, "prefs", "sync task create failed");
    }
}

void faculty175_preferences_notify_local_change(void)
{
    if (s_wake != NULL && !s_pending_change) {
        s_pending_change = true;
        (void)xSemaphoreGive(s_wake);
    }
}
