#pragma once

#include "const.hpp"
#include "http.hpp"
#include "thread_pool.hpp"
#include "types.hpp"
#include <string_view>
#include <type_traits>
#include <unordered_map>

namespace nomos
{
using namespace nomos::types;

class App
{
public:
  App(void) noexcept = default;
  ~App(void) = default;

  void listen(port_t port, NomosListenCallback callback = (NomosListenCallback) nullptr);
  void listen_https(port_t port, std::string_view cert_file, std::string_view key_file,
                    NomosListenCallback callback = (NomosListenCallback) nullptr);

  void use(NomosMiddleware middleware);
  // Path-scoped middleware: runs only when req.path starts with prefix (express-style).
  void use(std::string_view prefix, NomosMiddleware middleware);

  // Fallback handler for paths with no static route (used by the visual
  // flow builder). Set once before listen(); read-only afterwards.
  void setFallback(NomosRouteHandler handler);

  // Route registration accepts both express-style (req, res, next) and
  // simple (req, res) handlers. Simple handlers auto-continue to the next
  // handler registered on the same route.
  template <typename F>
  void get(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_GET, path, wrap_handler(std::forward<F>(handler)));
  }

  template <typename F>
  void post(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_POST, path, wrap_handler(std::forward<F>(handler)));
  }

  template <typename F>
  void put(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_PUT, path, wrap_handler(std::forward<F>(handler)));
  }

  template <typename F>
  void patch(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_PATCH, path, wrap_handler(std::forward<F>(handler)));
  }

  // `delete` is a keyword, so express' app.delete is `del` here.
  template <typename F>
  void del(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_DELETE, path, wrap_handler(std::forward<F>(handler)));
  }

  template <typename F>
  void options(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_OPTIONS, path, wrap_handler(std::forward<F>(handler)));
  }

  template <typename F>
  void head(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_HEAD, path, wrap_handler(std::forward<F>(handler)));
  }

  template <typename F>
  void all(std::string_view path, F &&handler)
  {
    add_route(consts::HTTP_METHOD_ALL, path, wrap_handler(std::forward<F>(handler)));
  }

private:
  using METHOD = std::string;
  using PATH = std::string;

  struct MiddlewareEntry
  {
    std::string prefix; // empty = global
    NomosMiddleware fn;
  };

  std::vector<MiddlewareEntry> m_middleware;
  std::unordered_map<METHOD, std::unordered_map<PATH, std::vector<NomosRouteHandler>>> m_routes;
  NomosRouteHandler m_fallback; // optional dynamic-flow fallback, set before listen()
  internal::ThreadPool m_thread_pool{consts::MAX_THREADS};

  void add_route(std::string_view method, std::string_view path, NomosRouteHandler handler);
  void execute_all_middleware(http::Request &req, http::Response &res);
  void listen_impl(port_t port, std::string_view cert_file, std::string_view key_file, bool use_tls,
                   NomosListenCallback callback);

  // Matches "/users/:id" against "/users/42", filling out_params with {id: 42}.
  // Returns false when the pattern does not match (segment count or literal mismatch).
  static bool match_route(std::string_view pattern, std::string_view path,
                          std::unordered_map<std::string, std::string> &out_params) noexcept;

  template <typename F>
  static NomosRouteHandler wrap_handler(F &&handler) noexcept
  {
    using Decayed = std::decay_t<F>;
    if constexpr (std::is_invocable_v<Decayed, const http::Request &, http::Response &, NomosNextFunction>)
    {
      return NomosRouteHandler(std::forward<F>(handler));
    }
    else
    {
      // Simple (req, res) handler: run it, then auto-continue the chain so
      // registering several handlers on one route keeps the old behaviour.
      Decayed fn = std::forward<F>(handler);
      return [fn = std::move(fn)](const http::Request &req, http::Response &res, NomosNextFunction next)
      {
        fn(req, res);
        if (next)
          next();
      };
    }
  }
};
}; // namespace nomos
