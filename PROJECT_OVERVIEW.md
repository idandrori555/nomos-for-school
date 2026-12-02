# Nomos — Complete Project Deep-Dive

> An in-depth, file-by-file walkthrough of the **Nomos** C++23 web framework and its
> visual backend builder. This document is a read-only analysis of the source that
> exists in the repository at the time of writing. No code was compiled or executed.

---

## 1. What Nomos is

Nomos is an **ultra-lightweight HTTP web framework for C++23** whose stated goal is
"Express-like simplicity. Bare-metal C++ speed." It provides:

- A small, fluent routing API (`app.get`, `app.post`, `app.all`, …).
- A middleware pipeline (`app.use`, including path-scoped middleware).
- Thread-pool-based concurrency (one worker per accepted connection).
- A fluent `Response` builder (`status`, `header`, `body`, `json`, `file`, `redirect`).
- A hand-written HTTP/1.1 parser and a raw BSD/Winsock socket layer.
- A **visual Flow Builder** web UI that compiles drag-and-drop blocks into routes that
  are executed at runtime by a C++ "flow engine" (no recompilation required).
- A tiny hand-written JSON parser, a persistent key/value store, and an inline SHA-256
  implementation used by the builder's blocks.

- **Language:** C++23 (`std::expected`, `std::format`, `std::jthread`, `std::stop_token`).
- **License:** MIT (Copyright 2026 Idan Drori).
- **Platforms:** Linux and Windows (Winsock).
- **Dependencies:** none at runtime; Catch2 v3.4.0 is fetched for tests.
- **Author / repo:** Idan Drori (`idandrori555/Nomos`).

---

## 2. Executive summary

| Area | Implementation | Notes |
|------|----------------|-------|
| HTTP parsing | Hand-written in `src/http.cpp` | Start line, headers, query, cookies, URL-decode |
| Socket server | Raw sockets in `src/socket.cpp` | `socket`/`bind`/`listen`/`accept`; blocking |
| Concurrency | `std::jthread` pool in `src/thread_pool.cpp` | Fixed size (10) used by `App` |
| Routing | `App` in `include/nomos.hpp` + `src/nomos.cpp` | Static + `:param` routes, `ALL`, fallback |
| Middleware | `App::use` | Global and prefix-scoped, recursive dispatch |
| Response | `Response` in `src/http.cpp` | Fluent builder; whole-body writes |
| Static files | `Response::file` | Reads whole file into memory; MIME by extension |
| Visual builder | `flow/` engine + `examples/public/*` | JSON-defined flows executed at runtime |
| Persistence | `data/flows.json`, `data/kv.json` | Hand-rolled JSON; no external deps |
| Crypto | Inline SHA-256 in `src/flow.cpp` | Used by the `hash` flow block |
| Tests | Catch2 (`tests/`) | Parser + thread pool only |
| CI | GitHub Actions | Ubuntu + g++-14 |

**Important discrepancy:** the `README.md` feature table/roadmap marks route parameters,
request header/cookie/query accessors, and dynamic routes as "planned", but the actual
source **already implements** all of these (see `Request::query`, `params`, `cookies`,
`App::match_route`, `HttpParser`). `TASKS.txt` likewise lists items that are already
done. The README is stale relative to the code.

---

## 3. Repository layout

```
nomos-for-school/
├── CMakeLists.txt              # Build: static lib, example, tests
├── README.md                   # Marketing + API + (stale) roadmap
├── TASKS.txt                   # Open TODO notes
├── LICENSE                     # MIT
├── .clangd                     # clangd flags (C++23, warnings)
├── .gitignore                  # build outputs ignored
├── .github/workflows/ci.yml    # Ubuntu CI: configure, build, ctest
│
├── include/                    # Public + internal headers
│   ├── nomos.hpp               # App class (routing/middleware/listen)
│   ├── types.hpp               # socket_t, Header(s), handler typedefs
│   ├── const.hpp               # HTTP strings, status codes, limits
│   ├── request.hpp             # Request data object + accessors
│   ├── response.hpp            # Response fluent builder
│   ├── http_parser.hpp         # HttpParser declaration
│   ├── http.hpp                # Umbrella header (parser+req+resp)
│   ├── socket.hpp              # SocketEngine + SocketError
│   ├── thread_pool.hpp         # ThreadPool
│   └── flow.hpp                # Flow / FlowStore / FlowExecutor
│
├── src/
│   ├── nomos.cpp               # App::listen accept loop + routing/middleware
│   ├── http.cpp                # Parser, Request accessors, Response impl
│   ├── socket.cpp              # Socket engine (Linux + Windows)
│   ├── thread_pool.cpp         # jthread worker pool
│   └── flow.cpp                # Flow store, JSON parser, executor, SHA-256, KV
│
├── examples/
│   ├── main.cpp                # Demo server on :1234 + flow API + builder
│   └── public/
│       ├── index.html          # Minimal static page ("Hello World")
│       ├── builder.html        # Full visual builder (inlines its own JS + Tailwind)
│       ├── builder.js          # Standalone builder script (separate variant)
│       └── builder.css         # Standalone builder styles (used by builder.js)
│
├── tests/
│   ├── test_http.cpp           # Parser valid/invalid cases
│   └── test_thread_pool.cpp    # Pool execution + destructor lifecycle
│
├── data/
│   ├── flows.json              # Persisted visual flows
│   └── kv.json                 # Persisted key/value + counter state
│
└── build/                      # Generated (gitignored) artifacts
```

### Note on stale build artifacts

The checked-in `build/` directory and `.cache/clangd/index/` contain references to
source files that **no longer exist** in the tree, e.g. `store.cpp`, `crypto.cpp`,
`protocol.cpp`, `gui.cpp`, `client.cpp`, `route_matcher.cpp`, `json.cpp`, `sha256.cpp`,
`kv_store.cpp`, `flow_store.cpp`, `flow_executor.cpp`, `flow_parser.cpp`. These are
leftovers from a larger/earlier architecture (and/or generated index files). They are
not part of the current build (`CMakeLists.txt` lists only `src/nomos.cpp`,
`src/http.cpp`, `src/socket.cpp`, `src/thread_pool.cpp`, `src/flow.cpp`). Treat `build/`
and `.cache/` as generated, non-authoritative data.

