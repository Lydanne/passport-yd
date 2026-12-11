#include "movement_transfer.h"

#include <fcntl.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "lwip/sockets.h"
#include "movement_backup.h"
#include "movement_backup_store.h"
#include "movement_dns.h"
#include "nvs_flash.h"

#define SECOND_US INT64_C(1000000)
#define CLOCK_SESSION_US (60 * SECOND_US)
#define RESPONSE_GRACE_US (2 * SECOND_US)

extern const char transfer_page[] __asm__("_binary_movement_transfer_html_start");

// These response strings are drawn by the browser's font.
static const char use_device_address[] = "请使用设备屏幕上的地址"; // glyph-check: ignore
static const char closed_transfer[] = "本次传输已结束，请在设备上重新开启热点"; // glyph-check: ignore
static const char out_of_memory[] = "设备内存不足，请稍后重试"; // glyph-check: ignore
static const char staging_failed[] = "设备无法暂存备份，请稍后重试"; // glyph-check: ignore
static const char use_device_page[] = "请从设备网页发起操作"; // glyph-check: ignore
static const char invalid_size[] = "备份文件大小不正确"; // glyph-check: ignore
static const char incomplete_file[] = "文件未收完整，请重试"; // glyph-check: ignore
static const char invalid_file[] = "备份格式有误或文件已损坏"; // glyph-check: ignore
static const char import_pending[] = "请先完成当前导入"; // glyph-check: ignore
static const char storage_failed[] = "设备存储异常，请重启设备后再试"; // glyph-check: ignore
static const char invalid_import_action[] = "导入请求无效，请刷新页面"; // glyph-check: ignore
static const char record_pending[] = "正在更新记录，请稍后重试"; // glyph-check: ignore
static const char stale_record[] = "记录已变化，请刷新后重试"; // glyph-check: ignore
static const char invalid_record[] = "记录操作无效"; // glyph-check: ignore
static const char invalid_clock[] = "手机时间无效，请检查日期和时间"; // glyph-check: ignore
static const char clock_received[] = "已发送手机时间，请查看设备屏幕"; // glyph-check: ignore

static httpd_handle_t s_server;
static esp_netif_t *s_ap;
static int s_dns_socket = -1;
static uint32_t s_portal_address;
static bool s_network_initialized, s_event_loop_ready, s_wifi_initialized, s_wifi_running;
static atomic_bool s_needs_clock, s_clock_pending;
// Close and accept a write through one atomic state so an accepted write can drain.
enum { TRANSFER_OPEN = 0, TRANSFER_WRITING = 1u << 0, TRANSFER_CLOSING = 1u << 1 };
static atomic_uint s_access = TRANSFER_CLOSING;
static atomic_bool s_storage_failed;
static atomic_int s_event;
static atomic_int s_import_status;
static atomic_uint s_import_count;
// The HTTP task issues a ticket for each staged file to reject a stale confirmation.
static uint32_t s_import_ticket;
static const movement_log_t *s_log, *s_monitor;
enum { RECORD_IDLE, RECORD_WORKING, RECORD_SAVED, RECORD_FAILED };
static atomic_int s_record_status;
static atomic_uint s_record_revision;
static uint32_t s_record_ticket;
static movement_record_change_t s_record_change;
static int64_t s_clock_deadline, s_clock_finished_at;
// Ownership passes to the app with MOVEMENT_TRANSFER_UPLOADED.
static movement_transfer_upload_t s_upload;
// The HTTP task publishes this once per session using s_clock_pending.
static movement_clock_sample_t s_phone_clock;

static bool accepting_requests(void)
{
    return !(atomic_load(&s_access) & TRANSFER_CLOSING) &&
           (s_log || (atomic_load(&s_event) == MOVEMENT_TRANSFER_ACTIVE &&
                      esp_timer_get_time() < s_clock_deadline));
}

static bool accept_write(void)
{
    unsigned expected = TRANSFER_OPEN;
    return atomic_compare_exchange_strong(&s_access, &expected, TRANSFER_WRITING);
}

bool movement_transfer_request_stop(void)
{
    return !(atomic_fetch_or(&s_access, TRANSFER_CLOSING) & TRANSFER_WRITING);
}

static esp_err_t reply_error(httpd_req_t *request, const char *status, const char *message)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(request, "Connection", "close");
    httpd_resp_sendstr(request, message);
    // Close the connection without draining a rejected request body.
    return ESP_FAIL;
}

