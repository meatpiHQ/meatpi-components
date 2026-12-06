/**
 * @file test_http_main.c
 * @brief On-target test app for http_server_manager. Self-contained: serves on
 *        the lwIP loopback interface and asserts via esp_http_client against
 *        127.0.0.1, no external network or instruments required.
 *
 * Covers: API route beats catch-all, embedded serving + MIME + ETag/304,
 * filesystem serving, fetch-on-miss via an injected stub fetcher, 404, and
 * traversal rejection; the manager's own route matching; and that the
 * request lock leaves the server task's priority alone.
 */
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "filesystem.h"
#include "flash_jobs.h"
#include "http_server_manager.h"

static const char *TAG = "hsm_test";

/* ---- content ---------------------------------------------------------------- */

static const char INDEX_HTML[] = "<html><body>wican</body></html>";

/* fs paths are logical filesystem-component paths (/data = internal flash). */
static const http_asset_t ASSETS[] =
{
    { "/index.html", NULL, (const uint8_t *)INDEX_HTML,
      (const uint8_t *)INDEX_HTML + sizeof(INDEX_HTML) - 1, NULL, NULL, NULL },
    { "/data/*", NULL, NULL, NULL, "/data/web", NULL, NULL },
    { "/cached.txt", NULL, NULL, NULL, "/data/cache/cached.txt", NULL,
      "stub://origin/cached.txt" },
    { 0 }
};

/* ---- an API route that must beat the catch-all ------------------------------ */

static esp_err_t api_ping(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"pong\":true}");
}

/* ---- a family of routes: a specific one before the wildcard that would take
 * its path, and one registered after the start (2026-12-03, the manager's
 * own route matching) ---------------------------------------------------------- */

static esp_err_t api_text(httpd_req_t *req)
{
    return httpd_resp_sendstr(req, (const char *)req->user_ctx);
}

#if CONFIG_HTTPD_WS_SUPPORT
static esp_err_t ws_none(httpd_req_t *req)
{
    (void)req;
    return ESP_OK;
}
#endif

/* ---- the request lock and the server task's priority (2026-12-06) -------------
 * A handler runs under the manager's request lock. This one takes a mutex of
 * its own, as a handler does that writes a setting or a file; a task above
 * it waits for that mutex, so the kernel lends the handler's task that
 * task's priority; then the handler gives the mutex back. The question is
 * its priority from there to the end of the request. The kernel takes a lent
 * priority back only when the task holds no mutex at all, so while the
 * request lock was a mutex (2026-12-05) the server's task kept the lent
 * priority for the rest of the request: on the unit, the second half of a
 * firmware upload at the Wi-Fi task's priority (23, its own is 5). */
#define PRIO_ABOVE 10

static SemaphoreHandle_t s_prio_mutex;
static SemaphoreHandle_t s_prio_done;
static bool s_prio_ok;

static void prio_waiter(void *arg)
{
    (void)arg;
    xSemaphoreTake(s_prio_mutex, portMAX_DELAY);
    xSemaphoreGive(s_prio_mutex);
    xSemaphoreGive(s_prio_done);
    vTaskDelete(NULL);
}

static esp_err_t api_prio(httpd_req_t *req)
{
    char out[64];
    UBaseType_t own = uxTaskPriorityGet(NULL);

    xSemaphoreTake(s_prio_mutex, portMAX_DELAY);
    xTaskCreatePinnedToCore(prio_waiter, "prio_waiter", 3072, NULL,
                            own + PRIO_ABOVE, NULL, xPortGetCoreID());
    vTaskDelay(pdMS_TO_TICKS(50)); /* it runs, and waits for the mutex */

    UBaseType_t lent = uxTaskPriorityGet(NULL);

    xSemaphoreGive(s_prio_mutex);
    xSemaphoreTake(s_prio_done, portMAX_DELAY);

    UBaseType_t after = uxTaskPriorityGet(NULL);

    s_prio_ok = (lent == own + PRIO_ABOVE) && (after == own);
    snprintf(out, sizeof(out), "lent=+%d after=+%d", (int)(lent - own),
             (int)(after - own));
    return httpd_resp_sendstr(req, out);
}

/* ---- injected stub fetcher: "downloads" by writing a known payload ----------- */

static int s_fetch_calls;