---

## 4. Build system (`CMakeLists.txt`)

- `cmake_minimum_required(VERSION 3.25)`, project `nomos` v0.1.0, `LANGUAGES CXX`.
- `CMAKE_EXPORT_COMPILE_COMMANDS ON` (for clangd) and `set(CMAKE_CXX_STANDARD 23)`
  with `STANDARD_REQUIRED ON` and `EXTENSIONS OFF`.
- **Static library `nomos`** from the five `src/*.cpp` files.
- Public include dir: `include/` (via generator expression `BUILD_INTERFACE`).
- **Windows:** links `ws2_32` when `WIN32`.
- **Executable `nomos_example`** from `examples/main.cpp`, linked to `nomos`.
- **Tests:** `enable_testing()`, `FetchContent` pulls Catch2 `v3.4.0`
  (`GIT_TAG v3.4.0`) with `CATCH_BUILD_TESTING`/`CATCH_BUILD_EXAMPLES` off.
  `nomos_tests` = `tests/test_http.cpp` + `tests/test_thread_pool.cpp`, linked to
  `nomos` and `Catch2::Catch2WithMain`.
- Registers two CTest entries (`HttpTests`, `ThreadPoolTests`) that both run the same
  `nomos_tests` binary. Since no Catch2 tag filter is passed, both CTest entries run
  **all** tests; the split is nominal.

**Expected build commands** (from README): `cmake -B build -DCMAKE_BUILD_TYPE=Release`
then `cmake --build build`, run `./build/nomos_example`, tests via `./build/nomos_tests`
or `ctest --test-dir build`.

---

## 5. Architecture overview

```
                    +--------------------------------------------------+
   HTTP client ---> |  SocketEngine::listen(port) -> accept loop       |
                    |      (src/nomos.cpp App::listen)                 |
                    +-----------------------+--------------------------+
                                            | accept_connection()
                                            v
                    +--------------------------------------------------+
                    |  ThreadPool.enqueue(connection task)             |
                    |      max 10 workers (consts::MAX_THREADS)        |
                    +-----------------------+--------------------------+
                                            v
   +-------------------------------------------------------------------------------+
   | Per connection:                                                               |
   |   SocketEngine::read_request(fd)      -> raw bytes (<= 1 MiB)                 |
   |   HttpParser::parse(raw)              -> Request{method,path,version,body,    |
   |                                                   headers,query,cookies}      |
   |   Response res{fd}                    -> default headers (Server/CT/close)    |
   |   App::execute_all_middleware(req,res)-> global + prefix-scoped middleware     |
   |   App::find_handlers(method,req)      -> exact match, then :param patterns     |
   |       -> run_chain(handlers)          -> recursive next() dispatch            |
   |   if none: find_handlers("ALL", req)  -> catch-all                            |
   |   if none: m_fallback (flow engine)   -> FlowStore::find_match + execute      |
   |   else: 404 "Not Found!"                                                       |
   |   SocketEngine::close_connection(fd)                                          |
   +-------------------------------------------------------------------------------+
                                            |
                        Response::send() -> SocketEngine::send_response(fd, bytes)
```

Key properties of the model:

- **One blocking connection per worker.** There is no event loop, no `epoll`, no
  non-blocking I/O, no keep-alive. Each accepted socket is read fully, handled, and
  closed (`Connection: close` is a default response header).
- **Thread pool is fixed at 10** for `App` (`m_thread_pool{consts::MAX_THREADS}`).
  A slowloris-style client can occupy a worker indefinitely because there are no read
  timeouts.
- The server **never stops**: `App::listen` is an infinite `while (true)` accept loop.

---

## 6. Headers and modules, file by file

### 6.1 `include/types.hpp`

- Platform detection: on `__linux__` it undefines `NOMOS_IS_WINDOWS`; on Win32 it
  defines it and includes `<winsock2.h>`.
- `socket_t` = `SOCKET` on Windows, `int` on Linux (lines 22–26).
- `Header {std::string key, value}` and `Headers = std::vector<Header>`.
- `status_t` and `port_t` are `unsigned short`.
- Function typedefs:
  - `NomosListenCallback = std::function<void(port_t)>`
  - `NomosHandler = std::function<void(const Request&, Response&)>` (defined but not
    used by the routing API)
  - `NomosNextFunction = std::function<void(void)>`
  - `NomosRouteHandler = std::function<void(const Request&, Response&, NomosNextFunction)>`
  - `NomosMiddleware = std::function<void(Request&, Response&, NomosNextFunction)>`

### 6.2 `include/const.hpp`

Compile-time constants:

- CRLF (`"\r\n"`), HTTP method names (`GET/POST/PUT/PATCH/DELETE/OPTIONS/HEAD/ALL`).
- Status codes: 200, 201, 204, 301, 302, 400, 404, 500.
- `MAX_CHUNK_SIZE = 4096`, `MAX_THREADS = 10`, `INVALID_PORT = 0`.
- `INVALID_SOCKET`: `-1` on Linux, `~0u` on Windows (per Winsock semantics).
- `NomosEmptyLambda` (a no-op constant lambda).

### 6.3 `include/request.hpp`

A plain data object with public fields:

- `method`, `path`, `version`, `body`, `headers` (`Headers`).
- `query` (`unordered_map<string,string>`), `params`, `cookies`.
- A constructor taking all fields (query/cookies default empty).
- Accessors (implemented in `src/http.cpp`):
  - `std::optional<std::string> get_header(name)` — case-insensitive.
  - `header_or(name, fallback="")`.
  - `query_param(name, fallback="")`.
  - `param(name, fallback="")`.
  - `cookie(name, fallback="")`.

