#ifndef CPPHTTPLIB_CLIENT_ASYNC_CLIENT_H
#define CPPHTTPLIB_CLIENT_ASYNC_CLIENT_H

#include "httplib/core/config.h"

#include <atomic>
#include <condition_variable>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace httplib {

/**
 * AsyncHttpClient — asynchronous wrapper around the synchronous Client.
 *
 * Provides two usage modes:
 *   1. std::future<Result> based: call GetAsync/PostAsync/etc. and receive
 *      a std::future that resolves when the request completes.
 *   2. Callback based: pass a ResultCallback and receive the result
 *      asynchronously in a worker thread.
 *
 * The underlying Client is accessed under a mutex because it is NOT
 * thread-safe (it may share a keep-alive socket).  If you need true
 * parallelism, create multiple AsyncHttpClient instances.
 *
 * Usage:
 * @code
 *   httplib::AsyncHttpClient client("http://localhost:8080");
 *
 *   // future mode
 *   auto f = client.GetAsync("/api/data");
 *   auto result = f.get();
 *   if (result) { std::cout << result->body << "\n"; }
 *
 *   // callback mode
 *   client.GetAsync("/api/data", [](httplib::Result res) {
 *     if (res) { std::cout << res->body << "\n"; }
 *   });
 * @endcode
 */
class AsyncHttpClient {
public:
  using ResultCallback = std::function<void(Result)>;

  // ------------------------------------------------------------------
  // Constructors / Destructor
  // ------------------------------------------------------------------

  /**
   * Construct from a full URL (scheme://host:port).
   * @param scheme_host_port  e.g. "http://example.com:8080"
   * @param num_threads       worker pool size (default 4)
   */
  explicit AsyncHttpClient(const std::string &scheme_host_port,
                           size_t num_threads = 4)
      : client_(scheme_host_port) {
    init_workers(num_threads);
  }

  /**
   * Construct from host and port.
   */
  explicit AsyncHttpClient(const std::string &host, int port,
                           size_t num_threads = 4)
      : client_(host, port) {
    init_workers(num_threads);
  }

  /**
   * Take ownership of an existing Client.
   */
  explicit AsyncHttpClient(Client &&client, size_t num_threads = 4)
      : client_(std::move(client)) {
    init_workers(num_threads);
  }

  ~AsyncHttpClient() { stop(); }

  // Non-copyable
  AsyncHttpClient(const AsyncHttpClient &) = delete;
  AsyncHttpClient &operator=(const AsyncHttpClient &) = delete;

  // Movable
  AsyncHttpClient(AsyncHttpClient &&other) noexcept
      : client_(std::move(other.client_)),
        task_queue_(std::move(other.task_queue_)),
        workers_(std::move(other.workers_)),
        stopped_(other.stopped_.load()),
        pending_count_(other.pending_count_.load()) {
    other.stopped_.store(true);
  }

  // ------------------------------------------------------------------
  // Future-based async methods
  // ------------------------------------------------------------------

  // --- GET ---
  std::future<Result> GetAsync(const std::string &path) {
    return submit([path](Client &c) { return c.Get(path); });
  }

  std::future<Result> GetAsync(const std::string &path,
                               const Headers &headers) {
    return submit([path, headers](Client &c) { return c.Get(path, headers); });
  }

  std::future<Result>
  GetAsync(const std::string &path, const Params &params,
           const Headers &headers = Headers{}) {
    return submit(
        [path, params, headers](Client &c) {
          return c.Get(path, params, headers);
        });
  }

  std::future<Result>
  GetAsync(const std::string &path, const Params &params,
           const Headers &headers,
           DownloadProgress progress) {
    return submit(
        [path, params, headers, progress](Client &c) {
          return c.Get(path, params, headers, progress);
        });
  }

  std::future<Result>
  GetAsync(const std::string &path, const Headers &headers,
           ContentReceiver content_receiver,
           DownloadProgress progress = nullptr) {
    return submit(
        [path, headers, content_receiver, progress](Client &c) {
          return c.Get(path, headers, content_receiver, progress);
        });
  }

  // --- POST ---
  std::future<Result> PostAsync(const std::string &path) {
    return submit([path](Client &c) { return c.Post(path); });
  }

