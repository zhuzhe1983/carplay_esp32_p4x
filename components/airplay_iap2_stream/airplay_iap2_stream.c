/* SPDX-License-Identifier: GPL-3.0-or-later
 * Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).
 * See NOTICE.md. Socket lifecycle, bounded queues and epoch fencing are local. */
#include "airplay_iap2_stream.h"
#include "airplay_iap2_memory.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "lwip/sockets.h"
#include "lwip/tcp.h"
#include "net_port.h"
#include "net_port_address.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>

#define FIFO_BYTES 65536U
#define IO_BYTES 2048U
#define TX_BYTES 4096U
#define KEY_EPOCHS 64U
#define TASK_STACK_BYTES 8192U
static const char *TAG = "airplay_iap2";

typedef struct {
    int listener, client;
    uint16_t port;
    uint32_t generation, network_generation;
    uint8_t key_fingerprint[32];
    bool stop, dead, connected;
    TaskHandle_t task;
    SemaphoreHandle_t stopped;
    airplay_iap2_codec_t *codec;
    uint8_t *rx, *tx, *io, *tx_work;
    size_t rx_head, rx_size, tx_head, tx_size;
    airplay_iap2_stream_exit_cb_t on_exit;
    void *context;
} stream_t;
static StaticSemaphore_t s_gate_storage, s_owner_storage;
static SemaphoreHandle_t s_gate, s_owner;
static stream_t *s_stream;
static uint32_t s_generation;
/* Non-secret SHA256 fingerprints survive stop to reject nonce/key reuse. */
static uint8_t s_used_keys[KEY_EPOCHS][32];
static size_t s_used_key_count;

