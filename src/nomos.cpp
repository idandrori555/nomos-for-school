#include "nomos.hpp"
#include "socket.hpp"
#include "types.hpp"
#include <iostream>

namespace nomos
{
void App::listen(port_t port, NomosListenCallback callback)
{
  listen_impl(port, "", "", false, std::move(callback));
}

void App::listen_https(port_t port, std::string_view cert_file, std::string_view key_file, NomosListenCallback callback)
{
  listen_impl(port, cert_file, key_file, true, std::move(callback));
}

void App::listen_impl(port_t port, std::string_view cert_file, std::string_view key_file, bool use_tls,
                      NomosListenCallback callback)
{
  internal::SocketEngine engine;

  if (use_tls)
  {
    auto tls_result = engine.init_tls(cert_file, key_file);
    if (!tls_result.has_value())
    {
#ifdef NOMOS_ENABLE_TLS
      std::cerr << "Nomos TLS error: failed to load certificate/key ('" << cert_file << "', '" << key_file << "')"
                << std::endl;
#else
      std::cerr << "Nomos TLS error: built without OpenSSL support (configure with -DNOMOS_ENABLE_TLS=ON)"
                << std::endl;
#endif
      return;
    }
  }

  auto listen_result = engine.listen(port);
  if (!listen_result.has_value())
  {
    std::string_view reason = "unknown error";
    switch (listen_result.error())
    {
    case internal::SocketError::CreateFailed:
      reason = "failed to create socket";
      break;
    case internal::SocketError::BindFailed:
      reason = "failed to bind port (already in use?)";
      break;
    case internal::SocketError::ListenFailed:
      reason = "failed to listen on socket";
      break;
    case internal::SocketError::TlsInitFailed:
      reason = "TLS initialization failed";
      break;
    }
    std::cerr << "Nomos listen error on port " << port << ": " << reason << std::endl;
    return;
  }

  if (callback)
    callback(port);

  void *ssl_ctx = engine.ssl_ctx;

  // Runs a route's handler chain; each handler must call next() to continue.
  // (Simple 2-arg handlers are wrapped to auto-call next, see wrap_handler.)
  auto run_chain = [](const http::Request &req, http::Response &res, const std::vector<NomosRouteHandler> &handlers)
  {
    if (handlers.empty())
      return;

    auto dispatch = [&](auto &self, size_t idx) -> void
    {
      if (idx >= handlers.size())
        return;
      NomosNextFunction next = [&self, idx]()
      {
        self(self, idx + 1);
      };
      handlers[idx](req, res, next);
    };
    dispatch(dispatch, 0);
  };

  // Finds handlers for method+path, supporting ":param" segments.
  // On match, fills req.params. Exact matches win over param matches.
  auto find_handlers = [this](std::string_view method, http::Request &req) -> const std::vector<NomosRouteHandler> *
  {
    auto method_it = m_routes.find(std::string(method));
    if (method_it == m_routes.end())
      return nullptr;

    // 1. Exact match first (cheapest and most common).
    if (auto path_it = method_it->second.find(req.path); path_it != method_it->second.end())
    {
      req.params.clear();
      return &path_it->second;
    }

    // 2. Parameterized patterns ("/users/:id").
    for (auto &entry : method_it->second)
    {
      std::unordered_map<std::string, std::string> params;
      if (match_route(entry.first, req.path, params))
      {
        req.params = std::move(params);
        return &entry.second;
      }
    }
    return nullptr;
  };

  while (true)
  {
    socket_t client_fd = engine.accept_connection();
    if (client_fd == consts::INVALID_SOCKET)
      continue;

    m_thread_pool.enqueue([this, client_fd, ssl_ctx, use_tls, run_chain, find_handlers]()
                          {
                            void *ssl = nullptr;
                            if (use_tls)
                            {
                              ssl = internal::SocketEngine::accept_tls(ssl_ctx, client_fd);
                              if (ssl == nullptr)
                              {
                                internal::SocketEngine::close_connection(client_fd);
                                return;
                              }
                            }

                            std::string raw_request = internal::SocketEngine::read_request(client_fd, ssl);
                            http::Response res{client_fd, ssl};

                            auto req = http::HttpParser::parse(raw_request);
                            if (!req.has_value())
                            {
                              res.status(consts::HTTP_STATUS_BAD_REQUEST).send("Bad Request!");
                              internal::SocketEngine::close_connection(client_fd, ssl);
                              return;
                            }

                            execute_all_middleware(*req, res);

                            // If middleware already sent a response (e.g. auth rejection), skip routing.
                            if (res.is_sent())
                            {
                              internal::SocketEngine::close_connection(client_fd, ssl);
                              return;
                            }

                            bool route_found = false;

                            // Try matching the specific HTTP method first
                            if (auto handlers = find_handlers(req->method, *req); handlers != nullptr)
                            {
                              run_chain(*req, res, *handlers);
                              route_found = true;
                            }

                            // Fall back to universal "ALL" routes if no specific method matched
                            if (!route_found)
                            {
                              if (auto handlers = find_handlers(std::string(consts::HTTP_METHOD_ALL), *req);
                                  handlers != nullptr)
                              {
                                run_chain(*req, res, *handlers);
                                route_found = true;
                              }
                            }

                            // Send 404 if no path profiles matched
                            if (!route_found)
                            {
                              if (m_fallback)
                              {
                                std::vector<NomosRouteHandler> fb{m_fallback};
                                run_chain(*req, res, fb);
                              }
                              else
                                res.status(consts::HTTP_STATUS_NOT_FOUND).send("Not Found!");
                            }

                            internal::SocketEngine::close_connection(client_fd, ssl);
                          });
  }
}

void App::add_route(std::string_view method, std::string_view path, NomosRouteHandler handler)
{
  m_routes[std::string(method)][std::string(path)].push_back(std::move(handler));
}

void App::setFallback(NomosRouteHandler handler)
{
  m_fallback = std::move(handler);
}

// Matches "/users/:id" against "/users/42" and stores captured params in `out_params`.
bool App::match_route(std::string_view pattern, std::string_view path,
                      std::unordered_map<std::string, std::string> &out_params) noexcept
{
  out_params.clear();

  // Fast path: no ":param" segments means exact equality is enough.
  if (pattern.find(':') == std::string_view::npos)
    return pattern == path;

  auto next_segment = [](std::string_view s, size_t pos) -> std::pair<std::string_view, size_t>
  {
    if (pos >= s.size() || s[pos] != '/')
      return {{}, std::string_view::npos};

    size_t end = s.find('/', pos + 1);
    std::string_view seg = (end == std::string_view::npos) ? s.substr(pos + 1) : s.substr(pos + 1, end - (pos + 1));
    return {seg, end};
  };

  size_t pattern_pos = 0;
  size_t path_pos = 0;

  while (true)
  {
    bool pattern_done = (pattern_pos >= pattern.size());
    bool path_done = (path_pos >= path.size());

    if (pattern_done && path_done)
      return true;
    if (pattern_done != path_done)
      return false;

    auto [pattern_seg, pattern_next] = next_segment(pattern, pattern_pos);
    auto [path_seg, path_next] = next_segment(path, path_pos);

    if (pattern_seg.data() == nullptr || path_seg.data() == nullptr)
      return false;

    if (!pattern_seg.empty() && pattern_seg.front() == ':')
    {
      // ":name" matches any single non-empty segment (URL-decoded here since parse() only decodes query params).
      if (path_seg.empty() || pattern_seg.size() < 2)
        return false;

      out_params.emplace(std::string(pattern_seg.substr(1)), http::HttpParser::url_decode(path_seg));
    }
    else if (pattern_seg != path_seg)
    {
      return false;
    }

    if (pattern_next == std::string_view::npos && path_next == std::string_view::npos)
      return true;
    if ((pattern_next == std::string_view::npos) != (path_next == std::string_view::npos))
      return false;

    pattern_pos = pattern_next;
    path_pos = path_next;
  }
}

// Runs global and matching prefix-scoped middleware in registration order.
void App::execute_all_middleware(http::Request &req, http::Response &res)
{
  if (m_middleware.empty())
    return;

  auto dispatch = [&](auto &self, size_t idx) -> void
  {
    // Skip path-scoped middleware whose prefix doesn't match.
    while (idx < m_middleware.size() && !m_middleware[idx].prefix.empty() &&
           req.path.compare(0, m_middleware[idx].prefix.size(), m_middleware[idx].prefix) != 0)
      ++idx;

    if (idx >= m_middleware.size())
      return;

    auto &entry = m_middleware[idx];
    NomosNextFunction next = [idx, &self]()
    {
      self(self, idx + 1);
    };

    entry.fn(req, res, next);
  };

  dispatch(dispatch, 0);
}

void App::use(NomosMiddleware handler)
{
  m_middleware.push_back(MiddlewareEntry{"", std::move(handler)});
}

void App::use(std::string_view prefix, NomosMiddleware handler)
{
  m_middleware.push_back(MiddlewareEntry{std::string(prefix), std::move(handler)});
}

}; // namespace nomos
