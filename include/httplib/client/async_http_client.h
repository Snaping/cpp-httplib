#ifndef CPPHTTPLIB_CLIENT_ASYNC_HTTP_CLIENT_H
#define CPPHTTPLIB_CLIENT_ASYNC_HTTP_CLIENT_H

// Asynchronous HTTP client layered over the synchronous httplib::Client and the
// existing httplib::ThreadPool. Zero new dependencies (std <future> only).
//
// OPT-IN, HEADER-ONLY add-on. It is intentionally NOT part of the auto-generated
// umbrella "httplib.h" (scripts/carve.py regenerates that from the canonical
// single header), so it is never clobbered by a carve run and needs no build
// wiring. Because every method is inline and it pulls in "httplib.h", it works
// for both consumers: a modular/compiled build ("httplib.h" -> include/httplib.h
// umbrella, ThreadPool/Client resolved from libcpp-httplib) and a single-header
// build ("httplib.h" -> dist/httplib.h, everything inline). Just:
//   #include "httplib/client/async_http_client.h"
//
// CONCURRENCY MODEL
//   A httplib::Client owns a single connection, so one Client cannot be shared
//   safely across worker threads. AsyncHttpClient therefore constructs a fresh
//   Client *per request* (from a stored builder + an optional setup callback)
//   and runs it on the pool. This gives real parallelism at the cost of
//   cross-request connection (keep-alive) reuse. Each request still returns the
//   ordinary httplib::Result, unchanged.
//
//   Cancellation is cooperative only: configure per-request timeouts via
//   set_client_setup(...). Outstanding futures should be waited on before
//   shutdown(); the destructor calls shutdown(), which joins worker threads.

#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include "httplib.h"

namespace httplib {

class AsyncHttpClient {
public:
  using Task = std::function<Result(Client &)>;
  using Callback = std::function<void(Result)>;
  using ClientFactory = std::function<std::unique_ptr<Client>()>;
  using ClientSetup = std::function<void(Client &)>;

  // thread_count == 0 selects a sensible default based on the hardware.
  explicit AsyncHttpClient(const std::string &scheme_host_port,
                           size_t thread_count = 0)
      : build_([scheme_host_port]() {
          return std::unique_ptr<Client>(new Client(scheme_host_port));
        }),
        pool_(new ThreadPool(resolve_thread_count_(thread_count))) {}

  AsyncHttpClient(const std::string &host, int port, size_t thread_count = 0)
      : build_([host, port]() {
          return std::unique_ptr<Client>(new Client(host, port));
        }),
        pool_(new ThreadPool(resolve_thread_count_(thread_count))) {}

  // Full control over per-request Client construction. The setup callback is
  // NOT applied in this mode (the factory is expected to fully configure it).
  explicit AsyncHttpClient(ClientFactory factory, size_t thread_count = 0)
      : build_(std::move(factory)), user_factory_(true),
        pool_(new ThreadPool(resolve_thread_count_(thread_count))) {}

  AsyncHttpClient(const AsyncHttpClient &) = delete;
  AsyncHttpClient &operator=(const AsyncHttpClient &) = delete;
  AsyncHttpClient(AsyncHttpClient &&) = default;
  AsyncHttpClient &operator=(AsyncHttpClient &&) = default;

  ~AsyncHttpClient() {
    if (pool_) { pool_->shutdown(); }
  }

  // Applied to every per-request Client built by the convenience constructors
  // (ignored when an explicit ClientFactory was supplied).
  void set_client_setup(ClientSetup setup) { setup_ = std::move(setup); }

  // --- Generic core --------------------------------------------------------
  // Run task(client) on the pool. If the pool is shut down or saturated, the
  // task runs synchronously on the calling thread so the result still resolves.
  std::future<Result> submit(Task task) {
    AsyncHttpClient *self = this;
    auto pt = std::make_shared<std::packaged_task<Result()>>(
        [self, task]() {
          std::unique_ptr<Client> cli = self->make_client_();
          return task(*cli);
        });
    std::future<Result> fut = pt->get_future();
    std::function<void()> job = [pt]() { (*pt)(); };
    if (!pool_->enqueue(job)) { job(); }
    return fut;
  }