static bool local_host(httpd_req_t *request)
{
    char host[sizeof(MOVEMENT_TRANSFER_HOST ":80")];
    return httpd_req_get_hdr_value_str(request, "Host", host, sizeof(host)) == ESP_OK &&
           (!strcmp(host, MOVEMENT_TRANSFER_HOST) || !strcmp(host, MOVEMENT_TRANSFER_HOST ":80"));
}

static bool check_request(httpd_req_t *request)
{
    if (!local_host(request)) {
        reply_error(request, "403 Forbidden", use_device_address);
        return false;
    }
    if (!accepting_requests()) {
        reply_error(request, "409 Conflict", closed_transfer);
        return false;
    }
    if (request->method == HTTP_POST) {
        // Cross-origin forms cannot set this header and the server has no CORS preflight.
        char intent[2];
        if (httpd_req_get_hdr_value_str(request, "X-Passport-Transfer", intent, sizeof(intent)) != ESP_OK ||
            strcmp(intent, "1")) {
            reply_error(request, "403 Forbidden", use_device_page);
            return false;
        }
    }
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    return true;
}

static bool receive_body(httpd_req_t *request, char *data, size_t size)
{
    for (size_t received = 0; received < size;) {
        int bytes = accepting_requests() ?
                    httpd_req_recv(request, data + received, size - received) : 0;
        if (bytes <= 0) {
            return false;
        }
        received += (size_t)bytes;
    }
    return true;
}

static bool check_storage(httpd_req_t *request)
{
    if (atomic_load(&s_storage_failed)) {
        reply_error(request, "503 Service Unavailable", storage_failed);
        return false;
    }
    return true;
}

static bool check_file_request(httpd_req_t *request)
{
    if (!check_request(request)) {
        return false;
    }
    if (atomic_load(&s_record_status) == RECORD_WORKING) {
        reply_error(request, "409 Conflict", record_pending);
        return false;
    }
    // Hold new file operations until the app releases the staged upload.
    movement_import_status_t status = atomic_load(&s_import_status);
    if (status == MOVEMENT_IMPORT_CHECKING || status == MOVEMENT_IMPORT_READY ||
        status == MOVEMENT_IMPORT_SAVING || status == MOVEMENT_IMPORT_CANCELLING) {
        reply_error(request, "409 Conflict", import_pending);
        return false;
    }
    // The app latches a storage failure before publishing the operation result.
    return check_storage(request);
}

static esp_err_t redirect_to_portal(httpd_req_t *request)
{
    httpd_resp_set_status(request, "302 Found");
    httpd_resp_set_hdr(request, "Location", "http://" MOVEMENT_TRANSFER_HOST "/");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, "Open the device portal.");
}

static esp_err_t portal_not_found(httpd_req_t *request, httpd_err_code_t code)
{
    if (request->method == HTTP_GET && !local_host(request) && accepting_requests()) {
        return redirect_to_portal(request);
    }
    return httpd_resp_send_err(request, code, NULL);
}

static esp_err_t serve_page(httpd_req_t *request)
{
    if (!local_host(request) && accepting_requests()) {
        return redirect_to_portal(request);
    }
    if (!check_request(request)) {
        return ESP_FAIL;
    }
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Content-Security-Policy",
        "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
        "connect-src 'self'; base-uri 'none'; frame-ancestors 'none'");
    return httpd_resp_sendstr(request, transfer_page);
}

static esp_err_t serve_session(httpd_req_t *request)
{
    if (!check_request(request)) {
        return ESP_FAIL;
    }
    char body[48];
    snprintf(body, sizeof(body), "{\"backup\":%s,\"clock\":%s}",
             s_log ? "true" : "false", atomic_load(&s_needs_clock) ? "true" : "false");
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, body);
}

static bool read_decimal(const char **input, uint32_t *value);

static bool optional_number(const char *query, const char *key, uint32_t *number)
{
    char value[sizeof("4294967295")];
    const char *cursor = value;
    esp_err_t error = httpd_query_key_value(query, key, value, sizeof(value));
    return error == ESP_ERR_NOT_FOUND || (error == ESP_OK && read_decimal(&cursor, number) && !*cursor);
}