### 6.4 `include/response.hpp`

`Response` holds `m_client_fd`, `m_status` (default 200), `m_body`, `m_headers`.

Public fluent API:

- `status(status_t)`, `headers(const Headers&)` (append), `header(key,value)`
  (update-or-append; **key comparison is case-sensitive** here),
  `body(std::string)`, `json(std::string_view)` (sets `Content-Type: application/json`),
  `file(std::string_view)` (MIME + full file read).
- `redirect(url, status=302)` (send immediately, normalizes to 301/302),
  `send_status(status)` (sends status text body), `send(std::string_view="" )`
  (builds and writes the full response).
- Static helpers: `get_status_line`, `get_headers_str`, `get_content_type`.

### 6.5 `include/http_parser.hpp` and `include/http.hpp`

`HttpParser` static interface:

- `parse_start_line(line, method&, path&, version&)`.
- `parse_headers(header_section) -> Headers`.
- `parse(raw_http) -> std::optional<Request>`.
- `url_decode(encoded) -> std::string`.

`http.hpp` is an umbrella that includes `http_parser.hpp`, `request.hpp`,
`response.hpp`.

### 6.6 `include/socket.hpp`

```cpp
enum class SocketError { CreateFailed, BindFailed, ListenFailed };

struct SocketEngine {
  socket_t server_fd{consts::INVALID_SOCKET};
  std::expected<void, SocketError> listen(port_t port) noexcept;
  socket_t accept_connection() noexcept;
  static std::string read_request(socket_t client_fd);
  static void send_response(socket_t client_fd, std::string_view response);
  static void close_connection(socket_t fd);
};
```

### 6.7 `include/thread_pool.hpp`

```cpp
class ThreadPool {
public:
  ThreadPool(size_t num_threads = std::thread::hardware_concurrency());
  ~ThreadPool() noexcept;
  void enqueue(std::function<void()> task);
private:
  std::queue<std::function<void(void)>> m_tasks;
  std::mutex m_mutex;
  std::condition_variable_any m_cv;
  bool m_stop = false;
  std::vector<std::jthread> m_threads;   // declared last => destroyed first
};
```

### 6.8 `include/nomos.hpp` — the `App` class

Public surface:

- `listen(port_t, NomosListenCallback = nullptr)`.
- `use(NomosMiddleware)` — global middleware.
- `use(std::string_view prefix, NomosMiddleware)` — prefix-scoped middleware.
- `setFallback(NomosRouteHandler)` — dynamic-flow fallback (set before `listen`).
- Templated route registration: `get`, `post`, `put`, `patch`, `del` (because
  `delete` is a keyword), `options`, `head`, `all`.
- Internals: `std::vector<MiddlewareEntry>` where `MiddlewareEntry{prefix, fn}`;
  `m_routes` is `unordered_map<METHOD, unordered_map<PATH, vector<NomosRouteHandler>>>`;
  `m_fallback`; and `internal::ThreadPool m_thread_pool{consts::MAX_THREADS}`.
- `wrap_handler` uses `if constexpr (std::is_invocable_v<Decayed, const Request&,
  Response&, NomosNextFunction>)`:
  - 3-arg handlers are stored directly.
  - 2-arg handlers are wrapped in a 3-arg lambda that runs the handler then calls
    `next()` (auto-continue), and guards `if (next) next();`.
- Private: `add_route`, `execute_all_middleware`, `match_route` (static).

### 6.9 `include/flow.hpp` — the visual backend engine

- `FlowBlock { std::string type; unordered_map<string,string> props; }`
- `Flow { id, method, path, vector<FlowBlock> }`
- `FlowStore`:
  - `save`, `list`, `remove`.
  - `find_match(method, path, out_params) -> optional<Flow>` (exact then `:param`,
    `ALL` aware).
  - `to_json`, `load_default`, `save_default`, `load_from_file`, `save_to_file`.
  - static `parse_json(body)` and `parse_many(body)` (tolerant mini-parser).
  - private mutex + `m_flows`; static `match_route` (duplicate of `App::match_route`).
- `FlowExecutor`:
  - `render_template(tmpl, req, params, vars={})`.
  - `execute(flow, req, res, params)`.
  - `sha256_hex(input)` — dependency-free SHA-256.

---

## 7. Request lifecycle in detail

### 7.1 Accept loop (`src/nomos.cpp:7-122`)

1. Construct a local `SocketEngine engine`.
2. `engine.listen(port)`; if it fails (returns `std::unexpected`), `listen` silently
   returns (no error surfaced to the caller).
3. Invoke the listen callback with `port`.
4. Define `run_chain` — a recursive lambda that dispatches handlers in order. Each
   handler receives a `next` that calls the following handler. If a handler never
   calls `next`, the chain stops.
5. Define `find_handlers` — looks up `m_routes[method]`; first tries an **exact path**
   match (clearing `req.params`); then iterates all registered patterns calling
   `match_route`, copying matched params into `req.params`. Returns `nullptr` if no
   match. Note this is O(number of routes in that method) for the parameter pass.
6. Infinite loop: `accept_connection()`; skip invalid sockets; enqueue a task capturing
   `this`, `client_fd`, `run_chain`, `find_handlers` by copy.
7. Task body:
   - `read_request(client_fd)`.
   - `Response res{client_fd}`.
   - `HttpParser::parse(raw)`; on failure: `400 Bad Request!` + close.
   - `execute_all_middleware(req, res)`.
   - Try specific method route; `route_found = true` if handlers exist.
   - If not found, try the `"ALL"` pseudo-method.
   - If still not found: use `m_fallback` if set, else `404 Not Found!`.
   - `close_connection(client_fd)`.

### 7.2 Route pattern matching (`App::match_route`, `src/nomos.cpp:134-187`)

- Fast path: if the pattern contains no `':'`, it is a pure equality check.
- Otherwise it walks `/`-separated segments with a `next_segment` lambda.
- A segment beginning with `':'` matches any single non-empty segment; the captured
  value is URL-decoded via `HttpParser::url_decode` and stored as `{name: value}`.