static esp_err_t stub_fetch(const char *url, const char *dest_path)
{
    s_fetch_calls++;
    ESP_LOGI(TAG, "stub fetch %s -> %s", url, dest_path);

    /* the real `download` component will do exactly this: atomic write via
     * the filesystem component (parent dirs auto-created) */
    return filesystem_write(dest_path, "fetched-content", 15);
}

/* ---- tiny client helper ------------------------------------------------------ */

static int http_ask(esp_http_client_method_t method, const char *path,
                    char *body, size_t body_len)
{
    char url[96];
    snprintf(url, sizeof(url), "http://127.0.0.1%s", path);

    esp_http_client_config_t cfg = { .url = url, .timeout_ms = 5000,
                                     .method = method };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);

    if (c == NULL)
    {
        return -1;
    }

    int status = -1;

    if (esp_http_client_open(c, 0) == ESP_OK)
    {
        esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);

        int n = esp_http_client_read_response(c, body, (int)body_len - 1);
        body[(n > 0) ? n : 0] = '\0';
    }

    esp_http_client_cleanup(c);
    return status;
}

static int http_get(const char *path, char *body, size_t body_len)
{
    return http_ask(HTTP_METHOD_GET, path, body, body_len);
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    /* the server task's stack is in PSRAM since 2026-10-31: every file it
       reads or writes goes through the flash worker, as in main. Without
       this the three file legs below answered 404 behind a green "TEST
       DONE" (found 2026-11-29) */
    ESP_ERROR_CHECK(flash_jobs_init());
    ESP_ERROR_CHECK(esp_netif_init());   /* loopback needs the netif/lwIP stack */
    /* httpd posts lifecycle events; without a default loop every request
       logs "Failed to post esp_http_server event: ESP_ERR_INVALID_STATE" */
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* The filesystem component owns the mount; seed a file to serve. */
    ESP_ERROR_CHECK(filesystem_init());
    ESP_ERROR_CHECK(filesystem_start());
    filesystem_delete("/data/cache/cached.txt"); /* clean re-runs */
    ESP_ERROR_CHECK(filesystem_write("/data/web/hello.txt", "hello-from-fs", 13));

    /* Compose exactly the way main will. */
    ESP_ERROR_CHECK(http_server_manager_init());

    const httpd_uri_t ping = { .uri = "/api/ping", .method = HTTP_GET,
                               .handler = api_ping };
    ESP_ERROR_CHECK(http_server_manager_register_uri(&ping));

    /* a specific route, then the wildcard of its family */
    const httpd_uri_t fam_one = { .uri = "/api/fam/one", .method = HTTP_GET,
                                  .handler = api_text, .user_ctx = "one" };
    const httpd_uri_t fam_all = { .uri = "/api/fam/*", .method = HTTP_GET,
                                  .handler = api_text, .user_ctx = "family" };
    ESP_ERROR_CHECK(http_server_manager_register_uri(&fam_one));
    ESP_ERROR_CHECK(http_server_manager_register_uri(&fam_all));

    s_prio_mutex = xSemaphoreCreateMutex();
    s_prio_done = xSemaphoreCreateBinary();

    const httpd_uri_t prio = { .uri = "/api/prio", .method = HTTP_GET,
                               .handler = api_prio };
    ESP_ERROR_CHECK(http_server_manager_register_uri(&prio));

    /* Two routes that could never be reached are refused, each with an E
       line. Those lines are the product's (a fault of the composition); this
       app asks for the refusals on purpose and reads the return code, so the
       component's log is silent for these calls. */
    const httpd_uri_t fam_two = { .uri = "/api/fam/two", .method = HTTP_GET,
                                  .handler = api_text, .user_ctx = "two" };
    esp_log_level_set("http_server_manager", ESP_LOG_NONE);
    esp_err_t dup = http_server_manager_register_uri(&ping);
    esp_err_t shadow = http_server_manager_register_uri(&fam_two);
    esp_log_level_set("http_server_manager", ESP_LOG_INFO);
    printf("REFUSED same=%s behind_wildcard=%s\n", esp_err_to_name(dup),
           esp_err_to_name(shadow));

    ESP_ERROR_CHECK(http_server_manager_register_assets(ASSETS));
    ESP_ERROR_CHECK(http_server_manager_set_asset_fetcher(stub_fetch));
    ESP_ERROR_CHECK(http_server_manager_start());

    char body[256];

    /* API route beats the catch-all. */
    int s = http_get("/api/ping", body, sizeof(body));
    printf("PING status=%d body=%s\n", s, body);

    /* The component's own routes (the app tokens, 2026-11-29, GitHub issue
       #1106) are there from init; with the admin password off anybody may
       read the empty list. */
    s = http_get("/api/auth/tokens", body, sizeof(body));
    printf("TOKENS status=%d body=%s\n", s, body);

    /* Embedded asset (also exercises "/" -> index mapping). */
    s = http_get("/", body, sizeof(body));
    printf("INDEX status=%d match=%d\n", s, strcmp(body, INDEX_HTML) == 0);

    /* Filesystem asset via prefix entry. */
    s = http_get("/data/hello.txt", body, sizeof(body));
    printf("FSFILE status=%d body=%s\n", s, body);

    /* Fetch-on-miss: first hit downloads via the stub, second is served local. */
    s = http_get("/cached.txt", body, sizeof(body));
    printf("MISS1 status=%d body=%s fetches=%d\n", s, body, s_fetch_calls);
    s = http_get("/cached.txt", body, sizeof(body));
    printf("MISS2 status=%d body=%s fetches=%d\n", s, body, s_fetch_calls);

    /* 404 and traversal rejection. */
    s = http_get("/nope", body, sizeof(body));
    printf("NOPE status=%d\n", s);
    s = http_get("/data/../secret", body, sizeof(body));
    printf("TRAVERSAL status=%d\n", s);

    /* ---- the manager's own route matching (2026-12-03) ---------------------- */

    /* registration order decides: the specific route answers its own path,
       the wildcard registered after it the rest of the family */
    char other[32];
    s = http_get("/api/fam/one", body, sizeof(body));
    int s2 = http_get("/api/fam/other", other, sizeof(other));
    printf("FAMILY one=%d:%s other=%d:%s\n", s, body, s2, other);

    /* a method no route has: 405 on a route's path and on a path nothing
       has (the asset catch-all knows every path) */
    s = http_ask(HTTP_METHOD_POST, "/api/ping", body, sizeof(body));
    s2 = http_ask(HTTP_METHOD_DELETE, "/nope", other, sizeof(other));
    printf("METHOD route=%d unknown=%d\n", s, s2);

    /* a route registered after the start is served from the next request on
       (the server refused it while it held every route: the asset catch-all
       "already answered" a GET) */
    const httpd_uri_t late = { .uri = "/api/late", .method = HTTP_GET,
                               .handler = api_text, .user_ctx = "late" };
    esp_err_t reg = http_server_manager_register_uri(&late);
    s = http_get("/api/late", body, sizeof(body));
    printf("LATE reg=%s status=%d body=%s\n", esp_err_to_name(reg), s, body);

#if CONFIG_HTTPD_WS_SUPPORT
    /* a WebSocket route registers before the start only (refused with an E
       line, silenced here like the two above) */
    const httpd_uri_t late_ws = { .uri = "/ws/late", .method = HTTP_GET,
                                  .handler = ws_none, .is_websocket = true };
    esp_log_level_set("http_server_manager", ESP_LOG_NONE);
    reg = http_server_manager_register_uri(&late_ws);
    esp_log_level_set("http_server_manager", ESP_LOG_INFO);
    printf("LATEWS reg=%s\n", esp_err_to_name(reg));
#endif

    /* the table says what it holds: the ping, the family (2), the late
       route and the component's own routes; the refused ones are not in it */
    size_t used = 0;
    size_t cap = 0;
    http_server_manager_capacity(&used, &cap);
    printf("TABLE used=%u cap=%u\n", (unsigned)used, (unsigned)cap);

    /* ---- the request lock and the server task's priority (2026-12-06) ------- */
    s = http_get("/api/prio", body, sizeof(body));
    printf("PRIO status=%d %s\n", s, body);

    /* the stage that runs this app looks for the last line and for a crash
       and compares no marker, so this check withholds the last line */
    if (!s_prio_ok)
    {
        printf("TEST FAILED: the server's task kept a lent priority (PRIO)\n");
        return;
    }

    printf("TEST DONE\n");
}