static esp_err_t serve_records(httpd_req_t *request)
{
    if (!check_request(request)) {
        return ESP_FAIL;
    }
    // HTTP handlers are serialized. A confirmation can only start a write
    // before or after this handler, and the app marks it SAVING before writing.
    if (atomic_load(&s_import_status) == MOVEMENT_IMPORT_SAVING) {
        return reply_error(request, "409 Conflict", import_pending);
    }

    if (atomic_load(&s_record_status) == RECORD_WORKING) {
        return reply_error(request, "409 Conflict", record_pending);
    }
    if (!check_storage(request)) {
        return ESP_FAIL;
    }
    char query[64] = {0};
    uint32_t page = 0, filter = MOVEMENT_FILTER_ALL, day = UINT32_MAX;
    esp_err_t error = httpd_req_get_url_query_str(request, query, sizeof(query));
    if ((error != ESP_OK && error != ESP_ERR_NOT_FOUND) ||
        (error == ESP_OK && (!optional_number(query, "page", &page) || !optional_number(query, "kind", &filter) ||
                            !optional_number(query, "day", &day))) || filter >= MOVEMENT_FILTER_COUNT ||
        (day != UINT32_MAX && (day > UINT32_MAX / MOVEMENT_DAY || !movement_stamp_valid(day * MOVEMENT_DAY)))) {
        return reply_error(request, "400 Bad Request", invalid_record);
    }
    movement_range_t range = day == UINT32_MAX ? (movement_range_t){.end = UINT32_MAX} : movement_day_range((int)day);
    movement_history_t history = movement_web_history(s_log, range, filter, page);
    char revision[sizeof("4294967295")];
    snprintf(revision, sizeof(revision), "%u", atomic_load(&s_record_revision));
    httpd_resp_set_hdr(request, "X-Passport-Revision", revision);
    httpd_resp_set_type(request, "application/json");
    char body[192 + MOVEMENT_WEB_HISTORY_ROWS * sizeof(",[4294967295,3,255,4294967295,4096,65535,1]")];
    size_t used = snprintf(body, sizeof(body), "{\"page\":%u,\"total\":%u,\"pageSize\":%u,\"entries\":[",
                           history.page, history.total, (unsigned)MOVEMENT_WEB_HISTORY_ROWS);
    for (unsigned i = 0; i < history.count; ++i) {
        movement_record_t record = history.records[i];
        uint16_t seconds = movement_record_duration(record);
        char duration[sizeof("65535")] = "null";
        if (seconds != MOVEMENT_DURATION_UNKNOWN) {
            snprintf(duration, sizeof(duration), "%u", (unsigned)seconds);
        }
        unsigned flags = record.flags & (movement_record_is_timed(record) ? MOVEMENT_KIND_BIT : MOVEMENT_RECORD_FLAGS);
        used += snprintf(body + used, sizeof(body) - used, "%s[%" PRIu32 ",%u,%u,%" PRIu32 ",%u,%s,%u]",
                         i ? "," : "", record.stamp, flags, (unsigned)movement_record_heart(record).automatic_bpm,
                         history.sequences[i], history.ordinal[i], duration, (unsigned)(seconds == MOVEMENT_DURATION_LIMIT));
    }
    used += snprintf(body + used, sizeof(body) - used, "],\"duration\":[");
    for (unsigned i = 0; i < MOVEMENT_KIND_COUNT; ++i) {
        movement_duration_stats_t stats = history.duration[i];
        used += snprintf(body + used, sizeof(body) - used, "%s[%u,%" PRIu32 ",%u,%u,%" PRIu32 "]",
                         i ? "," : "", (unsigned)stats.count, movement_duration_mean_tenths(stats),
                         (unsigned)stats.shortest, (unsigned)stats.longest, stats.seconds);
    }
    snprintf(body + used, sizeof(body) - used, "]}");
    return httpd_resp_sendstr(request, body);
}

static esp_err_t send_import_status(httpd_req_t *request)
{
    static const char *const names[] = {
        [MOVEMENT_IMPORT_IDLE] = "idle", [MOVEMENT_IMPORT_CHECKING] = "checking",
        [MOVEMENT_IMPORT_READY] = "ready", [MOVEMENT_IMPORT_SAVING] = "saving",
        [MOVEMENT_IMPORT_CANCELLING] = "cancelling", [MOVEMENT_IMPORT_SAVED] = "saved",
        [MOVEMENT_IMPORT_NO_CHANGES] = "no_changes", [MOVEMENT_IMPORT_FULL] = "full",
        [MOVEMENT_IMPORT_FAILED] = "failed", [MOVEMENT_IMPORT_CANCELLED] = "cancelled",
        [MOVEMENT_IMPORT_INVALID] = "invalid",
    };
    movement_import_status_t status = atomic_load(&s_import_status);
    char body[80];
    snprintf(body, sizeof(body), "{\"ticket\":%" PRIu32 ",\"state\":\"%s\",\"count\":%u}",
             s_import_ticket, names[status], atomic_load(&s_import_count));
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, body);
}