- Segment counts must agree; literal segments must be equal.
- Because `unordered_map` iteration is unspecified, if multiple parameterized patterns
  match, **which one wins is not deterministic**. Exact matches always win because they
  are looked up first.

### 7.3 Middleware (`App::execute_all_middleware`, `src/nomos.cpp:189-224`)

- If no middleware, returns.
- Recursive `dispatch(self, idx)` skips entries whose non-empty `prefix` does not match
  the start of `req.path` (`req.path.compare(0, prefix.size(), prefix)`).
- Each matched middleware gets a `next` that advances to `idx + 1`.
- **Ordering:** global middleware (`prefix == ""`) is not reordered; it runs in
  registration order interleaved with prefix-scoped entries.
- **Behavioral note:** the server runs routing *after* middleware regardless of whether
  a middleware short-circuited (sent a response and skipped `next`). There is no
  "response already sent" flag, so a middleware that both responds and fails to call
  `next` will still allow the route handler to run and potentially write a second
  response to the same socket. In practice the example's middleware is commented out.

---

## 8. HTTP parsing (`src/http.cpp`)

### 8.1 `parse_start_line` (lines 12–27)

Splits on the first two spaces into method / target / version. Returns false if either
space is missing or any token is empty.

### 8.2 `parse_headers` (lines 40–71)

Iterates CRLF-delimited lines until an empty line. Splits on the first `':'`, trims
**leading spaces only** from the value, and pushes `{key, value}`. Lines without a colon
are silently skipped. Malformed/obsolete folding is not supported.

### 8.3 `HttpParser::parse` (lines 73–177)

- Rejects empty input or missing CRLF after the start line.
- Locates `\r\n\r\n`; everything after is the body (verbatim; **no Content-Length or
  chunked validation during parse**).
- Parses the remaining header block.
- Splits the target on `'?'`; path is the part before, query the part after (a `'#'`
  fragment is dropped defensively).
- Query parsing: split on `'&'`, then on `'='`, URL-decode key and value, skip empty
  keys. Stores in `Request::query`.
- Empty path defaults to `"/"`.
- Cookie parsing: scans headers **case-insensitively** for `Cookie`; splits on `';'`,
  trims spaces around key/value, URL-decodes values, stores in `Request::cookies`.
- Returns a fully-populated `Request`.

### 8.4 `url_decode` (lines 179–221)

- `'+' -> ' '`, `%XX` hex decoding (upper/lowercase hex accepted), otherwise copies
  bytes. A stray `%` at the end is copied literally. Note the outer condition
  `i + 2 < encoded.size() + 1` is awkward but the inner guard `i + 2 < encoded.size()`
  prevents out-of-range reads.

### 8.5 Request accessors (lines 244–283)

- `get_header` compares names case-insensitively via a local `header_name_eq`, returns
  the **first** matching value.
- `header_or`, `query_param`, `param`, `cookie` return the stored value or a fallback.

---

## 9. Response implementation (`src/http.cpp:285-492`)

### 9.1 Construction (lines 285–291)

Default headers added in order: `Server: Nomos`, `Content-Type: text/html`,
`Connection: close`.

### 9.2 Status line (lines 303–334)

Explicit mappings for 200/201/204/301/302/400/404/500; **any other code becomes
`HTTP/1.1 500 Internal Server Error`** in the status line (but `m_status` itself is
unchanged).

### 9.3 MIME type (`get_content_type`, lines 336–368)

By suffix: `.css`, `.js`, `.json`, `.png`, `.jpg/.jpeg`, `.svg`, `.ico`, `.txt`,
`.html/.htm`; default `text/html`. No charset parameter.

### 9.4 Fluent setters (lines 370–414)

Return `*this` for chaining. `header(key,value)` updates the first case-sensitive match
or appends. `json()` sets the JSON content type and body.

### 9.5 `file()` (lines 416–434)

- Determines MIME from the path.
- Materializes `std::string path{file_path}` (because `string_view` is not necessarily
  null-terminated).
- Opens binary; on failure sets `404` and body `"Not Found!"` and logs to `stderr`.
- Otherwise reads the **entire file** into `m_body`.
- **No path traversal protection in C++.** The builder UI *warns* about `..`, but the
  server itself will serve whatever path it is given (relative to CWD). This is a
  security-relevant limitation for any untrusted flow input.

### 9.6 `redirect` / `send_status` (lines 436–470)

- `redirect` forces status to 301 or 302, sets `Location`, and sends.
- `send_status` maps a few codes to short text bodies.

### 9.7 `send` (lines 472–491)

- Chooses the explicit `response` argument if non-empty, else `m_body`.
- Formats:
  ```
  <status line>\r\n
  Content-Length: <len>\r\n
  <all headers>\r\n
  <body>
  ```
- Writes via `SocketEngine::send_response`.

Note: there is no HEAD special-case (a HEAD route that sends a body will transmit it),
no chunked encoding, and no automatic `Date` header.

---

## 10. Socket layer (`src/socket.cpp`)

### 10.1 `listen(port)` (lines 16–55)

- Windows: `WSAStartup(MAKEWORD(2,2))`; failure -> `CreateFailed`.
- `socket(AF_INET, SOCK_STREAM, 0)`; invalid -> `CreateFailed`.
- `SO_REUSEADDR` (with a Windows `const char*` cast); failure closes the socket and
  returns `BindFailed` (a slightly misleading error bucket).
- `sockaddr_in` bound to `INADDR_ANY` and `htons(port)`; failure -> `BindFailed`.
- `::listen(server_fd, SOMAXCONN)`; failure -> `ListenFailed`.
- No `WSACleanup` on Windows; no explicit shutdown handling.

### 10.2 `accept_connection` (lines 58–67)

Blocking `accept`, discards client address. Returns the socket.

### 10.3 `read_request` (lines 70–123)

