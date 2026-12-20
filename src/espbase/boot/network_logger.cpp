#include "espbase/boot/network_logger.hpp"

#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iterator>
#include <utility>

#include "espbase/circular_history_buffer.hpp"
#include "espbase/esp_timer.hpp"
#include "espbase/heap_buffer.hpp"

extern const uint8_t spa_html_gz_start[] asm("_binary_network_logger_html_gz_start");
extern const uint8_t spa_html_gz_end[] asm("_binary_network_logger_html_gz_end");

namespace {

constexpr const char* TAG = "NetworkLogger";

constexpr size_t kMaxClients = 4;
constexpr uint32_t kPollMs = 100;
constexpr int64_t kHeartbeatUs = 2'000'000;
// Roughly one lwIP TCP send buffer per viewer per pass, so sends rarely block and other
// requests on the (single) httpd task stay responsive. Larger backlogs (e.g. the initial
// history dump) are drained over several immediately re-queued passes.
constexpr size_t kChunkBytes = 1024;
constexpr size_t kBytesPerPass = 6 * 1024;
// Per-socket send timeout for log viewers (httpd's default is 5 s). A stalled viewer is
// dropped rather than blocking the whole server.
constexpr suseconds_t kSendTimeoutUs = 500'000;

struct LogClient {
  httpd_req_t* req = nullptr;
  uint64_t cursor = 0;
  int64_t last_send_us = 0;
};

vprintf_like_t original_vprintf_ = nullptr;
constinit CircularHistoryBuffer buffer_;

// Threading: the log hook only touches buffer_ (spinlock-protected). Everything else runs on
// the httpd task, except queue_pump(), which also runs on the esp_timer task and only touches
// server_ (written once, before any handler or timer can run) and pump_queued_.
httpd_handle_t server_ = nullptr;
constinit EspTimer pump_timer_;
std::atomic_flag pump_queued_;
LogClient clients_[kMaxClients];
size_t client_count_ = 0;
constinit HeapBuffer<char> chunk_;  // httpd task only; allocated while at least one viewer is open.

void pump(void* /*arg*/);

// Called from the esp_timer task (periodic tick) and the httpd task. Never from the log hook:
// httpd_queue_work() is an lwIP sendto(), which would deadlock if the logging task were the
// tcpip thread.
void queue_pump() {
  if (pump_queued_.test_and_set(std::memory_order_acq_rel)) return;
  if (httpd_queue_work(server_, &pump, nullptr) != ESP_OK) {
    pump_queued_.clear(std::memory_order_release);  // The next tick retries.
  }
}

// Sends one chunk, or drops the client on failure (a partially written chunk corrupts the
// chunked stream, so there is no recovering). Returns whether the client is still connected.
bool send(LogClient& client, const char* data, size_t len) {
  if (httpd_resp_send_chunk(client.req, data, len) == ESP_OK) {
    client.last_send_us = esp_timer_get_time();
    return true;
  }
  httpd_req_async_handler_complete(std::exchange(client.req, nullptr));
  if (--client_count_ == 0) {
    pump_timer_.stop();
    chunk_.reset();
  }
  return false;
}

void pump(void* /*arg*/) {
  // Clear first, so a tick that lands while this pass runs queues another one.
  pump_queued_.clear(std::memory_order_release);

  const int64_t now = esp_timer_get_time();
  bool more = false;
  for (auto& client : clients_) {
    if (!client.req) continue;

    size_t sent = 0;
    while (sent < kBytesPerPass) {
      size_t n = buffer_.read_next(client.cursor, chunk_.data(), chunk_.size());
      if (n == 0 || !send(client, chunk_.data(), n)) break;
      sent += n;
    }
    if (!client.req) continue;

    if (sent >= kBytesPerPass) {
      more = true;
    } else if (sent == 0 && now - client.last_send_us >= kHeartbeatUs) {
      // Async sockets are excluded from httpd's select(), so a send is the only way to notice
      // a disconnected viewer. Also keeps proxies/routers from idling the connection out.
      send(client, "\n", 1);
    }
  }
  if (more) queue_pump();
}

int log_hook(const char* fmt, va_list args) {
  char buf[256];
  va_list copy;
  va_copy(copy, args);
  int len = vsnprintf(buf, sizeof(buf), fmt, copy);
  va_end(copy);

  if (len > 0) {
    size_t n = static_cast<size_t>(len);
    if (n >= sizeof(buf)) {
      n = sizeof(buf) - 1;
      buf[n - 1] = '\n';  // Keep line framing for the viewer when truncating.
    }
    buffer_.write(buf, n);
  }
  return original_vprintf_(fmt, args);  // Still output to USB/UART.
}

esp_err_t stream_log_handler(httpd_req_t* req) {
  auto* slot = std::ranges::find_if(clients_, [](const LogClient& c) { return !c.req; });
  if (slot == std::end(clients_)) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "Too many concurrent log viewers");
  }

  if (!chunk_ &&
      !chunk_.allocate(kChunkBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT)) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "Out of memory for log viewer");
  }

  httpd_req_t* async_req = nullptr;
  if (httpd_req_async_handler_begin(req, &async_req) != ESP_OK) {
    if (client_count_ == 0) chunk_.reset();
    return ESP_FAIL;
  }

  timeval tv{.tv_sec = 0, .tv_usec = kSendTimeoutUs};
  setsockopt(httpd_req_to_sockfd(async_req), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  httpd_resp_set_type(async_req, "text/plain");
  httpd_resp_set_hdr(async_req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(async_req, "X-Accel-Buffering", "no");

  *slot = {.req = async_req};
  ++client_count_;
  // Flush response headers immediately so fetch('/stream') resolves even if the log is quiet.
  if (!send(*slot, "\n", 1)) return ESP_OK;

  if (client_count_ == 1) pump_timer_.start_periodic(kPollMs);
  queue_pump();
  return ESP_OK;
}

esp_err_t index_handler(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");

  size_t len = spa_html_gz_end - spa_html_gz_start;
  return httpd_resp_send(req, reinterpret_cast<const char*>(spa_html_gz_start), len);
}

}  // namespace