static esp_err_t serve_import_status(httpd_req_t *request)
{
    return check_request(request) ? send_import_status(request) : ESP_FAIL;
}

static bool send_backup_chunk(void *context, const uint8_t *data, size_t size)
{
    return httpd_resp_send_chunk(context, (const char *)data, size) == ESP_OK;
}

static esp_err_t export_backup(httpd_req_t *request)
{
    if (!check_file_request(request)) {
        return ESP_FAIL;
    }
    movement_backup_format_t format = MOVEMENT_BACKUP_YUNJI;
    if (strcmp(request->uri, "/backup/td/full") == 0) {
        format = MOVEMENT_BACKUP_TD;
    } else if (strcmp(request->uri, "/backup/td") == 0) {
        format = MOVEMENT_BACKUP_TD_HEART;
    }
    httpd_resp_set_type(request, "application/octet-stream");
    static const char *const downloads[] = {
        [MOVEMENT_BACKUP_YUNJI] = "attachment; filename=passport-yd.tdbak",
        [MOVEMENT_BACKUP_TD] = "attachment; filename=passport-td.tdbak",
        [MOVEMENT_BACKUP_TD_HEART] = "attachment; filename=passport-td-heart.tdbak",
    };
    httpd_resp_set_hdr(request, "Content-Disposition", downloads[format]);
    if (!movement_backup_stream(s_log, s_monitor, format, send_backup_chunk, request)) {
        return ESP_FAIL;
    }
    esp_err_t error = httpd_resp_send_chunk(request, NULL, 0);
    if (error == ESP_OK) {
        atomic_store(&s_event, MOVEMENT_TRANSFER_EXPORTED);
    }
    return error;
}

static bool receive_backup_chunk(void *context, uint8_t *data, size_t size)
{
    return receive_body(context, (char *)data, size);
}

static esp_err_t stage_backup(httpd_req_t *request, size_t size)
{
    uint8_t bytes[1024];
    if (!receive_body(request, (char *)bytes, MOVEMENT_BACKUP_HEADER_SIZE)) {
        return reply_error(request, "408 Request Timeout", incomplete_file);
    }
    if (!movement_backup_buffer_size(bytes, size)) {
        return reply_error(request, "400 Bad Request", invalid_file);
    }
    if (movement_backup_stage_begin(size) != ESP_OK ||
        movement_backup_stage_write(0, bytes, MOVEMENT_BACKUP_HEADER_SIZE) != ESP_OK) {
        return reply_error(request, "503 Service Unavailable", staging_failed);
    }
    for (size_t offset = MOVEMENT_BACKUP_HEADER_SIZE; offset < size;) {
        size_t length = size - offset < sizeof(bytes) ? size - offset : sizeof(bytes);
        if (!receive_body(request, (char *)bytes, length)) {
            return reply_error(request, "408 Request Timeout", incomplete_file);
        }
        if (movement_backup_stage_write(offset, bytes, length) != ESP_OK) {
            return reply_error(request, "503 Service Unavailable", staging_failed);
        }
        offset += length;
    }
    return ESP_OK;
}