- Reads into a `std::array<char, 4096>` (uses `size-1 = 4095` per read).
- Total cap `1 << 20` (1 MiB).
- Loop logic:
  - Break on `<= 0` (closed/error).
  - Append bytes.
  - **Short read -> break** (assumes no more data ready).
  - On a full chunk, if headers (`\r\n\r\n`) are present, scan for `Content-Length:`
    or `content-length:` (only these two casings), parse it defensively, and break once
    the body has reached that length.
- Implication: for requests larger than 4095 bytes it relies on either a short read or a
  recognized `Content-Length` to stop; header-name casing variants beyond the two
  handled could cause extra blocking reads. No read timeout is set.

### 10.4 `send_response` (lines 126–141)

Loops `write`/`send` until all bytes are sent or an error occurs. On Windows uses
`int` and `send`; on POSIX `ssize_t` and `write`.

### 10.5 `close_connection` (lines 144–154)

`closesocket` on Windows, `close` on POSIX; ignores `INVALID_SOCKET`.

---

## 11. Thread pool (`src/thread_pool.cpp`)

- Constructor spawns `num_threads` `std::jthread`s. Each worker loop:
  - Waits on a `condition_variable_any` with predicate:
    `m_stop || !m_tasks.empty() || stop_token.stop_requested()`.
  - Returns when `(m_stop || stop_requested) && tasks empty`.
  - Otherwise pops a task and executes it outside the lock.
- `enqueue` locks, refuses if `m_stop`, pushes, then `notify_one`.
- Destructor sets `m_stop = true` under the lock and `notify_all`.
- Member order guarantees `m_threads` is destroyed **first** (declared last), so the
  `jthread` destructors join before the mutex/queue/condition-variable are destroyed.
  This is called out by the comment `// Destroyed first!`.

The pool executes plain `std::function<void()>` tasks; it does not return futures or
propagate exceptions (an exception escaping a task would call `std::terminate`).

---

## 12. The Flow engine (`src/flow.cpp` + `include/flow.hpp`)

This is the "no-code backend" subsystem. The browser builder posts JSON flows to
`POST /api/flows`; the example server stores them and, when no static route matches,
matches an incoming request against a stored flow and executes its blocks.

### 12.1 Minimal JSON tooling (anonymous namespace, lines 15–190)

A deliberately small, tolerant JSON reader (not a general parser):

- `skip_ws` — whitespace skipper.
- `parse_quoted` — parses `"..."` with `\" \\ \n \r \t` escapes; unknown escapes are
  preserved literally.
- `json_escape` — inverse escaping for output.
- `extract_string_field(s, key, out, from=0)` — finds `"key"` then `:` then a quoted
  string or a bare token (numbers/booleans).
- `extract_balanced` — given a position, returns the range of a balanced `{...}` /
  `[...]`, respecting strings and escapes.
- `safe_stoi` — bounded integer parse with sign support, rejects non-digits and values
  over 99999, returns a fallback.
- `upper_method` — ASCII uppercase helper.

This is why `FlowStore::parse_json` "never throws" and is resilient to unknown fields.

### 12.2 `KvStore` (lines 193–343, singleton)

- `KvStore::instance()` — Meyers singleton.
- Data: `unordered_map<string,string>` + mutex + `m_loaded`.
- `ensure_loaded()` — tries `data/kv.json`, `../data/kv.json`, `../../data/kv.json`,
  `kv.json`; parses flat `{"k":"v",...}` pairs; caps key ≤ 128, value ≤ 8192 and at most
  512 entries.
- `get(key, fallback)`, `set(key, value)` (key ≤ 128, value ≤ 8192), then `persist()`.
- `incr(name, step)` — reads `counter.<name>`, parses it, adds `step`, clamps to
  `[-999999999, 999999999]`, stores and persists. (`(void)cur;` is a leftover.)
- `persist()` — snapshots under lock, serializes flat JSON, tries
  `data/kv.json`, then `../data/kv.json`, then `kv.json`.

Persistence is best-effort and path-dependent on the current working directory.

### 12.3 `FlowStore`

- `save(flow)` — requires non-empty `id` and `path`; defaults method to `GET`, uppercases
  it, prepends `/` to the path if missing; replaces an existing flow with the same id or
  appends.