  void submit(Task task, Callback cb) {
    AsyncHttpClient *self = this;
    std::function<void()> job = [self, task, cb]() {
      std::unique_ptr<Client> cli = self->make_client_();
      Result res = task(*cli);
      if (cb) { cb(std::move(res)); }
    };
    if (!pool_->enqueue(job)) { job(); }
  }

  // Stop accepting work and join workers. Idempotent; also called by the dtor.
  void shutdown() {
    if (pool_) { pool_->shutdown(); }
  }

  // --- Convenience verbs: future form -------------------------------------
  // The long tail of Client overloads is reachable via submit(), e.g.
  //   submit([=](Client &c){ return c.Post(path, items); });
  std::future<Result> Get_async(const std::string &path) {
    return submit([path](Client &c) { return c.Get(path); });
  }
  std::future<Result> Get_async(const std::string &path,
                                const Headers &headers) {
    return submit([path, headers](Client &c) { return c.Get(path, headers); });
  }
  std::future<Result> Head_async(const std::string &path) {
    return submit([path](Client &c) { return c.Head(path); });
  }
  std::future<Result> Post_async(const std::string &path,
                                 const std::string &body,
                                 const std::string &content_type) {
    return submit([path, body, content_type](Client &c) {
      return c.Post(path, body, content_type);
    });
  }
  std::future<Result> Post_async(const std::string &path, const Params &params) {
    return submit([path, params](Client &c) { return c.Post(path, params); });
  }
  std::future<Result> Put_async(const std::string &path,
                                const std::string &body,
                                const std::string &content_type) {
    return submit([path, body, content_type](Client &c) {
      return c.Put(path, body, content_type);
    });
  }
  std::future<Result> Patch_async(const std::string &path,
                                  const std::string &body,
                                  const std::string &content_type) {
    return submit([path, body, content_type](Client &c) {
      return c.Patch(path, body, content_type);
    });
  }
  std::future<Result> Delete_async(const std::string &path) {
    return submit([path](Client &c) { return c.Delete(path); });
  }
  std::future<Result> Options_async(const std::string &path) {
    return submit([path](Client &c) { return c.Options(path); });
  }

  // --- Convenience verbs: callback form -----------------------------------
  void Get(const std::string &path, Callback cb) {
    submit([path](Client &c) { return c.Get(path); }, std::move(cb));
  }
  void Get(const std::string &path, const Headers &headers, Callback cb) {
    submit([path, headers](Client &c) { return c.Get(path, headers); },
           std::move(cb));
  }
  void Head(const std::string &path, Callback cb) {
    submit([path](Client &c) { return c.Head(path); }, std::move(cb));
  }
  void Post(const std::string &path, const std::string &body,
            const std::string &content_type, Callback cb) {
    submit([path, body, content_type](
               Client &c) { return c.Post(path, body, content_type); },
           std::move(cb));
  }
  void Post(const std::string &path, const Params &params, Callback cb) {
    submit([path, params](Client &c) { return c.Post(path, params); },
           std::move(cb));
  }
  void Put(const std::string &path, const std::string &body,
           const std::string &content_type, Callback cb) {
    submit([path, body, content_type](
               Client &c) { return c.Put(path, body, content_type); },
           std::move(cb));
  }
  void Patch(const std::string &path, const std::string &body,
             const std::string &content_type, Callback cb) {
    submit([path, body, content_type](
               Client &c) { return c.Patch(path, body, content_type); },
           std::move(cb));
  }
  void Delete(const std::string &path, Callback cb) {
    submit([path](Client &c) { return c.Delete(path); }, std::move(cb));
  }
  void Options(const std::string &path, Callback cb) {
    submit([path](Client &c) { return c.Options(path); }, std::move(cb));
  }

private:
  static size_t resolve_thread_count_(size_t n) {
    if (n != 0) { return n; }
    unsigned int hc = std::thread::hardware_concurrency();
    return hc != 0 ? static_cast<size_t>(hc) : static_cast<size_t>(4);
  }

  std::unique_ptr<Client> make_client_() {
    std::unique_ptr<Client> cli = build_();
    if (!user_factory_ && setup_ && cli) { setup_(*cli); }
    return cli;
  }

  std::function<std::unique_ptr<Client>()> build_;
  bool user_factory_ = false;
  ClientSetup setup_;
  std::unique_ptr<ThreadPool> pool_;
};

} // namespace httplib

#endif // CPPHTTPLIB_CLIENT_ASYNC_HTTP_CLIENT_H