  std::future<Result> PostAsync(const std::string &path,
                                const std::string &body,
                                const std::string &content_type) {
    return submit([path, body, content_type](Client &c) {
      return c.Post(path, body, content_type);
    });
  }

  std::future<Result> PostAsync(const std::string &path,
                                const Headers &headers,
                                const std::string &body,
                                const std::string &content_type) {
    return submit([path, headers, body, content_type](Client &c) {
      return c.Post(path, headers, body, content_type);
    });
  }

  std::future<Result> PostAsync(const std::string &path,
                                const Params &params) {
    return submit([path, params](Client &c) { return c.Post(path, params); });
  }

  std::future<Result> PostAsync(const std::string &path,
                                const Headers &headers,
                                const Params &params) {
    return submit([path, headers, params](Client &c) {
      return c.Post(path, headers, params);
    });
  }

  std::future<Result>
  PostAsync(const std::string &path,
            const UploadFormDataItems &items,
            const std::string &boundary = std::string()) {
    return submit([path, items, boundary](Client &c) {
      return c.Post(path, items, boundary);
    });
  }

  std::future<Result>
  PostAsync(const std::string &path, const Headers &headers,
            const UploadFormDataItems &items,
            const std::string &boundary = std::string()) {
    return submit([path, headers, items, boundary](Client &c) {
      return c.Post(path, headers, items, boundary);
    });
  }

  // --- PUT ---
  std::future<Result> PutAsync(const std::string &path,
                               const std::string &body,
                               const std::string &content_type) {
    return submit([path, body, content_type](Client &c) {
      return c.Put(path, body, content_type);
    });
  }

  std::future<Result> PutAsync(const std::string &path,
                               const Headers &headers,
                               const std::string &body,
                               const std::string &content_type) {
    return submit([path, headers, body, content_type](Client &c) {
      return c.Put(path, headers, body, content_type);
    });
  }

  std::future<Result> PutAsync(const std::string &path,
                               const Params &params) {
    return submit([path, params](Client &c) { return c.Put(path, params); });
  }

  // --- PATCH ---
  std::future<Result> PatchAsync(const std::string &path,
                                 const std::string &body,
                                 const std::string &content_type) {
    return submit([path, body, content_type](Client &c) {
      return c.Patch(path, body, content_type);
    });
  }

  std::future<Result> PatchAsync(const std::string &path,
                                 const Headers &headers,
                                 const std::string &body,
                                 const std::string &content_type) {
    return submit([path, headers, body, content_type](Client &c) {
      return c.Patch(path, headers, body, content_type);
    });
  }

  // --- DELETE ---
  std::future<Result> DeleteAsync(const std::string &path) {
    return submit([path](Client &c) { return c.Delete(path); });
  }

  std::future<Result> DeleteAsync(const std::string &path,
                                  const Headers &headers) {
    return submit([path, headers](Client &c) {
      return c.Delete(path, headers);
    });
  }

  std::future<Result> DeleteAsync(const std::string &path,
                                  const std::string &body,
                                  const std::string &content_type) {
    return submit([path, body, content_type](Client &c) {
      return c.Delete(path, body, content_type);
    });
  }

  // --- OPTIONS ---
  std::future<Result> OptionsAsync(const std::string &path) {
    return submit([path](Client &c) { return c.Options(path); });
  }

  std::future<Result> OptionsAsync(const std::string &path,
                                   const Headers &headers) {
    return submit([path, headers](Client &c) {
      return c.Options(path, headers);
    });
  }

  // ------------------------------------------------------------------
  // Callback-based async methods
  // ------------------------------------------------------------------

  void GetAsync(const std::string &path, ResultCallback cb) {
    submit_with_callback([path](Client &c) { return c.Get(path); },
                         std::move(cb));
  }

  void GetAsync(const std::string &path, const Headers &headers,
                ResultCallback cb) {
    submit_with_callback(
        [path, headers](Client &c) { return c.Get(path, headers); },
        std::move(cb));
  }

  void PostAsync(const std::string &path, const std::string &body,
                 const std::string &content_type, ResultCallback cb) {
    submit_with_callback(
        [path, body, content_type](Client &c) {
          return c.Post(path, body, content_type);
        },
        std::move(cb));
  }