- `list()` — copy under lock.
- `remove(id)` — erase by id.
- `match_route` — duplicate of `App::match_route` (same `:param` semantics).
- `find_match(method, path, out_params)` — uppercases method; exact match first
  (`f.method == m || f.method == "ALL"`), then parameterized patterns. First match wins
  (deterministic by vector order, unlike `App`'s unordered map).
- `to_json()` — serializes to the GUI schema:
  `[{"id":..,"trigger":{"method":..,"path":..},"blocks":[{"type":..,"<prop>":".."}]}]`.
- `load_from_file` / `save_to_file` — explicit path.
- `load_default` — probes `data/flows.json`, `../data/flows.json`,
  `../../data/flows.json`, `flows.json`, `examples/public/flows.json`,
  `../examples/public/flows.json`. Returns true for empty file; refuses to overwrite
  existing in-memory flows with a garbage file.
- `save_default` — tries `data/flows.json`, `../data/flows.json`, then `flows.json`.
- `parse_json` — accepts either `{"trigger":{"method","path"},"blocks":[...]}` or a flat
  `{"method","path",...}`; defaults id to `"flow1"`, method to `GET`, uppercases method;
  requires a path. Parses block objects via `parse_block_object`, which extracts a known
  set of string props (`message, status, body, json, path, contentType, file, text, as,
  token, header, name, step, key, value, default, url, ms, min, max, expected, format`),
  defaults unknown types to `"log"`, aliases `file` prop to `path` for `file` blocks.
  Limits: 32 blocks/flow.
- `parse_many` — handles a top-level array of flows (up to 128) or a single object.

### 12.4 `FlowExecutor::render_template` (lines 777–852)

Replaces `{{...}}` placeholders:

| Placeholder | Source |
|-------------|--------|
| `{{method}}` | `req.method` |
| `{{path}}` | `req.path` |
| `{{body}}` | `req.body` |
| `{{params.name}}` | flow params map, else `req.param(name)` |
| `{{query.x}}` | `req.query_param(x)` |
| `{{header.x}}` | `req.header_or(x)` |
| `{{vars.x}}` | execution `vars` map |
| `{{hash}}` | `vars["hash"]` |
| `{{counter.x}}` | `vars["counter.x"]` |
| `{{name}}` (bare) | `vars[name]`, else the literal placeholder text |

Unknown placeholders are left untouched (bare-token branch). Leading/trailing spaces
inside the braces are trimmed.

### 12.5 `FlowExecutor::execute` (lines 863–1105)

Iterates blocks in order. `vars` accumulates values from earlier blocks.

**Chain blocks** (continue to next block):

| Type | Behavior |
|------|----------|
| `log` | Prints rendered `message` (default `[flow <id>]`) to stdout |
| `hash` | `sha256_hex(render(text))`; stores under `as` (default `hash`) and `hash` |
| `auth` / `requireToken` | Compares token from header (default `X-Auth-Token`), then query, then cookie; on mismatch/empty expected -> `401 {"ok":false,"error":"unauthorized"}` and stop |
| `counter` | `KvStore::incr(name, step)` (step clamped ±1,000,000; 0 -> 1); stores `counter.<name>` and `<name>` |
| `kvSet` (`kvset`,`set`) | Stores rendered key/value in KvStore and `vars` |
| `kvGet` (`kvget`,`get`) | Reads key (rendered), stores under `as` (default key), with rendered default |
| `delay` | Sleeps `ms` (default 500, clamped 0..10000) |
| `time` | Stores epoch seconds under `as` (default `now`), plus `<as>.iso` (UTC `%Y-%m-%dT%H:%M:%SZ`) and `now` |
| `random` | Uniform integer in `[min,max]` (defaults 1..100), stored under `as` (default `rand`); guarded by a static mutex + `mt19937` |
| `requireQuery` | Requires a query param (optionally equal to `expected`); else `400 {"ok":false,"error":"missing query: <k>"}` and stop |
| `requireHeader` | Same for a header (`key` or `header`); else `400 ... missing header ...` and stop |

**Terminal blocks** (send response and stop):

| Type | Behavior |
|------|----------|
| `redirect` | `res.redirect(url, status)` (301/302 only; else 302) |
| `echo` | JSON dump of `{method,path,params,query,vars}` (escaped) |
| `respond` | `res.status(status).body(render(body)).send()` |
| `json` | `res.json(render(json or body))` then send |
| `file` | `res.file(render(path))` then send; default `public/index.html` |

If no terminal block runs, it sends a safety response: `200 "ok"`.

### 12.6 `FlowExecutor::sha256_hex` (lines 696–775)

A compact FIPS-180 SHA-256:

- Standard 64 round constants `K`.
- Message padding (`0x80`, zero pad to 56 mod 64, 64-bit big-endian length).
- Eight working words initialized to the SHA-256 IV.
- Per-block message schedule and compression (`rotr`, `ch`, `maj`, `Σ0`, `Σ1`).
- Hex output loop (lines 765–773):

  ```cpp
  for (unsigned v : h)
    for (int i = 7; i >= 0; --i) {
      out.push_back(HEX[(v >> (i * 4 + 4)) & 0xF]);
      out.push_back(HEX[(v >> (i * 4)) & 0xF]);
    }
  ```

  **Observation (potential bug):** this emits two nibbles per iteration for `i = 7..0`,
  i.e. 16 hex chars per 32-bit word and 128 chars total, rather than the expected
  64. The high-nibble shift `i*4+4` becomes `32` at `i == 7`, which is out of range for a
  32-bit `unsigned` (undefined behavior), and the remaining iterations duplicate
  nibbles. The correct form for 8 digits/word is either one char per `i` with shift
  `i*4`, or two chars per `i` with `i = 3..0`. This should be verified with a known
  SHA-256 test vector; as written it likely produces a malformed digest. (Analysis only;
  not compiled/run.)

---

## 13. Example server (`examples/main.cpp`)

Startup:

1. `static flow::FlowStore g_flows; g_flows.load_default();` — loads `data/flows.json`.
2. Constructs `App app`.
3. (Two logging middlewares are present but commented out.)
4. Registers routes:
   - `GET /` — returns HTML text linking to `/builder`.
   - `GET /html` — serves `public/index.html` (via `serve_public`).
   - `GET /builder` — serves `builder.html`.
   - `GET /builder.js` — serves `builder.js`.
   - `GET /builder.css` — serves `builder.css`.
   - `GET /api/flows` — returns `g_flows.to_json()` as JSON.
   - `POST /api/flows` — parses the body, saves the flow, persists to disk, returns
     `{"ok":true,"id":"..."}` (400 on bad JSON).
5. `app.setFallback(...)` — when no static route matches: `g_flows.find_match(...)`;
   execute the flow, or 404 with a hint to visit `/builder`.
6. `app.listen(1234, callback)` — logs the server and builder URLs.

`serve_public` (lines 10–29) probes a list of relative paths
(`public/<f>`, `examples/public/<f>`, `../examples/public/<f>`,
`../../examples/public/<f>`) so it works whether the CWD is `examples/`, the repo root,
or `build/`. On success it calls `res.file(p).send()`; otherwise `404` with a message.

Note: the flow `file` block's default path is `public/index.html` (not
`examples/public/...`), so its default only resolves when the CWD is `examples/`.

---

## 14. Visual builder frontend (`examples/public/`)

There are effectively **two frontend variants**:

### 14.1 `builder.html` (served at `/builder`)

- A single self-contained page using **Tailwind CSS via CDN** (`cdn.tailwindcss.com`)
  and **Google Fonts** (JetBrains Mono + Plus Jakarta Sans). This means the "no
  dependencies" claim does not hold for this page at runtime.