static esp_err_t import_backup(httpd_req_t *request)
{
    if (!check_file_request(request)) {
        return ESP_FAIL;
    }
    size_t size = request->content_len;
    if (size < MOVEMENT_BACKUP_HEADER_SIZE || size > MOVEMENT_BACKUP_MAX_SIZE) {
        return reply_error(request, "400 Bad Request", invalid_size);
    }
    movement_transfer_upload_t upload = {0};
    if (movement_backup_stage_available()) {
        if (stage_backup(request, size) != ESP_OK) {
            return ESP_FAIL;
        }
        upload.staged_size = size;
    } else {
        switch (movement_backup_load(size, receive_backup_chunk, request, &upload.bundle)) {
        case MOVEMENT_BACKUP_LOAD_INVALID:
            return reply_error(request, "400 Bad Request", invalid_file);
        case MOVEMENT_BACKUP_LOAD_INCOMPLETE:
            return reply_error(request, "408 Request Timeout", incomplete_file);
        case MOVEMENT_BACKUP_LOAD_NO_MEMORY:
            return reply_error(request, "503 Service Unavailable", out_of_memory);
        case MOVEMENT_BACKUP_LOAD_OK:
            break;
        }
    }
    if (!accepting_requests()) {
        movement_backup_free_bundle(&upload.bundle);
        return reply_error(request, "409 Conflict", closed_transfer);
    }

    s_upload = upload;
    if (atomic_load(&s_import_status) == MOVEMENT_IMPORT_IDLE) {
        s_import_ticket += esp_random();
    }
    ++s_import_ticket;
    movement_transfer_set_import_status(MOVEMENT_IMPORT_CHECKING, 0);
    atomic_store(&s_event, MOVEMENT_TRANSFER_UPLOADED);
    return send_import_status(request);
}

static esp_err_t act_on_import(httpd_req_t *request)
{
    if (!check_request(request)) {
        return ESP_FAIL;
    }
    char action[sizeof("c4294967295")];
    char ticket[sizeof("4294967295")];
    size_t size = request->content_len;
    if (size < 2 || size >= sizeof(action) || !receive_body(request, action, size)) {
        return reply_error(request, "400 Bad Request", invalid_import_action);
    }
    action[size] = '\0';
    snprintf(ticket, sizeof(ticket), "%" PRIu32, s_import_ticket);
    if ((action[0] != 's' && action[0] != 'c') || size != strlen(ticket) + 1 ||
        memcmp(action + 1, ticket, size - 1) != 0) {
        return reply_error(request, "409 Conflict", invalid_import_action);
    }
    if (!accepting_requests()) {
        return reply_error(request, "409 Conflict", closed_transfer);
    }

    // Repeated actions on the same ticket just report its current state.
    if (atomic_load(&s_import_status) == MOVEMENT_IMPORT_READY) {
        bool save = action[0] == 's';
        if (save && !check_storage(request)) {
            return ESP_FAIL;
        }
        if (save && !accept_write()) {
            return reply_error(request, "409 Conflict", closed_transfer);
        }
        atomic_store(&s_import_status, save ? MOVEMENT_IMPORT_SAVING : MOVEMENT_IMPORT_CANCELLING);
        atomic_store(&s_event, save ? MOVEMENT_TRANSFER_IMPORT_CONFIRMED : MOVEMENT_TRANSFER_IMPORT_CANCELLED);
    }
    return send_import_status(request);
}

static bool read_decimal(const char **input, uint32_t *value)
{
    const char *cursor = *input;
    uint64_t number = 0;
    while (*cursor >= '0' && *cursor <= '9') {
        number = number * 10 + (unsigned)(*cursor - '0');
        if (number > UINT32_MAX) {
            return false;
        }
        ++cursor;
    }
    if (cursor == *input) {
        return false;
    }
    *input = cursor;
    *value = number;
    return true;
}

static esp_err_t send_record_status(httpd_req_t *request)
{
    static const char *const states[] = {
        [RECORD_IDLE] = "idle", [RECORD_WORKING] = "saving", [RECORD_SAVED] = "saved", [RECORD_FAILED] = "failed",
    };
    char ticket[sizeof("4294967295")];
    snprintf(ticket, sizeof(ticket), "%" PRIu32, s_record_ticket);
    httpd_resp_set_hdr(request, "X-Passport-Record-Ticket", ticket);
    httpd_resp_set_type(request, "text/plain");
    return httpd_resp_sendstr(request, states[atomic_load(&s_record_status)]);
}

static esp_err_t serve_record_status(httpd_req_t *request)
{
    if (!check_request(request)) {
        return ESP_FAIL;
    }
    char ticket[sizeof("4294967295")];
    uint32_t number;
    const char *cursor = ticket;
    if (httpd_req_get_hdr_value_str(request, "X-Passport-Record-Ticket", ticket, sizeof(ticket)) != ESP_OK ||
        !read_decimal(&cursor, &number) || *cursor || number != s_record_ticket ||
        atomic_load(&s_record_status) == RECORD_IDLE) {
        return reply_error(request, "409 Conflict", stale_record);
    }
    return send_record_status(request);
}