  void PostAsync(const std::string &path, const Params &params,
                 ResultCallback cb) {
    submit_with_callback(
        [path, params](Client &c) { return c.Post(path, params); },
        std::move(cb));
  }

  void PutAsync(const std::string &path, const std::string &body,
                const std::string &content_type, ResultCallback cb) {
    submit_with_callback(
        [path, body, content_type](Client &c) {
          return c.Put(path, body, content_type);
        },
        std::move(cb));
  }

  void PatchAsync(const std::string &path, const std::string &body,
                  const std::string &content_type, ResultCallback cb) {
    submit_with_callback(
        [path, body, content_type](Client &c) {
          return c.Patch(path, body, content_type);
        },
        std::move(cb));
  }

  void DeleteAsync(const std::string &path, ResultCallback cb) {
    submit_with_callback([path](Client &c) { return c.Delete(path); },
                         std::move(cb));
  }

  void OptionsAsync(const std::string &path, ResultCallback cb) {
    submit_with_callback([path](Client &c) { return c.Options(path); },
                         std::move(cb));
  }

  // ------------------------------------------------------------------
  // Configuration (delegates to the underlying Client)
  // ------------------------------------------------------------------

  void set_connection_timeout(time_t sec, time_t usec = 0) {
    client_.set_connection_timeout(sec, usec);
  }

  void set_read_timeout(time_t sec, time_t usec = 0) {
    client_.set_read_timeout(sec, usec);
  }

  void set_write_timeout(time_t sec, time_t usec = 0) {
    client_.set_write_timeout(sec, usec);
  }

  void set_keep_alive(bool on) { client_.set_keep_alive(on); }

  void set_follow_location(bool on) { client_.set_follow_location(on); }

  void set_default_headers(Headers headers) {
    client_.set_default_headers(std::move(headers));
  }

  void set_basic_auth(const std::string &username,
                      const std::string &password) {
    client_.set_basic_auth(username, password);
  }

  void set_bearer_token_auth(const std::string &token) {
    client_.set_bearer_token_auth(token);
  }

  void set_compress(bool on) { client_.set_compress(on); }

  void set_decompress(bool on) { client_.set_decompress(on); }

  void set_interface(const std::string &intf) {
    client_.set_interface(intf);
  }

  void set_proxy(const std::string &host, int port) {
    client_.set_proxy(host, port);
  }

  void set_proxy_basic_auth(const std::string &username,
                            const std::string &password) {
    client_.set_proxy_basic_auth(username, password);
  }

  void set_proxy_bearer_token_auth(const std::string &token) {
    client_.set_proxy_bearer_token_auth(token);
  }

  void set_logger(Logger logger) { client_.set_logger(std::move(logger)); }

  void set_address_family(int family) { client_.set_address_family(family); }

  void set_tcp_nodelay(bool on) { client_.set_tcp_nodelay(on); }

  void set_socket_options(SocketOptions socket_options) {
    client_.set_socket_options(std::move(socket_options));
  }

#ifdef CPPHTTPLIB_SSL_ENABLED
  void set_ca_cert_path(const std::string &ca_cert_file_path,
                        const std::string &ca_cert_dir_path = std::string()) {
    client_.set_ca_cert_path(ca_cert_file_path, ca_cert_dir_path);
  }

  void set_ca_cert_store(tls::ca_store_t ca_cert_store) {
    client_.set_ca_cert_store(ca_cert_store);
  }

  void enable_server_certificate_verification(bool enabled) {
    client_.enable_server_certificate_verification(enabled);
  }

  void set_server_certificate_verifier(
      std::function<bool(tls::VerifyContext &)> verifier) {
    client_.set_server_certificate_verifier(std::move(verifier));
  }
#endif

  // ------------------------------------------------------------------
  // Lifecycle
  // ------------------------------------------------------------------