void initialize_network_logger(size_t size_bytes, bool use_psram) {
  if (!buffer_.init(size_bytes, use_psram ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL)) {
    ESP_LOGE(TAG, "Failed to allocate circular buffer for network logger");
    return;
  }
  original_vprintf_ = esp_log_set_vprintf(log_hook);
}

EspResult<httpd_handle_t> install_network_logger_routes(httpd_handle_t server) {
  if (server_) return EspError(ESP_ERR_INVALID_STATE).log(TAG, "Routes already installed");

  const bool owns_server = !server;
  if (owns_server) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    // Client sessions (httpd uses 3 more sockets internally, on top of this): up to
    // kMaxClients log viewers + the dashboard SSE stream + a couple of REST/page requests.
    config.max_open_sockets = 7;
    // Automatically kill old dead connections if a new client tries to connect. Async
    // sessions (log viewers) are never LRU-purged.
    config.lru_purge_enable = true;

    if (EspError err = httpd_start(&server, &config)) {
      return err.log(TAG, "Failed to start HTTP server");
    }
    ESP_LOGI(TAG, "HTTP server started on port %d", config.server_port);
  }

  // Publish before registering handlers: they (and the timer they start) read server_. A handler
  // only runs after a connection arrives via lwIP queues/semaphores, which orders this write first.
  server_ = server;
  auto fail = [&](EspError err, const char* what) -> EspResult<httpd_handle_t> {
    server_ = nullptr;
    if (owns_server) httpd_stop(server);
    return err.log(TAG, what);
  };

  if (EspError err = pump_timer_.create<&queue_pump>("netlog")) {
    return fail(err, "Failed to create pump timer");
  }

  httpd_uri_t index_uri{};
  index_uri.uri = "/logs/";
  index_uri.method = HTTP_GET;
  index_uri.handler = index_handler;
  if (EspError err = httpd_register_uri_handler(server, &index_uri)) {
    return fail(err, "Failed to register index handler");
  }

  httpd_uri_t stream_uri{};
  stream_uri.uri = "/stream";
  stream_uri.method = HTTP_GET;
  stream_uri.handler = stream_log_handler;
  if (EspError err = httpd_register_uri_handler(server, &stream_uri)) {
    httpd_unregister_uri_handler(server, index_uri.uri, index_uri.method);
    return fail(err, "Failed to register stream handler");
  }
  return server;
}
