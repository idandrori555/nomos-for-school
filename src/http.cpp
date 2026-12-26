#include "http.hpp"
#include "const.hpp"
#include "socket.hpp"
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <string_view>

namespace nomos::http
{
// ---------------------------------------------------------------------------
// HttpParser
// ---------------------------------------------------------------------------

// Splits the HTTP start line ("GET /path HTTP/1.1") into method, target, and version.
bool HttpParser::parse_start_line(std::string_view line, std::string_view &method, std::string_view &path, std::string_view &version) noexcept
{
  size_t first_space = line.find(' ');
  if (first_space == std::string_view::npos)
    return false;

  size_t second_space = line.find(' ', first_space + 1);
  if (second_space == std::string_view::npos)
    return false;

  method = line.substr(0, first_space);
  path = line.substr(first_space + 1, second_space - (first_space + 1));
  version = line.substr(second_space + 1);

  return !method.empty() && !path.empty() && !version.empty();
}

// Trims leading ASCII spaces from a header value.
std::string_view trim_leading_spaces(std::string_view str) noexcept
{
  while (!str.empty() && str.front() == ' ')
    str.remove_prefix(1);

  return str;
}

// Parses CRLF-delimited "Key: Value" lines into a Headers vector.
Headers HttpParser::parse_headers(std::string_view header_section) noexcept
{
  Headers headers;
  size_t pos = 0;

  while (pos < header_section.size())
  {
    size_t next_line = header_section.find("\r\n", pos);
    std::string_view line = (next_line == std::string_view::npos)
                                ? header_section.substr(pos)
                                : header_section.substr(pos, next_line - pos);

    if (line.empty())
      break;

    size_t colon = line.find(':');
    if (colon != std::string_view::npos)
    {
      std::string_view key = line.substr(0, colon);
      std::string_view value = trim_leading_spaces(line.substr(colon + 1));
      headers.push_back({std::string(key), std::string(value)});
    }

    if (next_line == std::string_view::npos)
      break;

    pos = next_line + 2;
  }

  return headers;
}

// Parses a raw HTTP/1.1 request string into a Request object.
// Returns std::nullopt if the input is empty or the request line is malformed.
std::optional<Request> HttpParser::parse(std::string_view raw_http) noexcept
{
  if (raw_http.empty())
    return std::nullopt;

  // 1. Parse the start line (e.g. "GET /users?a=1 HTTP/1.1").
  size_t first_line_end = raw_http.find("\r\n");
  if (first_line_end == std::string_view::npos)
    return std::nullopt;

  std::string_view start_line = raw_http.substr(0, first_line_end);

  std::string_view method, target, version;
  if (!parse_start_line(start_line, method, target, version))
    return std::nullopt;

  // 2. Separate headers from the body using the blank line ("\r\n\r\n").
  size_t header_end = raw_http.find("\r\n\r\n");
  std::string_view header_section = (header_end == std::string_view::npos) ? raw_http : raw_http.substr(0, header_end);
  std::string_view body = (header_end == std::string_view::npos) ? "" : raw_http.substr(header_end + 4);

  std::string_view remaining_headers = "";
  if (header_end != std::string_view::npos && (first_line_end + 2) < header_end)
    remaining_headers = header_section.substr(first_line_end + 2);

  Headers headers = parse_headers(remaining_headers);

  // 3. Split target into path + URL-decoded query params so "/users?a=b" routes as "/users".
  std::string path;
  std::unordered_map<std::string, std::string> query;

  if (size_t query_pos = target.find('?'); query_pos != std::string_view::npos)
  {
    path = std::string(target.substr(0, query_pos));
    std::string_view query_str = target.substr(query_pos + 1);

    // Strip any URL fragment if a client happens to include one.
    if (size_t fragment_pos = query_str.find('#'); fragment_pos != std::string_view::npos)
      query_str = query_str.substr(0, fragment_pos);

    size_t pos = 0;
    while (pos <= query_str.size())
    {
      size_t amp_pos = query_str.find('&', pos);
      std::string_view pair = (amp_pos == std::string_view::npos) ? query_str.substr(pos) : query_str.substr(pos, amp_pos - pos);

      if (!pair.empty())
      {
        size_t eq_pos = pair.find('=');
        std::string key = url_decode(eq_pos == std::string_view::npos ? pair : pair.substr(0, eq_pos));
        std::string val = (eq_pos == std::string_view::npos) ? "" : url_decode(pair.substr(eq_pos + 1));

        if (!key.empty())
          query.emplace(std::move(key), std::move(val));
      }

      if (amp_pos == std::string_view::npos)
        break;

      pos = amp_pos + 1;
    }
  }
  else
  {
    path = std::string(target);
  }

  if (path.empty())
    path = "/";

  // 4. Parse Cookie header(s): "a=1; b=2" (header name match is case-insensitive).
  std::unordered_map<std::string, std::string> cookies;

  for (const auto &header : headers)
  {
    std::string lower_key;
    lower_key.reserve(header.key.size());
    for (char ch : header.key)
      lower_key.push_back(static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch));

    if (lower_key != "cookie")
      continue;

    std::string_view rest{header.value};
    size_t pos = 0;

    while (pos < rest.size())
    {
      while (pos < rest.size() && (rest[pos] == ' ' || rest[pos] == ';'))
        ++pos;

      size_t end = rest.find(';', pos);
      std::string_view part = (end == std::string_view::npos) ? rest.substr(pos) : rest.substr(pos, end - pos);
      size_t eq_pos = part.find('=');

      if (eq_pos != std::string_view::npos)
      {
        std::string_view cookie_key = part.substr(0, eq_pos);
        std::string_view cookie_val = part.substr(eq_pos + 1);

        while (!cookie_key.empty() && cookie_key.front() == ' ')
          cookie_key.remove_prefix(1);
        while (!cookie_key.empty() && cookie_key.back() == ' ')
          cookie_key.remove_suffix(1);
        while (!cookie_val.empty() && cookie_val.front() == ' ')
          cookie_val.remove_prefix(1);
        while (!cookie_val.empty() && cookie_val.back() == ' ')
          cookie_val.remove_suffix(1);

        if (!cookie_key.empty())
          cookies.emplace(std::string(cookie_key), url_decode(cookie_val));
      }

      if (end == std::string_view::npos)
        break;

      pos = end + 1;
    }
  }