  /**
   * Stop accepting new requests and wait for in-flight requests to complete.
   * After stop() returns, the AsyncHttpClient is unusable.
   */
  void stop() {
    bool expected = false;
    if (!stopped_.compare_exchange_strong(expected, true)) {
      return; // already stopped
    }

    // Signal all workers to exit
    {
      std::lock_guard<std::mutex> lock(task_queue_->mutex);
      task_queue_->shutdown = true;
    }
    task_queue_->cv.notify_all();

    // Wait for all workers to finish
    for (auto &w : workers_) {
      if (w.joinable()) { w.join(); }
    }
    workers_.clear();
  }

  /**
   * Number of requests currently pending (queued + in-flight).
   */
  size_t pending_count() const {
    return pending_count_.load(std::memory_order_relaxed);
  }

  /**
   * Access the underlying Client (NOT thread-safe; for configuration only).
   */
  Client &client() { return client_; }
  const Client &client() const { return client_; }

private:
  // ------------------------------------------------------------------
  // Internal task queue
  // ------------------------------------------------------------------
  struct TaskQueue {
    std::queue<std::function<void()>> tasks;
    std::mutex mutex;
    std::condition_variable cv;
    bool shutdown = false;
  };

  // ------------------------------------------------------------------
  // Members
  // ------------------------------------------------------------------
  Client client_;
  std::shared_ptr<TaskQueue> task_queue_;
  std::vector<std::thread> workers_;
  std::atomic<bool> stopped_{false};
  std::atomic<size_t> pending_count_{0};
  std::mutex client_mutex_; // serializes access to client_

  // ------------------------------------------------------------------
  // Worker pool
  // ------------------------------------------------------------------
  void init_workers(size_t num_threads) {
    task_queue_ = std::make_shared<TaskQueue>();
    workers_.reserve(num_threads);
    for (size_t i = 0; i < num_threads; ++i) {
      workers_.emplace_back([tq = task_queue_, this]() {
        for (;;) {
          std::function<void()> task;
          {
            std::unique_lock<std::mutex> lock(tq->mutex);
            tq->cv.wait(lock, [&] {
              return tq->shutdown || !tq->tasks.empty();
            });
            if (tq->shutdown && tq->tasks.empty()) { return; }
            task = std::move(tq->tasks.front());
            tq->tasks.pop();
          }
          task();
        }
      });
    }
  }

  // ------------------------------------------------------------------
  // Submit helpers
  // ------------------------------------------------------------------
  template <typename Func>
  std::future<Result> submit(Func &&func) {
    if (stopped_.load()) {
      std::promise<Result> p;
      p.set_value(Result(nullptr, Error::Connection));
      return p.get_future();
    }

    auto promise = std::make_shared<std::promise<Result>>();
    auto future = promise->get_future();
    pending_count_.fetch_add(1, std::memory_order_relaxed);

    {
      std::lock_guard<std::mutex> lock(task_queue_->mutex);
      task_queue_->tasks.push(
          [this, promise, f = std::forward<Func>(func)]() {
            try {
              std::lock_guard<std::mutex> client_lock(client_mutex_);
              promise->set_value(f(client_));
            } catch (...) {
              promise->set_exception(std::current_exception());
            }
            pending_count_.fetch_sub(1, std::memory_order_relaxed);
          });
    }
    task_queue_->cv.notify_one();
    return future;
  }

  template <typename Func>
  void submit_with_callback(Func &&func, ResultCallback cb) {
    if (stopped_.load()) {
      if (cb) { cb(Result(nullptr, Error::Connection)); }
      return;
    }

    pending_count_.fetch_add(1, std::memory_order_relaxed);

    {
      std::lock_guard<std::mutex> lock(task_queue_->mutex);
      task_queue_->tasks.push(
          [this, f = std::forward<Func>(func), callback = std::move(cb)]() {
            try {
              Result res(nullptr, Error::Unknown);
              {
                std::lock_guard<std::mutex> client_lock(client_mutex_);
                res = f(client_);
              }
              if (callback) { callback(std::move(res)); }
            } catch (...) {
              if (callback) {
                callback(Result(nullptr, Error::Connection));
              }
            }
            pending_count_.fetch_sub(1, std::memory_order_relaxed);
          });
    }
    task_queue_->cv.notify_one();
  }
};

} // namespace httplib

#endif // CPPHTTPLIB_CLIENT_ASYNC_CLIENT_H