- Contains the entire builder implementation **inline** (`<script>` near the end,
  lines ~482–1125), split into:
  - State: `blocks`, `selected`, `uidSeq`, `activeTab`.
  - `defaults(type)` — default props per block type.
  - `isTerminal(type)` — `respond/json/file/redirect/echo`.
  - `summary(block)` / `warn(block)` — human-readable summaries and validation warnings.
  - `render()` — rebuilds the canvas, per-block cards (drag/reorder/duplicate/delete),
    wires between blocks, selection.
  - `renderInspector()` — dynamic per-type form fields; `bind()` wires inputs to
    `b.props`.
  - `flowJson()` — builds the payload `{id, trigger:{method,path}, blocks}`.
  - `flowCpp(f)` — generates illustrative C++ source from the flow (preview only).
  - `renderPreviews()` — updates JSON and C++ preview panes.
  - `saveFlow()` — `POST /api/flows`, then refresh.
  - `testFlow()` — `fetch()`es the route with `:params` replaced by `demo`.
  - `loadFlows()` — `GET /api/flows`, click to load into the editor.
  - `saveDraft()` / `loadDraft()` — persist the editor state in `localStorage`
    (`nomos-draft`).
  - Event bindings for palette drag/click, tabs, copy, deploy, test, refresh, seed,
    clear, and Delete/Backspace deletion.
  - Seeds a default two-block flow (`log` + `respond`) if no draft exists.
- Uses Tailwind class names for styling; the `builder.css` file is **not** linked from
  this page.

### 14.2 `builder.js` + `builder.css` (served at `/builder.js`, `/builder.css`)

- A **separate, divergent implementation** of the same logic, styled by
  `builder.css` (custom CSS variables, grid layout, responsive breakpoints).
- `builder.html` does not reference either file, so these routes are effectively
  legacy/alternative assets. Keeping two implementations in sync is a maintenance
  hazard.

### 14.3 `index.html`

A minimal static "Hello World" page, served at `/html`.

### 14.4 Builder block palette (both variants)

`log`, `respond`, `json`, `file`, `hash`, `auth`, `counter`, `kvSet`, `kvGet`,
`redirect`, `echo`, `requireQuery`, `requireHeader`, `delay`, `time`, `random`.
Each maps to a corresponding `FlowExecutor` branch (see section 12.5).

---

## 15. Persisted data

- `data/flows.json` (single line): an array with two flows —
  - `hello`: `GET /:name/:id` -> `respond` with body
    `Hello {{params.name}} with ID {{params.id}}` (status 200).
  - `asd`: `ALL /ping` -> `respond` with body `pong` (status 200).
- `data/kv.json`: `{"counter.visits":"3"}` — a counter persisted by the `counter`
  block / `KvStore`.

Because `GET /:name/:id` matches *any* two-segment GET path, it acts as a broad catch-all
for two-segment URLs that are not covered by an exact static route. Exact matches are
tried first, so registered static routes still win.

---

## 16. Tests (`tests/`)

### `test_http.cpp`
Catch2 test cases:
- Valid: standard `GET /index.html HTTP/1.1`, and `POST / HTTP/1.1`.
- Invalid/malformed: empty string, missing terminator, missing spaces in the request
  line, and incomplete tokens. All expect `parse` to return `std::nullopt`.
Does **not** test headers, query, cookies, URL decoding, or routing.

### `test_thread_pool.cpp`
- Basic: a single task sets a promise (expects 42).
- Concurrency: 20 tasks on 4 threads with an atomic counter; waits on 20 futures and
  checks the count.
- Destructor lifecycle: jams 2 workers with spin loops, enqueues 5 more tasks, releases
  the spin flag, and confirms destruction does not deadlock (`SUCCEED`).
Does not test routing, sockets, response building, flows, KV, or SHA-256.

---

## 17. CI, tooling, and license

- **GitHub Actions** (`.github/workflows/ci.yml`): on push/PR to `main`/`develop`,
  on `ubuntu-24.04`: checkout, `apt-get install cmake g++-14`, configure Release with
  `g++-14`, build, and `ctest --output-on-failure`.
  - Note: `g++-14` may not be in the default Ubuntu 24.04 apt repositories (24.04 ships
    `g++-13`), which could make the "Install Modern Toolchain" step fragile.
  - The README advertises a "Windows Build passing" badge, but the workflow only targets
    Ubuntu.
- **`.clangd`**: adds `-Wall -Wextra -Wpedantic -Wshadow -std=c++23
  -fstandalone-debug`, background indexing, strict unused-include diagnostics.
- **`.gitignore`**: ignores object/static-library files and build directories
  (`/build/`, `/build_win/`, `/build_debug/`, `CMakeUserPresets.json`).
- **License**: MIT, Copyright (c) 2026 Idan Drori.

---

## 18. Concurrency and thread-safety analysis

- **Sockets/workers:** each connection is owned by exactly one worker; `Request` and
  `Response` are per-connection stack objects, so no sharing there.
- **`m_routes` / `m_middleware` / `m_fallback`:** written during setup before
  `listen()`, read by workers afterward. This is safe **only if no routes are
  registered after `listen()` starts** (the API allows it, but there is no
  synchronization).
- **`ThreadPool`:** `m_tasks` guarded by `m_mutex`; `m_stop` read by workers only while
  holding the lock inside the `wait` predicate; `notify_one`/`notify_all` used
  correctly. The declared-last `m_threads` ensures join-before-destruction ordering.
- **`FlowStore`:** all public operations lock a single `mutable std::mutex`. The example
  uses a single global instance.
- **`KvStore`:** singleton with a mutex; `ensure_loaded` is called before the operation
  lock (not nested), and `persist` re-locks after mutation. `incr` is atomic with respect
  to other KvStore operations.
- **`random` block RNG:** static `std::mt19937` guarded by a static mutex.
- **`std::gmtime`** in the `time` block is not thread-safe in general; the code comment
  acknowledges this is "thread-safe-ish for the demo".

---