static esp_err_t change_record(httpd_req_t *request)
{
    if (!check_file_request(request)) {
        return ESP_FAIL;
    }
    char body[sizeof("e4294967295,4294967295,4294967295")];
    size_t size = request->content_len;
    if (size < 4 || size >= sizeof(body) || !receive_body(request, body, size) || memchr(body, 0, size)) {
        return reply_error(request, "400 Bad Request", invalid_record);
    }
    body[size] = '\0';
    const char *cursor = body + 1;
    uint32_t revision;
    movement_record_change_t change = {.remove = body[0] == 'd'};
    if ((!change.remove && body[0] != 'e') || !read_decimal(&cursor, &revision) || *cursor++ != ',' ||
        !read_decimal(&cursor, &change.sequence) ||
        (!change.remove && (*cursor++ != ',' || !read_decimal(&cursor, &change.stamp) ||
                            !movement_stamp_valid(change.stamp))) || *cursor) {
        return reply_error(request, "400 Bad Request", invalid_record);
    }
    if (!accepting_requests() || revision != atomic_load(&s_record_revision) ||
        !movement_log_contains(s_log, change.sequence)) {
        return reply_error(request, "409 Conflict", stale_record);
    }
    if (!accept_write()) {
        return reply_error(request, "409 Conflict", closed_transfer);
    }
    s_record_change = change;
    ++s_record_ticket;
    atomic_store(&s_record_status, RECORD_WORKING);
    atomic_store(&s_event, MOVEMENT_TRANSFER_RECORD_CHANGE);
    return send_record_status(request);
}

static esp_err_t receive_clock(httpd_req_t *request)
{
    if (!check_request(request)) {
        return ESP_FAIL;
    }
    if (!atomic_load(&s_needs_clock)) {
        return reply_error(request, "409 Conflict", closed_transfer);
    }
    char digits[MOVEMENT_PHONE_TIME_MAX_DIGITS];
    size_t size = request->content_len;
    if (!size || size > sizeof(digits)) {
        return reply_error(request, "400 Bad Request", invalid_clock);
    }
    if (!receive_body(request, digits, size) || !accepting_requests()) {
        return reply_error(request, "408 Request Timeout", closed_transfer);
    }
    if (!movement_clock_parse(digits, size, esp_timer_get_time(), &s_phone_clock)) {
        return reply_error(request, "400 Bad Request", invalid_clock);
    }

    atomic_store(&s_needs_clock, false);
    atomic_store(&s_clock_pending, true);
    if (!s_log) {
        s_clock_finished_at = esp_timer_get_time();
        atomic_store(&s_event, MOVEMENT_TRANSFER_CLOCK_RECEIVED);
    }
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(request, clock_received);
}

static esp_err_t start_server(void)
{
    static const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = serve_page},
        {.uri = "/session", .method = HTTP_GET, .handler = serve_session},
        {.uri = "/clock", .method = HTTP_POST, .handler = receive_clock},
        // Register data routes only when management was opened on the device.
        {.uri = "/records", .method = HTTP_GET, .handler = serve_records},
        {.uri = "/record", .method = HTTP_GET, .handler = serve_record_status},
        {.uri = "/record", .method = HTTP_POST, .handler = change_record},
        {.uri = "/backup", .method = HTTP_GET, .handler = export_backup},
        {.uri = "/backup/td", .method = HTTP_GET, .handler = export_backup},
        {.uri = "/backup/td/full", .method = HTTP_GET, .handler = export_backup},
        {.uri = "/restore", .method = HTTP_POST, .handler = import_backup},
        {.uri = "/restore", .method = HTTP_GET, .handler = serve_import_status},
        {.uri = "/restore/action", .method = HTTP_POST, .handler = act_on_import},
    };
    const size_t route_count = s_log ? sizeof(routes) / sizeof(routes[0]) : 3;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = route_count;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;
    esp_err_t error = httpd_start(&s_server, &config);
    for (size_t i = 0; error == ESP_OK && i < route_count; ++i) {
        error = httpd_register_uri_handler(s_server, &routes[i]);
    }
    return error == ESP_OK ? httpd_register_err_handler(s_server, HTTPD_404_NOT_FOUND, portal_not_found) : error;
}

