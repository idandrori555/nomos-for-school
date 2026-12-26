# Nomos

[![C++23](https://img.shields.io/badge/C%2B%2B-23-blue)](https://en.cppreference.com/w/cpp/23)
[![License: MIT](https://img.shields.io/badge/License-MIT-green)](LICENSE)
[![Linux CI](https://img.shields.io/badge/Linux%20CI-GitHub%20Actions-brightgreen)](https://github.com/idandrori555/Nomos/actions)

**Express-like simplicity. Bare-metal C++ speed.**

Nomos is an ultra-lightweight HTTP/1.1 web framework for C++23 with an included **visual Flow Builder**. It provides a clean, Express-inspired routing and middleware API backed by native C++ sockets and a `std::jthread` worker pool—plus a browser-based flow editor that lets you define and execute dynamic routes at runtime without recompiling.

No heavy frameworks. No external runtime dependencies for the core library. Just fast, straightforward C++23.

---

## Why Nomos?

### Expressive Routing
Register handlers for `GET`, `POST`, `PUT`, `PATCH`, `DELETE` (`del`), `OPTIONS`, `HEAD`, and `ALL`—with static paths or `:param` dynamic segments like `/users/:id`. Handlers accept either `(req, res)` (auto-continue) or Express-style `(req, res, next)`.

### Plug-and-Play Middleware
Chain global and prefix-scoped middleware (`app.use("/api", fn)`) in registration order.

### Static File Serving & Fluent Responses
Build responses fluently with `status()`, `header()`, `headers()`, `body()`, `json()`, `file()`, `redirect()`, and `send_status()`.

### Visual Flow Builder
Run the example server and open `/builder` to assemble HTTP endpoints visually from chainable blocks (logging, SHA-256 hashing, token auth, persistent counters, key/value storage, guards, delays, timestamps, randomness, JSON/file/redirect/echo responses) persisted to `data/flows.json`.

### Zero Core Dependencies & Cross-Platform
Pure C++23 using POSIX sockets on Linux and Winsock on Windows. Catch2 is fetched automatically via CMake only for building unit tests.

---

## The Developer Experience

```cpp
#include "nomos.hpp"
#include "http.hpp"
#include <iostream>

int main()
{
    nomos::App app;

    // Global logging middleware
    app.use([](auto &req, auto &, auto next) {
        std::cout << "[" << req.method << "] " << req.path << std::endl;
        next();
    });

    // Prefix-scoped middleware
    app.use("/api", [](auto &req, auto &, auto next) {
        std::cout << "API call with token: " << req.header_or("X-Auth-Token", "none") << std::endl;
        next();
    });

    // Simple (req, res) handler
    app.get("/", [](const auto &, nomos::http::Response &res) {
        res.status(200)
           .header("X-Framework", "Nomos")
           .body("Hello from C++23!")
           .send();
    });

    // Dynamic route parameters & query string access
    app.get("/users/:id", [](const nomos::http::Request &req, nomos::http::Response &res) {
        std::string id = req.param("id");
        std::string role = req.query_param("role", "member");
        res.json("{\"id\":\"" + id + "\",\"role\":\"" + role + "\"}").send();
    });

    // Serve static files
    app.get("/dashboard", [](const auto &, nomos::http::Response &res) {
        res.file("public/index.html").send();
    });

    // Start listening on port 1234
    app.listen(1234, [](auto port) {
        std::cout << "Nomos server online at http://localhost:" << port << std::endl;
    });

    return 0;
}
```

---

## Features

| Feature | Status |
|---------|--------|
| Routing (`GET`, `POST`, `PUT`, `PATCH`, `DELETE`/`del`, `OPTIONS`, `HEAD`, `ALL`) | ✅ |
| Route parameters (`/users/:id`) | ✅ |
| Global & prefix-scoped middleware (`app.use`) | ✅ |
| `(req, res)` and `(req, res, next)` handlers | ✅ |
| Fallback handler (`app.setFallback`) | ✅ |
| Request accessors (case-insensitive headers, query, params, cookies, URL decode) | ✅ |
| Fluent response builder (`status`, `header`, `headers`, `body`, `json`, `file`, `redirect`, `send_status`, `send`) | ✅ |
| Static file serving with MIME detection | ✅ |
| Thread pool (`std::jthread`, 10 workers in `App`) | ✅ |
| Cross-platform socket layer (Linux + Windows Winsock) | ✅ |
| Optional HTTPS / TLS via OpenSSL (`NOMOS_ENABLE_TLS`, `app.listen_https`) | ✅ |
| Visual Flow Builder (`/builder`) & runtime Flow engine (`nomos::flow`) | ✅ |
| Persistent JSON storage for flows & KV/counters (`data/flows.json`, `data/kv.json`) | ✅ |
| Linux CI pipeline (GitHub Actions) | ✅ |
| General request JSON body parsing | ❌ Not yet |
| Chunked transfer encoding & HTTP keep-alive | ❌ Not yet |
| Windows CI workflow | ❌ Not yet |

---

## Requirements

- **Compiler:** GCC 14+, Clang 18+, or MSVC 2022+ (C++23 required)
- **CMake:** 3.25+
- **Dependencies:** None at runtime for the core library. Catch2 v3.4.0 is fetched automatically for tests. Optional HTTPS/TLS support requires OpenSSL (`libssl-dev` on Debian/Ubuntu) when configuring with `-DNOMOS_ENABLE_TLS=ON`. Note that the `/builder` HTML page loads Tailwind CSS and Google Fonts from CDNs.

---

## Quickstart

### 1. Build

```bash
git clone https://github.com/idandrori555/Nomos.git
cd Nomos

# Release build (HTTP only, zero core dependencies)
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build

# Enable HTTPS / TLS support (requires OpenSSL)
cmake -B build -DCMAKE_BUILD_TYPE=Release -DNOMOS_ENABLE_TLS=ON
cmake --build build

# Debug build (for development)
cmake -B build_debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build_debug
```

### 2. Run the Example & Visual Builder

```bash
./build/nomos_example
```

To run the example server over **HTTPS**, build with `-DNOMOS_ENABLE_TLS=ON` and set both `NOMOS_TLS_CERT` and `NOMOS_TLS_KEY`:

```bash
# Generate a self-signed certificate for local testing
openssl req -x509 -newkey rsa:2048 -nodes \
  -keyout key.pem -out cert.pem -days 1 \
  -subj "/CN=localhost"

NOMOS_TLS_CERT=cert.pem NOMOS_TLS_KEY=key.pem ./build/nomos_example
```

> Browsers will show a certificate warning for self-signed certs—this is expected for local testing. Use `curl -k https://localhost:1234/` or [mkcert](https://github.com/FiloSottile/mkcert) for a locally trusted certificate.

Endpoints available in the example server:
- `http://localhost:1234/` — Welcome page linking to the builder
- `http://localhost:1234/html` — Static `examples/public/index.html`
- `http://localhost:1234/builder` — Visual Flow Builder UI
- `GET /api/flows` — List persisted flows (JSON)
- `POST /api/flows` — Save/update a flow and persist to `data/flows.json`
- Any unmatched request falls through to matching dynamic flows (see `data/flows.json` for sample routes like `GET /:name/:id` and `ALL /ping`).

### 3. Run the Tests

```bash
cmake --build build
./build/nomos_tests

# Or via CTest
ctest --test-dir build --output-on-failure
```

---

## Project Structure

```text
.
├── CMakeLists.txt           # Builds libnomos, nomos_example, nomos_tests
├── .github/workflows/ci.yml # Ubuntu 24.04 CI (g++-14, Release build, ctest)
├── include/                 # Public & internal headers
│   ├── nomos.hpp            # App (routing, middleware, fallback, listen)
│   ├── http.hpp             # Umbrella header (parser, request, response)
│   ├── http_parser.hpp      # HttpParser
│   ├── request.hpp          # Request data object + accessors
│   ├── response.hpp         # Response fluent builder
│   ├── socket.hpp           # SocketEngine + SocketError
│   ├── thread_pool.hpp      # std::jthread ThreadPool
│   ├── flow.hpp             # Flow, FlowStore, FlowExecutor
│   ├── const.hpp            # HTTP constants, status codes, limits
│   └── types.hpp            # Platform socket_t, headers, handler typedefs
├── src/                     # Library implementation
│   ├── nomos.cpp
│   ├── http.cpp
│   ├── socket.cpp
│   ├── thread_pool.cpp
│   └── flow.cpp
├── examples/
│   ├── main.cpp             # Demo server + Flow API + builder host
│   └── public/              # Static assets & visual builder frontend
│       ├── index.html
│       ├── builder.html     # Self-contained builder UI (inline JS)
│       ├── builder.js       # Separate legacy/alternate script
│       └── builder.css      # Styles for builder.js
├── data/
│   ├── flows.json           # Persisted visual flows
│   └── kv.json              # Persisted KV & counter state
└── tests/
    ├── test_http.cpp        # HttpParser Catch2 tests
    └── test_thread_pool.cpp # ThreadPool Catch2 tests
```

---

## API Overview

### `nomos::App`

| Method | Description |
|--------|-------------|
| `get(path, handler)` | Register a `GET` route |
| `post(path, handler)` | Register a `POST` route |
| `put(path, handler)` | Register a `PUT` route |
| `patch(path, handler)` | Register a `PATCH` route |
| `del(path, handler)` | Register a `DELETE` route (`delete` is a C++ keyword) |
| `options(path, handler)` | Register an `OPTIONS` route |
| `head(path, handler)` | Register a `HEAD` route |
| `all(path, handler)` | Register a catch-all method route |
| `use(middleware)` | Register global middleware `(req, res, next)` |
| `use(prefix, middleware)` | Register path-prefix middleware |
| `setFallback(handler)` | Register a fallback handler for unmatched routes (set before `listen()`) |
| `listen(port, callback)` | Start the blocking HTTP accept loop (invokes `callback(port)` once bound) |
| `listen_https(port, cert_file, key_file, callback)` | Start the blocking HTTPS/TLS accept loop (requires `-DNOMOS_ENABLE_TLS=ON`) |

Exact route matches always take precedence over `:param` routes. Handlers can take either `(const Request&, Response&)` or `(const Request&, Response&, NomosNextFunction)`.

### `nomos::http::Request`

Public fields: `method`, `path`, `version`, `body`, `headers`, `query`, `params`, `cookies`.

| Method | Description |
|--------|-------------|
| `get_header(name)` | Case-insensitive header lookup (`std::optional<std::string>`) |
| `header_or(name, fallback="")` | Case-insensitive header lookup with fallback |
| `query_param(name, fallback="")` | URL-decoded query parameter lookup |
| `param(name, fallback="")` | Matched `:param` route parameter lookup |
| `cookie(name, fallback="")` | Parsed `Cookie` header lookup |

### `nomos::http::Response`

Fluent builder passed to handlers:

| Method | Description |
|--------|-------------|
| `status(code)` | Set HTTP status code (default `200`) |
| `header(key, value)` | Update (case-sensitive) or append a header |
| `headers(vec)` | Append multiple headers |
| `body(str)` | Set response body |
| `json(str)` | Set `Content-Type: application/json` and body |
| `file(path)` | Read file into body and set MIME type by extension |
| `redirect(url, status=302)` | Send immediate `301`/`302` redirect |
| `send_status(code)` | Send standard status code and short text body |
| `send(body="")` | Serialize headers and body and write to the client socket |

### `nomos::flow` (Visual Flow Engine)

- `FlowStore`: thread-safe in-memory store with `save()`, `list()`, `remove()`, `find_match()`, `to_json()`, `load_default()`, `save_default()`, `load_from_file()`, `save_to_file()`, and tolerant JSON parsers `parse_json()` / `parse_many()`.
- `FlowExecutor`:
  - `render_template()` — replaces `{{method}}`, `{{path}}`, `{{body}}`, `{{params.*}}`, `{{query.*}}`, `{{header.*}}`, `{{vars.*}}`, `{{hash}}`, `{{counter.*}}`, and bare `{{var}}` tokens.
  - `execute()` — runs ordered blocks:
    - **Chain blocks:** `log`, `hash`, `auth`, `counter`, `kvSet`, `kvGet`, `delay`, `time`, `random`, `requireQuery`, `requireHeader`
    - **Terminal blocks:** `respond`, `json`, `file`, `redirect`, `echo`
  - `sha256_hex()` — dependency-free SHA-256 helper used by the `hash` block.

---

## Known Limitations

- Blocking I/O with one connection per worker thread and a fixed pool size of 10 in `App` (no keep-alive, chunked transfer encoding, or read timeouts).
- Middleware does not short-circuit route execution if it sends a response without calling `next()`.
- `Response::file()` does not enforce path-traversal restrictions—validate untrusted paths before passing them in.
- `Response::header()` matches header names case-sensitively (unlike `Request::get_header()`).
- `Response::get_status_line()` only maps `200`, `201`, `204`, `301`, `302`, `400`, `404`, and `500`—other status codes (such as `401` from the `auth` flow block) fall back to `HTTP/1.1 500 Internal Server Error`.
- `App::listen()` / `App::listen_https()` run an infinite loop with no shutdown API and return silently if socket or TLS setup fails.
- See [PROJECT_OVERVIEW.md](PROJECT_OVERVIEW.md) for a full architecture walkthrough and additional technical notes.

---

## Contributing

Contributions are welcome!

- **Code style:** C++23, no exceptions, match existing patterns (see `.clangd` for compiler warnings)
- **PRs:** Keep changes focused and include Catch2 tests where possible
- **Issues:** Please check existing issues before opening a new one

---

## Roadmap

- [x] Optional HTTPS / TLS support (`NOMOS_ENABLE_TLS`, OpenSSL)
- [ ] General JSON request body parsing
- [ ] Chunked transfer encoding & HTTP keep-alive
- [ ] Additional HTTP status lines (`401`, `403`, `405`, `429`, etc.)
- [ ] Middleware short-circuiting & response-sent guard
- [ ] Path-traversal protection in `Response::file()`
- [ ] Graceful shutdown & error reporting from `App::listen()`
- [ ] Windows CI workflow
- [ ] Expanded unit tests (headers/query/cookies, routing, responses, flows, SHA-256, TLS)

---

## License

Nomos is open-source software licensed under the [MIT License](LICENSE).