static void lock(void) { (void)xSemaphoreTake(s_gate, portMAX_DELAY); }
static void unlock(void) { (void)xSemaphoreGive(s_gate); }
static void shutdown_fd(int fd) { if (fd >= 0) (void)shutdown(fd, SHUT_RDWR); }
static void close_fd(int *fd) {
    if (*fd >= 0) { shutdown_fd(*fd); close(*fd); *fd = -1; }
}
static bool active(stream_t *s) {
    return s && !s->stop && !s->dead &&
           s->network_generation == net_port_network_generation();
}
static void ring_put(uint8_t *ring, size_t head, size_t size,
                     const uint8_t *p, size_t n) {
    size_t tail = (head + size) % FIFO_BYTES;
    size_t first = FIFO_BYTES - tail; if (first > n) first = n;
    memcpy(ring + tail, p, first);
    if (n > first) memcpy(ring, p + first, n - first);
}
static void ring_take(uint8_t *ring, size_t *head, size_t *size,
                      uint8_t *p, size_t n) {
    size_t first = FIFO_BYTES - *head; if (first > n) first = n;
    memcpy(p, ring + *head, first);
    mbedtls_platform_zeroize(ring + *head, first);
    if (n > first) {
        memcpy(p + first, ring, n - first);
        mbedtls_platform_zeroize(ring, n - first);
    }
    *head = (*head + n) % FIFO_BYTES; *size -= n;
}
static bool receive_iap(const uint8_t *p, size_t n, void *context) {
    stream_t *s = context;
    lock();
    bool ok = active(s) && n <= FIFO_BYTES - s->rx_size;
    if (ok) { ring_put(s->rx, s->rx_head, s->rx_size, p, n); s->rx_size += n; }
    unlock();
    return ok;
}
static bool send_record(const uint8_t *p, size_t n, void *context) {
    stream_t *s = context;
    size_t sent = 0;
    while (sent < n) {
        lock(); bool ok = active(s); int fd = s->client; unlock();
        if (!ok || fd < 0) return false;
        int result = send(fd, p + sent, n - sent, 0);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        sent += (size_t)result;
    }
    return true;
}
static void wipe_buffer(uint8_t **p, size_t n) {
    if (*p) { mbedtls_platform_zeroize(*p, n); free(*p); *p = NULL; }
}
static void release(stream_t *s) {
    if (!s) return;
    airplay_iap2_codec_destroy(s->codec);
    wipe_buffer(&s->rx, FIFO_BYTES); wipe_buffer(&s->tx, FIFO_BYTES);
    wipe_buffer(&s->io, IO_BYTES); wipe_buffer(&s->tx_work, TX_BYTES);
    if (s->stopped) vSemaphoreDelete(s->stopped);
    mbedtls_platform_zeroize(s, sizeof(*s)); free(s);
}
static void worker(void *context) {
    stream_t *s = context;
    const char *reason = "stopped_or_network_changed";
    int codec_result = AIRPLAY_IAP2_CODEC_OK;
    for (;;) {
        lock(); bool live = active(s); int listener = s->listener; unlock();
        if (!live) break;
        if (listener >= 0) {
            fd_set listeners; FD_ZERO(&listeners); FD_SET(listener, &listeners);
            struct timeval wait = {.tv_sec = 0, .tv_usec = 100000};
            int ready = select(listener + 1, &listeners, NULL, NULL, &wait);
            if (ready < 0) { if (errno == EINTR) continue; reason = "listen_select"; break; }
            if (!ready) continue;
            int client = accept(listener, NULL, NULL);
            if (client < 0) {
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
                reason = "accept"; break;
            }
            struct timeval timeout = {.tv_sec = 0, .tv_usec = 250000};
            int one = 1;
            int flags = fcntl(client, F_GETFL, 0);
            if (flags < 0 || fcntl(client, F_SETFL, flags & ~O_NONBLOCK) < 0 ||
                setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
                setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) {
                close(client); reason = "socket_options"; break;
            }
            (void)setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            lock();
            live = active(s);
            if (live) { s->client = client; s->connected = true; }
            close_fd(&s->listener); unlock();
            if (!live) { close(client); break; }
            ESP_LOGI(TAG, "type130_peer=connected generation=%lu", (unsigned long)s->generation);
        }
        lock();
        live = active(s); int fd = s->client;
        size_t queued = s->tx_size; if (queued > TX_BYTES) queued = TX_BYTES;
        if (live && queued) ring_take(s->tx, &s->tx_head, &s->tx_size, s->tx_work, queued);
        unlock();
        if (!live || fd < 0) break;
        if (queued) {
            codec_result = airplay_iap2_codec_write(s->codec, s->tx_work, queued);
            if (codec_result) { reason = "send"; break; }
        }
        mbedtls_platform_zeroize(s->tx_work, queued);
        /* select bounds queue-to-wire latency without spinning on socket timeout. */
        fd_set readfds; FD_ZERO(&readfds); FD_SET(fd, &readfds);
        struct timeval poll = {.tv_sec = 0, .tv_usec = 10000};
        int ready = select(fd + 1, &readfds, NULL, NULL, &poll);
        if (ready < 0) { if (errno == EINTR) continue; reason = "select"; break; }
        if (!ready) continue;
        int n = recv(fd, s->io, IO_BYTES, 0);
        if (n == 0) {
            codec_result = airplay_iap2_codec_finish(s->codec);
            reason = "peer_eof"; break;
        }
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            reason = "recv"; break;
        }
        codec_result = airplay_iap2_codec_feed(s->codec, s->io, (size_t)n);
        if (codec_result) { reason = "frame"; break; }
        mbedtls_platform_zeroize(s->io, (size_t)n);
    }
    lock();
    s->dead = true; s->connected = false;
    close_fd(&s->client); close_fd(&s->listener);
    mbedtls_platform_zeroize(s->rx, FIFO_BYTES); s->rx_size = 0;
    mbedtls_platform_zeroize(s->tx, FIFO_BYTES); s->tx_size = 0;
    bool unexpected = !s->stop;
    unlock();
    airplay_iap2_codec_destroy(s->codec); s->codec = NULL;
    mbedtls_platform_zeroize(s->io, IO_BYTES);
    mbedtls_platform_zeroize(s->tx_work, TX_BYTES);
    ESP_LOGI(TAG, "type130_peer=closed reason=%s codec=%d unexpected=%d",
             reason, codec_result, unexpected);
    /* The owner joins this task before freeing callback context or buffers. */
    if (unexpected && s->on_exit) s->on_exit(s->context);
    (void)xSemaphoreGive(s->stopped);
    /* Keep a valid handle until the owner observes suspension and deletes it.
     * No stream memory is accessed after the stopped signal. */
    vTaskSuspend(NULL);
    for (;;) vTaskDelay(portMAX_DELAY);
}
esp_err_t airplay_iap2_stream_init(void) {
    if (!s_gate) s_gate = xSemaphoreCreateMutexStatic(&s_gate_storage);
    if (!s_owner) s_owner = xSemaphoreCreateMutexStatic(&s_owner_storage);
    return s_gate && s_owner ? ESP_OK : ESP_ERR_NO_MEM;
}
esp_err_t airplay_iap2_stream_start(const airplay_rtsp_pairing_t *pairing,
    const char *seed, size_t seed_len, airplay_iap2_stream_exit_cb_t on_exit,
    void *context, uint16_t *out_port) {
    if (!out_port) return ESP_ERR_INVALID_ARG;
    *out_port = 0;
    if (!pairing || !seed) return ESP_ERR_INVALID_ARG;
    esp_err_t result = airplay_iap2_stream_init(); if (result) return result;
    (void)xSemaphoreTake(s_owner, portMAX_DELAY);
    uint8_t keys[64] = {0}, fingerprint[32] = {0};
    if (airplay_rtsp_pairing_derive_data_stream_keys(pairing, seed, seed_len,
            keys, keys + 32) != AIRPLAY_PAIR_VERIFY_OK ||
        mbedtls_sha256(keys, sizeof(keys), fingerprint, 0)) {
        result = ESP_ERR_INVALID_STATE; goto keys_done;
    }
    lock();
    bool busy = s_stream != NULL;
    bool same = active(s_stream) &&
        !memcmp(s_stream->key_fingerprint, fingerprint, sizeof(fingerprint));
    if (same) *out_port = s_stream->port;
    unlock();
    if (busy) { result = same ? ESP_OK : ESP_ERR_INVALID_STATE; goto keys_done; }
    if (s_used_key_count == KEY_EPOCHS || s_generation == UINT32_MAX) {
        result = ESP_ERR_INVALID_STATE; goto keys_done;
    }
    for (size_t i = 0; i < s_used_key_count; ++i)
        if (!memcmp(fingerprint, s_used_keys[i], sizeof(fingerprint))) {
            result = ESP_ERR_INVALID_STATE; goto keys_done;
        }
    stream_t *s = calloc(1, sizeof(*s));
    if (!s) { result = ESP_ERR_NO_MEM; goto keys_done; }
    s->listener = s->client = -1;
    s->on_exit = on_exit; s->context = context;
    memcpy(s->key_fingerprint, fingerprint, sizeof(fingerprint));
    s->network_generation = net_port_network_generation();
    s->rx = iap2_buffer_alloc(FIFO_BYTES); s->tx = iap2_buffer_alloc(FIFO_BYTES);
    s->io = iap2_buffer_alloc(IO_BYTES); s->tx_work = iap2_buffer_alloc(TX_BYTES);
    s->stopped = xSemaphoreCreateBinary();
    if (!s->rx || !s->tx || !s->io || !s->tx_work || !s->stopped ||
        airplay_iap2_codec_create(keys, keys + 32, receive_iap, send_record, s, &s->codec)) {
        result = ESP_ERR_NO_MEM; release(s); goto keys_done;
    }
    struct sockaddr_storage address; socklen_t address_len = sizeof(address);
    if (!net_port_local_address_native(&address, &address_len, AF_UNSPEC, 0)) {
        result = ESP_ERR_INVALID_STATE; release(s); goto keys_done;
    }
    int fd = socket(address.ss_family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) { result = ESP_FAIL; release(s); goto keys_done; }
    s->listener = fd;
    int one = 1;
    int flags = fcntl(fd, F_GETFL, 0);
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        bind(fd, (struct sockaddr *)&address, address_len) || listen(fd, 1) ||
        getsockname(fd, (struct sockaddr *)&address, &address_len)) {
        result = ESP_FAIL; close_fd(&s->listener); release(s); goto keys_done;
    }
    s->port = net_port_address_valid(&address, address_len)
        ? net_port_address_port(&address) : 0;
    if (!s->port || s->network_generation != net_port_network_generation()) {
        result = ESP_ERR_INVALID_STATE; close_fd(&s->listener); release(s); goto keys_done;
    }
    lock();
    ++s_generation;
    s->generation = s_generation; s_stream = s;
    /* Worker must not run before task handle publication, so keep gate locked. */
    BaseType_t created = xTaskCreateWithCaps(worker, "airplay_iap2", TASK_STACK_BYTES,
        s, 5, &s->task, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (created != pdPASS) s_stream = NULL;
    unlock();
    if (created != pdPASS) {
        result = ESP_ERR_NO_MEM; close_fd(&s->listener); release(s); goto keys_done;
    }
    memcpy(s_used_keys[s_used_key_count++], fingerprint, sizeof(fingerprint));
    *out_port = s->port;
    ESP_LOGI(TAG, "type130_listener=ready family=%d port=%u generation=%lu",
             address.ss_family, s->port, (unsigned long)s->generation);
    result = ESP_OK;
keys_done:
    mbedtls_platform_zeroize(keys, sizeof(keys));
    mbedtls_platform_zeroize(fingerprint, sizeof(fingerprint));
    xSemaphoreGive(s_owner); return result;
}
void airplay_iap2_stream_stop(void) {
    if (!s_gate) return;
    lock(); stream_t *s = s_stream;
    bool self = s && s->task == xTaskGetCurrentTaskHandle();
    if (self) { s->stop = true; shutdown_fd(s->listener); shutdown_fd(s->client); }
    unlock(); if (self) return;
    (void)xSemaphoreTake(s_owner, portMAX_DELAY);
    lock(); s = s_stream;
    if (s) { s->stop = true; shutdown_fd(s->listener); shutdown_fd(s->client); }
    unlock();
    if (s) {
        (void)xSemaphoreTake(s->stopped, portMAX_DELAY);
        while (eTaskGetState(s->task) != eSuspended) vTaskDelay(1);
        vTaskDeleteWithCaps(s->task);
        lock(); s_stream = NULL; unlock();
        release(s);
    }
    xSemaphoreGive(s_owner);
}
uint32_t airplay_iap2_stream_generation(void) {
    if (!s_gate) return 0;
    lock(); uint32_t g = s_stream ? s_stream->generation : s_generation; unlock(); return g;
}
bool airplay_iap2_stream_alive(uint32_t generation) {
    if (!s_gate || !generation) return false;
    lock(); bool yes = active(s_stream) && s_stream->generation == generation; unlock(); return yes;
}
bool airplay_iap2_stream_connected(uint32_t generation) {
    if (!s_gate || !generation) return false;
    lock(); bool yes = active(s_stream) && s_stream->generation == generation && s_stream->connected;
    unlock(); return yes;
}
static TickType_t ticks_for(uint32_t ms) {
    TickType_t ticks = pdMS_TO_TICKS(ms); return ms && !ticks ? 1 : ticks;
}
int airplay_iap2_stream_read(uint32_t generation, uint8_t *p, size_t capacity, uint32_t ms) {
    if (!s_gate || !p || !capacity || !generation) return -1;
    TickType_t start = xTaskGetTickCount(), timeout = ticks_for(ms);
    for (;;) {
        lock(); stream_t *s = s_stream;
        if (!active(s) || s->generation != generation) { unlock(); return -1; }
        size_t n = s->rx_size; if (n > capacity) n = capacity; if (n > INT_MAX) n = INT_MAX;
        if (n) ring_take(s->rx, &s->rx_head, &s->rx_size, p, n);
        unlock(); if (n) return (int)n;
        if (xTaskGetTickCount() - start >= timeout) return 0;
        vTaskDelay(1);
    }
}
bool airplay_iap2_stream_write(uint32_t generation, const uint8_t *p, size_t n, uint32_t ms) {
    if (!s_gate || (!p && n) || n > AIRPLAY_IAP2_WRITE_MAX_BYTES || !generation) return false;
    TickType_t start = xTaskGetTickCount(), timeout = ticks_for(ms);
    for (;;) {
        lock(); stream_t *s = s_stream;
        if (!active(s) || s->generation != generation) { unlock(); return false; }
        bool fits = n <= FIFO_BYTES - s->tx_size;
        if (fits && n) { ring_put(s->tx, s->tx_head, s->tx_size, p, n); s->tx_size += n; }
        unlock(); if (fits) return true;
        if (xTaskGetTickCount() - start >= timeout) return false;
        vTaskDelay(1);
    }
}
uint16_t airplay_iap2_stream_get_port(void) {
    if (!s_gate) return 0;
    lock(); uint16_t p = active(s_stream) ? s_stream->port : 0; unlock(); return p;
}