static esp_err_t start_portal_dns(void)
{
    esp_netif_ip_info_t info;
    esp_err_t error = esp_netif_get_ip_info(s_ap, &info);
    if (error != ESP_OK) {
        return error;
    }
    const struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = info.ip.addr,
    };
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        return ESP_FAIL;
    }
    if (fcntl(fd, F_SETFL, O_NONBLOCK) == -1 || bind(fd, (const struct sockaddr *)&local, sizeof(local)) != 0) {
        close(fd);
        return ESP_FAIL;
    }

    // DHCP must advertise the portal's DNS address before the first client joins.
    esp_netif_dns_info_t dns = {.ip = {.type = ESP_IPADDR_TYPE_V4, .u_addr.ip4 = info.ip}};
    uint8_t offer_dns = 1;
    error = esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &dns);
    if (error == ESP_OK) {
        error = esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                      &offer_dns, sizeof(offer_dns));
    }
    if (error != ESP_OK) {
        close(fd);
        return error;
    }
    s_portal_address = info.ip.addr;
    s_dns_socket = fd;
    return ESP_OK;
}

static void poll_portal_dns(void)
{
    if (s_dns_socket < 0) {
        return;
    }
    // Bound work per app tick. One extra byte identifies oversized requests.
    static uint8_t packet[MOVEMENT_DNS_MAX_SIZE + 1];
    for (unsigned i = 0; i < 4; ++i) {
        struct sockaddr_in peer;
        socklen_t peer_size = sizeof(peer);
        ssize_t size = recvfrom(s_dns_socket, packet, sizeof(packet), 0,
                                (struct sockaddr *)&peer, &peer_size);
        if (size < 0) {
            return;
        }
        size_t reply_size = movement_dns_reply(packet, (size_t)size, sizeof(packet), s_portal_address);
        if (reply_size) {
            sendto(s_dns_socket, packet, reply_size, 0, (const struct sockaddr *)&peer, peer_size);
        }
    }
}

static esp_err_t prepare_network(void)
{
    if (!s_network_initialized) {
        // The default NVS is used only for PHY calibration. Records live separately.
        esp_err_t error = nvs_flash_init();
        if (error != ESP_OK) {
            return error;
        }
        error = esp_netif_init();
        if (error != ESP_OK) {
            return error;
        }
        s_network_initialized = true;
    }
    if (!s_event_loop_ready) {
        esp_err_t error = esp_event_loop_create_default();
        if (error != ESP_OK) {
            return error;
        }
        s_event_loop_ready = true;
    }

    esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_WIFI_AP();
    s_ap = esp_netif_new(&netif_config);
    if (!s_ap) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t error = esp_netif_attach_wifi_ap(s_ap);
    return error == ESP_OK ? esp_wifi_set_default_wifi_ap_handlers() : error;
}