  return Request{std::string(method), std::move(path), std::string(version), std::string(body), headers, std::move(query),
                 std::move(cookies)};
}

// Decodes URL-encoded strings: '+' becomes ' ' and '%XX' becomes the byte value.
std::string HttpParser::url_decode(std::string_view encoded) noexcept
{
  std::string out;
  out.reserve(encoded.size());

  for (size_t i = 0; i < encoded.size(); ++i)
  {
    char c = encoded[i];

    if (c == '+')
    {
      out.push_back(' ');
    }
    else if (c == '%' && i + 2 < encoded.size())
    {
      auto hex_value = [](char ch) -> int
      {
        if (ch >= '0' && ch <= '9')
          return ch - '0';
        if (ch >= 'a' && ch <= 'f')
          return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F')
          return ch - 'A' + 10;
        return -1;
      };

      int hi = hex_value(encoded[i + 1]);
      int lo = hex_value(encoded[i + 2]);
      if (hi >= 0 && lo >= 0)
      {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }

      out.push_back(c);
    }
    else
    {
      out.push_back(c);
    }
  }

  return out;
}

// ---------------------------------------------------------------------------
// Request accessors
// ---------------------------------------------------------------------------

namespace
{
bool header_name_eq(std::string_view a, std::string_view b) noexcept
{
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
  {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z')
      ca = static_cast<char>(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z')
      cb = static_cast<char>(cb + ('a' - 'A'));
    if (ca != cb)
      return false;
  }
  return true;
}
} // namespace

std::optional<std::string> Request::get_header(std::string_view name) const noexcept
{
  for (const auto &h : headers)
  {
    if (header_name_eq(h.key, name))
      return h.value;
  }
  return std::nullopt;
}

std::string Request::header_or(std::string_view name, std::string_view fallback) const noexcept
{
  if (auto v = get_header(name))
    return *v;
  return std::string(fallback);
}

std::string Request::query_param(std::string_view name, std::string_view fallback) const noexcept
{
  auto it = query.find(std::string(name));
  if (it != query.end())
    return it->second;
  return std::string(fallback);
}

std::string Request::param(std::string_view name, std::string_view fallback) const noexcept
{
  auto it = params.find(std::string(name));
  if (it != params.end())
    return it->second;
  return std::string(fallback);
}

std::string Request::cookie(std::string_view name, std::string_view fallback) const noexcept
{
  auto it = cookies.find(std::string(name));
  if (it != cookies.end())
    return it->second;
  return std::string(fallback);
}

// ---------------------------------------------------------------------------
// Response builder
// ---------------------------------------------------------------------------

Response::Response(types::socket_t client_fd, void *ssl) noexcept
    : m_client_fd(client_fd), m_ssl(ssl), m_status(consts::HTTP_STATUS_OK)
{
  // Default headers
  m_headers.push_back({"Server", "Nomos"});
  m_headers.push_back({"Content-Type", "text/html"});
  m_headers.push_back({"Connection", "close"});
}

std::string Response::get_headers_str(const types::Headers &headers) noexcept
{
  std::string result;

  for (const auto &header : headers)
    result += std::format("{}: {}\r\n", header.key, header.value);

  return result;
}

std::string Response::get_status_line(types::status_t status) noexcept
{
  switch (status)
  {
  case consts::HTTP_STATUS_OK:
    return "HTTP/1.1 200 OK";

  case consts::HTTP_STATUS_CREATED:
    return "HTTP/1.1 201 Created";

  case consts::HTTP_STATUS_NO_CONTENT:
    return "HTTP/1.1 204 No Content";

  case consts::HTTP_STATUS_MOVED_PERMANENTLY:
    return "HTTP/1.1 301 Moved Permanently";

  case consts::HTTP_STATUS_FOUND:
    return "HTTP/1.1 302 Found";

  case consts::HTTP_STATUS_BAD_REQUEST:
    return "HTTP/1.1 400 Bad Request";

  case consts::HTTP_STATUS_UNAUTHORIZED:
    return "HTTP/1.1 401 Unauthorized";

  case consts::HTTP_STATUS_FORBIDDEN:
    return "HTTP/1.1 403 Forbidden";

  case consts::HTTP_STATUS_NOT_FOUND:
    return "HTTP/1.1 404 Not Found";

  case consts::HTTP_STATUS_METHOD_NOT_ALLOWED:
    return "HTTP/1.1 405 Method Not Allowed";

  case consts::HTTP_STATUS_TOO_MANY_REQUESTS:
    return "HTTP/1.1 429 Too Many Requests";

  case consts::HTTP_STATUS_INTERNAL_SERVER_ERROR:
    return "HTTP/1.1 500 Internal Server Error";

  default:
    return std::format("HTTP/1.1 {} Error", status);
  }
}

std::string_view Response::get_content_type(std::string_view file_path) noexcept
{
  constexpr std::string_view DEFAULT_CONTENT_TYPE = "text/html";

  if (file_path.ends_with(".css"))
    return "text/css";

  else if (file_path.ends_with(".js"))
    return "application/javascript";

  else if (file_path.ends_with(".json"))
    return "application/json";

  else if (file_path.ends_with(".png"))
    return "image/png";

  else if (file_path.ends_with(".jpg") || file_path.ends_with(".jpeg"))
    return "image/jpeg";

  else if (file_path.ends_with(".svg"))
    return "image/svg+xml";

  else if (file_path.ends_with(".ico"))
    return "image/x-icon";

  else if (file_path.ends_with(".txt"))
    return "text/plain";

  else if (file_path.ends_with(".html") || file_path.ends_with(".htm"))
    return "text/html";
  else
    return DEFAULT_CONTENT_TYPE;
}

Response &Response::status(types::status_t status) noexcept
{
  m_status = status;
  return *this;
}

Response &Response::headers(const types::Headers &headers) noexcept
{
  for (const auto &header : headers)
    m_headers.push_back(header);

  return *this;
}

Response &Response::header(const std::string &key, const std::string &value) noexcept
{
  if (key.empty())
    return *this;

  for (auto &header : m_headers)
  {
    if (header.key == key)
    {
      // Update existing header
      header.value = value;
      return *this;
    }
  }

  m_headers.push_back({key, value});
  return *this;
}

Response &Response::body(std::string body) noexcept
{
  m_body = std::move(body);
  return *this;
}

Response &Response::json(std::string_view json_body) noexcept
{
  header("Content-Type", "application/json");
  m_body = std::string(json_body);
  return *this;
}

Response &Response::file(std::string_view file_path) noexcept
{
  // Reject path traversal segments ("..") to avoid exposing files outside the target folder.
  std::filesystem::path fs_path{file_path};
  for (const auto &part : fs_path)
  {
    if (part == "..")
    {
      m_status = consts::HTTP_STATUS_FORBIDDEN;
      m_body = "Forbidden";
      return *this;
    }
  }

  // Set correct content type
  header("Content-Type", std::string{get_content_type(file_path)});

  // NOTE: string_view may not be null-terminated, so materialize it first.
  std::string path{file_path};
  std::ifstream file{path, std::ios::binary};
  if (!file.is_open() || !file.good())
  {
    std::cerr << "Error opening file: " << path << std::endl;
    m_status = consts::HTTP_STATUS_NOT_FOUND;
    m_body = "Not Found!";
    return *this;
  }

  m_body = std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  return *this;
}

void Response::redirect(std::string_view url, types::status_t status) noexcept
{
  if (status != consts::HTTP_STATUS_MOVED_PERMANENTLY && status != consts::HTTP_STATUS_FOUND)
    status = consts::HTTP_STATUS_FOUND;
  m_status = status;
  header("Location", std::string(url));
  send();
}

void Response::send_status(types::status_t status) noexcept
{
  m_status = status;
  // Minimal status-text body (express' res.sendStatus equivalent).
  switch (status)
  {
  case consts::HTTP_STATUS_OK:
    send("OK");
    break;
  case consts::HTTP_STATUS_CREATED:
    send("Created");
    break;
  case consts::HTTP_STATUS_NO_CONTENT:
    send("");
    break;
  case consts::HTTP_STATUS_BAD_REQUEST:
    send("Bad Request");
    break;
  case consts::HTTP_STATUS_NOT_FOUND:
    send("Not Found");
    break;
  default:
    send("Internal Server Error");
    break;
  }
}

void Response::send(std::string_view response) const noexcept
{
  if (m_sent)
    return;

  std::string_view real_body;
  if (!response.empty())
    real_body = response;
  else
    real_body = m_body;

  std::string full_response = std::format(
      "{}\r\n"                 // Status line here
      "Content-Length: {}\r\n" // Content-Length here
      "{}\r\n"                 // Rest of the headers here
      "{}",                    // Body here
      get_status_line(m_status),
      real_body.size(),
      get_headers_str(m_headers),
      real_body);

  m_sent = true;
  internal::SocketEngine::send_response(m_client_fd, full_response, m_ssl);
};
}; // namespace nomos::http
