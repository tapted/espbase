#include "espbase/boot/network_logger.hpp"

#include <atomic>
#include <cstdio>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>

#include "espbase/circular_history_buffer.hpp"

extern const uint8_t spa_html_gz_start[] asm("_binary_network_logger_html_gz_start");
extern const uint8_t spa_html_gz_end[] asm("_binary_network_logger_html_gz_end");

namespace {

constexpr size_t kMaxLogClients = 4;
constexpr size_t kChunkBytes = 512;
constexpr size_t kMaxChunksPerPass = 16;  // 8 KiB per httpd work slice so other requests stay crisp
constexpr uint64_t kHeartbeatIntervalUs = 2'000'000;  // 2 seconds

struct LogClient {
  httpd_req_t* req = nullptr;
  uint64_t cursor = 0;
};

vprintf_like_t original_vprintf_ = nullptr;
constinit CircularHistoryBuffer buffer_;

// All entries in log_clients_ are accessed exclusively on the httpd task.
LogClient log_clients_[kMaxLogClients]{};
std::atomic<httpd_handle_t> log_server_{nullptr};
esp_timer_handle_t heartbeat_timer_ = nullptr;
std::atomic<int> active_client_count_{0};
std::atomic<bool> flush_queued_{false};
std::atomic<bool> heartbeat_queued_{false};

void close_log_client(LogClient& client) {
  if (!client.req) return;
  httpd_req_t* req = client.req;
  client.req = nullptr;
  client.cursor = 0;
  httpd_req_async_handler_complete(req);
  if (active_client_count_.fetch_sub(1, std::memory_order_acq_rel) == 1 && heartbeat_timer_) {
    esp_timer_stop(heartbeat_timer_);
  }
}

void flush_log_clients_work(void* /*arg*/);

void schedule_flush() {
  if (active_client_count_.load(std::memory_order_acquire) == 0) return;
  httpd_handle_t server = log_server_.load(std::memory_order_acquire);
  if (!server || xPortInIsrContext()) return;
  if (!flush_queued_.exchange(true, std::memory_order_acq_rel)) {
    if (httpd_queue_work(server, &flush_log_clients_work, nullptr) != ESP_OK) {
      flush_queued_.store(false, std::memory_order_release);
    }
  }
}

void flush_log_clients_work(void* /*arg*/) {
  flush_queued_.store(false, std::memory_order_release);

  char chunk[kChunkBytes];
  bool more_pending = false;

  for (auto& client : log_clients_) {
    if (!client.req) continue;
    for (size_t pass = 0; pass < kMaxChunksPerPass; ++pass) {
      size_t bytes = buffer_.read_next(client.cursor, chunk, sizeof(chunk));
      if (bytes == 0) break;
      if (httpd_resp_send_chunk(client.req, chunk, bytes) != ESP_OK) {
        close_log_client(client);
        break;
      }
      if (pass + 1 == kMaxChunksPerPass && bytes == sizeof(chunk)) {
        more_pending = true;
      }
    }
  }

  if (more_pending) {
    schedule_flush();
  }
}

void heartbeat_work(void* /*arg*/) {
  heartbeat_queued_.store(false, std::memory_order_release);
  for (auto& client : log_clients_) {
    if (!client.req) continue;
    if (httpd_resp_send_chunk(client.req, "\n", 1) != ESP_OK) {
      close_log_client(client);
    }
  }
}

void heartbeat_timer_cb(void* /*arg*/) {
  if (active_client_count_.load(std::memory_order_acquire) == 0) return;
  httpd_handle_t server = log_server_.load(std::memory_order_acquire);
  if (!server) return;
  if (!heartbeat_queued_.exchange(true, std::memory_order_acq_rel)) {
    if (httpd_queue_work(server, &heartbeat_work, nullptr) != ESP_OK) {
      heartbeat_queued_.store(false, std::memory_order_release);
    }
  }
}

void on_buffer_write(void* /*ctx*/) {
  schedule_flush();
}

int log_hook(const char* fmt, va_list args) {
  char buf[256];
  int len = vsnprintf(buf, sizeof(buf), fmt, args);

  if (len > 0) {
    size_t written = static_cast<size_t>(len);
    if (written >= sizeof(buf)) written = sizeof(buf) - 1;
    buffer_.write(buf, written);
  }
  return original_vprintf_(fmt, args);  // Still output to USB/UART
}

esp_err_t stream_log_handler(httpd_req_t* req) {
  LogClient* slot = nullptr;
  for (auto& client : log_clients_) {
    if (!client.req) {
      slot = &client;
      break;
    }
  }
  if (!slot) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "Too many concurrent log viewers");
  }

  httpd_req_t* async_req = nullptr;
  if (httpd_req_async_handler_begin(req, &async_req) != ESP_OK) {
    return ESP_FAIL;
  }

  httpd_resp_set_type(async_req, "text/plain");
  httpd_resp_set_hdr(async_req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(async_req, "X-Accel-Buffering", "no");

  // Flush response headers immediately so fetch('/stream') resolves even if the log buffer is empty.
  if (httpd_resp_send_chunk(async_req, "\n", 1) != ESP_OK) {
    httpd_req_async_handler_complete(async_req);
    return ESP_OK;
  }

  slot->req = async_req;
  slot->cursor = 0;

  if (active_client_count_.fetch_add(1, std::memory_order_acq_rel) == 0) {
    if (!heartbeat_timer_) {
      esp_timer_create_args_t timer_args{};
      timer_args.callback = &heartbeat_timer_cb;
      timer_args.name = "netlog_hb";
      esp_timer_create(&timer_args, &heartbeat_timer_);
    }
    if (heartbeat_timer_) {
      esp_timer_start_periodic(heartbeat_timer_, kHeartbeatIntervalUs);
    }
  }

  schedule_flush();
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
    ESP_LOGE("NetworkLogger", "Failed to allocate circular buffer for network logger");
    return;
  }
  buffer_.set_write_callback(&on_buffer_write);
  original_vprintf_ = esp_log_set_vprintf(log_hook);
}

EspResult<httpd_handle_t> install_network_logger_routes(httpd_handle_t server) {
  if (!server) {
    // No server - start one.
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    // Allow concurrent dashboard SSE + /logs/ stream + REST requests ("3 are reserved internally")
    config.max_open_sockets = 4 + 3;

    // Automatically kill old dead connections if a new client tries to connect
    config.lru_purge_enable = true;

    if (EspError err = httpd_start(&server, &config)) {
      return err.log("NetworkLogger", "Failed to start HTTP server");
    }
    ESP_LOGI("HTTP", "Server started on port %d", config.server_port);
  }

  log_server_.store(server, std::memory_order_release);

  httpd_uri_t index_uri{};
  index_uri.uri = "/logs/";
  index_uri.method = HTTP_GET;
  index_uri.handler = index_handler;
  index_uri.user_ctx = nullptr;
  if (EspError err = httpd_register_uri_handler(server, &index_uri)) {
    httpd_stop(server);
    log_server_.store(nullptr, std::memory_order_release);
    return err.log("HTTP", "Failed to register index handler");
  }

  httpd_uri_t stream_uri{};
  stream_uri.uri = "/stream";
  stream_uri.method = HTTP_GET;
  stream_uri.handler = stream_log_handler;
  stream_uri.user_ctx = nullptr;
  if (EspError err = httpd_register_uri_handler(server, &stream_uri)) {
    httpd_stop(server);
    log_server_.store(nullptr, std::memory_order_release);
    return err.log("HTTP", "Failed to register stream handler");
  }
  return server;
}