esp_err_t movement_transfer_start(const movement_log_t *log, const movement_log_t *monitor, bool needs_clock,
                                  char ssid[MOVEMENT_TRANSFER_SSID_SIZE])
{
    if (s_server || s_ap || s_wifi_initialized || s_upload.bundle.details || s_upload.staged_size || s_dns_socket >= 0) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t mac[6];
    esp_err_t error = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (error != ESP_OK) {
        return error;
    }
    error = prepare_network();
    if (error != ESP_OK) {
        return error;
    }
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    config.nvs_enable = 0;
    error = esp_wifi_init(&config);
    if (error != ESP_OK) {
        return error;
    }
    s_wifi_initialized = true;
    wifi_config_t ap = {
        .ap = {
            .channel = 1,
            .max_connection = 1,
            .authmode = WIFI_AUTH_OPEN,
        },
    };
    snprintf(ssid, MOVEMENT_TRANSFER_SSID_SIZE, "Passport-TD-%02x%02x%02x",
             (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
    memcpy(ap.ap.ssid, ssid, MOVEMENT_TRANSFER_SSID_SIZE);
    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error == ESP_OK) {
        error = esp_wifi_set_mode(WIFI_MODE_AP);
    }
    if (error == ESP_OK) {
        error = esp_wifi_set_config(WIFI_IF_AP, &ap);
    }
    if (error != ESP_OK) {
        return error;
    }

    s_log = log;
    s_monitor = monitor;
    atomic_store(&s_record_revision, esp_random());
    s_record_ticket = esp_random();
    atomic_store(&s_record_status, RECORD_IDLE);
    s_clock_deadline = esp_timer_get_time() + CLOCK_SESSION_US;
    atomic_store(&s_event, MOVEMENT_TRANSFER_ACTIVE);
    atomic_store(&s_needs_clock, needs_clock);
    movement_transfer_set_import_status(MOVEMENT_IMPORT_IDLE, 0);
    atomic_store(&s_access, TRANSFER_OPEN);
    error = start_server();
    if (error != ESP_OK) {
        return error;
    }
    error = start_portal_dns();
    if (error != ESP_OK) {
        ESP_LOGW("movement_transfer", "Portal DNS unavailable: %s", esp_err_to_name(error));
    }
    s_wifi_running = true;
    return esp_wifi_start();
}

movement_transfer_event_t movement_transfer_poll(int64_t now, unsigned *seconds_left)
{
    if (s_log) {
        poll_portal_dns();
        *seconds_left = 0;
        return atomic_exchange(&s_event, MOVEMENT_TRANSFER_ACTIVE);
    }
    movement_transfer_event_t event = atomic_load(&s_event);
    // Let the browser receive the response before stopping the clock-only AP.
    if (event == MOVEMENT_TRANSFER_CLOCK_RECEIVED) {
        *seconds_left = 0;
        return now >= s_clock_finished_at + RESPONSE_GRACE_US ? event : MOVEMENT_TRANSFER_ACTIVE;
    }
    int64_t remaining = s_clock_deadline - now;
    if (remaining <= 0) {
        *seconds_left = 0;
        return MOVEMENT_TRANSFER_EXPIRED;
    }
    poll_portal_dns();
    *seconds_left = (unsigned)((remaining + SECOND_US - 1) / SECOND_US);
    return MOVEMENT_TRANSFER_ACTIVE;
}

bool movement_transfer_take_clock(movement_clock_sample_t *sample)
{
    if (!atomic_exchange(&s_clock_pending, false)) {
        return false;
    }
    *sample = s_phone_clock;
    return true;
}

movement_transfer_upload_t movement_transfer_take_upload(void)
{
    movement_transfer_upload_t upload = s_upload;
    s_upload = (movement_transfer_upload_t){0};
    return upload;
}

movement_record_change_t movement_transfer_record_change(void)
{
    return s_record_change;
}

void movement_transfer_records_changed(void)
{
    atomic_fetch_add(&s_record_revision, 1);
}

void movement_transfer_finish_record_change(bool changed)
{
    if (changed) {
        movement_transfer_records_changed();
    }
    atomic_fetch_and(&s_access, ~TRANSFER_WRITING);
    atomic_store(&s_record_status, changed ? RECORD_SAVED : RECORD_FAILED);
}

void movement_transfer_storage_failed(void)
{
    atomic_store(&s_storage_failed, true);
}

void movement_transfer_set_import_status(movement_import_status_t status, unsigned count)
{
    atomic_store(&s_import_count, count);
    atomic_store(&s_import_status, status);
}

void movement_transfer_finish_import(movement_import_status_t status, unsigned count)
{
    atomic_fetch_and(&s_access, ~TRANSFER_WRITING);
    movement_transfer_set_import_status(status, count);
}

esp_err_t movement_transfer_stop(void)
{
    if (!movement_transfer_request_stop()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_dns_socket >= 0) {
        close(s_dns_socket);
        s_dns_socket = -1;
    }
    esp_err_t error = ESP_OK;
    if (s_wifi_running) {
        error = esp_wifi_stop();
        if (error == ESP_OK || error == ESP_ERR_WIFI_NOT_STARTED || error == ESP_ERR_WIFI_NOT_INIT) {
            s_wifi_running = false;
            error = ESP_OK;
        }
    }
    if (s_server) {
        esp_err_t http_error = httpd_stop(s_server);
        if (http_error == ESP_OK) {
            s_server = NULL;
        } else {
            error = http_error;
        }
    }
    if (error != ESP_OK) {
        return error;
    }
    if (s_wifi_initialized) {
        error = esp_wifi_deinit();
        if (error != ESP_OK && error != ESP_ERR_WIFI_NOT_INIT) {
            return error;
        }
        s_wifi_initialized = false;
    }
    if (s_ap) {
        esp_netif_destroy_default_wifi(s_ap);
        s_ap = NULL;
    }
    movement_backup_free_bundle(&s_upload.bundle);
    s_upload.staged_size = 0;
    atomic_store(&s_clock_pending, false);
    s_log = s_monitor = NULL;
    return ESP_OK;
}