## 19. Cross-platform notes

- `types.hpp` selects `SOCKET` vs `int` and includes Winsock on Windows.
- `socket.cpp` branches on `NOMOS_IS_WINDOWS` for `WSAStartup`, `setsockopt` argument
  type, `recv`/`send` vs `read`/`write`, and `closesocket` vs `close`.
- `consts::INVALID_SOCKET` matches Winsock's `~0` sentinel.
- CMake links `ws2_32` on Windows.
- No Windows CI job exists despite the badge.

---

## 20. Design patterns and idioms

- **Express-style API:** `app.get/post/...`, `app.use`, `next()` chaining, fluent
  `res.status().header().body().send()`.
- **Type-erased handlers** via `std::function`, with a `if constexpr` adapter
  (`wrap_handler`) that supports both `(req,res)` and `(req,res,next)` signatures.
- **Recursive dispatch lambdas** (`dispatch(dispatch, idx)`) for handler chains,
  middleware, and route traversal.
- **RAII / value semantics:** `Response`, `Request`, jthread pool; `std::expected` for
  socket setup errors.
- **No exceptions policy:** parser and flow code are `noexcept` and return
  `optional`/`bool`/fallback values.
- **Dependency-free subsystems:** custom JSON reader/writer, SHA-256, KV persistence.

---

## 21. Notable quirks, risks, and probable bugs

These are observations from static reading (nothing was executed):

1. **SHA-256 hex encoding (likely bug).** The output loop appears to emit 16 chars per
   32-bit word (128 total) and shifts by 32 at `i == 7`. Expected output is 64 chars.
   Verify against known vectors. (`src/flow.cpp:765-773`)
2. **No path-traversal defense in `Response::file`.** The builder warns about `..`, but
   the C++ server will serve any path passed to `file()` relative to CWD.
   (`src/http.cpp:416-434`)
3. **Middleware cannot truly short-circuit routing.** Even if middleware sends a
   response and skips `next`, the route handler still runs; a second `send()` writes
   again to the socket. (`src/nomos.cpp:85` onward)
4. **Fixed 10-worker pool + blocking I/O + no read timeout** -> easy resource
   exhaustion by slow clients. (`include/nomos.hpp:96`, `src/socket.cpp:70`)
5. **`App::listen` has no shutdown/stop mechanism** and is an infinite loop; a failed
   `engine.listen` returns silently to the caller. (`src/nomos.cpp:7-13`)
6. **Parameterized route precedence is non-deterministic** across different patterns
   because `m_routes` inner map is `unordered_map`. (`src/nomos.cpp:53-62`)
7. **`Response::header` update is case-sensitive**, while request header lookup is
   case-insensitive; setting `content-type` won't replace the default `Content-Type`.
   (`src/http.cpp:384-401`)
8. **`Content-Length` scanning only recognizes two casings** in `read_request`
   (`Content-Length:` / `content-length:`), and relies on short reads to terminate.
   (`src/socket.cpp:102-118`)
9. **Duplicate route-matching logic** exists in `App::match_route` and
   `FlowStore::match_route`; they must be kept in sync manually.
10. **Two divergent frontends** (`builder.html` inline JS vs `builder.js`+`builder.css`),
    with different styling systems and minor behavioral differences.
11. **Runtime CDN dependency** in `builder.html` (Tailwind + Google Fonts) contradicts
    the "no dependencies" marketing.
12. **Stale documentation:** README/TASKS mark already-implemented features as planned.
13. **Response has no "already sent" guard**; handlers that forget `send()` produce an
    empty response (connection just closes).
14. **HEAD is not special-cased**; a HEAD route can emit a body.
15. **`build/` and `.cache/clangd` reference source files that no longer exist** —
    leftover from an earlier architecture; not used by the current build.

---

## 22. API quick reference

### `nomos::App`
| Method | Purpose |
|--------|---------|
| `get/post/put/patch/del/options/head/all(path, handler)` | Register routes (2-arg or 3-arg handlers) |
| `use(middleware)` | Global middleware |
| `use(prefix, middleware)` | Prefix-scoped middleware |
| `setFallback(handler)` | Fallback for unmatched paths |
| `listen(port, callback=nullptr)` | Start blocking accept loop |

### `nomos::http::Request`
| Member | Meaning |
|--------|---------|
| `method`, `path`, `version`, `body`, `headers` | Core request data |
| `query`, `params`, `cookies` | Parsed maps |
| `get_header` / `header_or` | Case-insensitive header access |
| `query_param` / `param` / `cookie` | Fallback-aware map access |

### `nomos::http::Response`
| Method | Purpose |
|--------|---------|
| `status`, `header(s)`, `body`, `json`, `file` | Fluent builders |
| `redirect`, `send_status`, `send` | Terminal senders |

### `nomos::flow`
| Symbol | Purpose |
|--------|---------|
| `FlowStore::save/list/remove/find_match` | Manage flows |
| `FlowStore::load_default/save_default/...` | Persistence |
| `FlowStore::parse_json/parse_many` | Tolerant JSON ingest |
| `FlowStore::to_json` | Serialize for the GUI |
| `FlowExecutor::render_template` | `{{...}}` substitution |
| `FlowExecutor::execute` | Run blocks |
| `FlowExecutor::sha256_hex` | SHA-256 helper |

---

## 23. Glossary

- **Flow** — a JSON-described route (`id`, `method`, `path`, ordered `blocks`) created in
  the visual builder and executed at runtime without recompilation.
- **Block** — one unit of flow logic; **chain** blocks continue, **terminal** blocks send
  a response and stop.
- **Fallback** — `App::setFallback` handler invoked when no static/param route matches;
  the example uses it to run visual flows.
- **Param route** — a path containing `:name` segments; matched values fill
  `req.params`.
- **KV store** — a small persistent `data/kv.json` map backing `counter`, `kvSet`, and
  `kvGet` blocks.

---

*End of document. This overview describes the repository's source as read; no build or
execution was performed.*
