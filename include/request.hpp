#pragma once

#include "types.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace nomos::http
{
using namespace nomos::types;
class Request
{

public:
  std::string method;
  std::string path;
  std::string version;
  std::string body;
  Headers headers;

  // Parsed `?a=b&c=d` query string (URL-decoded).
  std::unordered_map<std::string, std::string> query;
  // Route parameters filled by App when matching e.g. "/users/:id".
  std::unordered_map<std::string, std::string> params;
  // Parsed `Cookie` header(s).
  std::unordered_map<std::string, std::string> cookies;

  Request(std::string method, std::string path, std::string version, std::string body, Headers headers,
          std::unordered_map<std::string, std::string> query = {},
          std::unordered_map<std::string, std::string> cookies = {}) noexcept
      : method(std::move(method)), path(std::move(path)), version(std::move(version)), body(std::move(body)), headers(std::move(headers)),
        query(std::move(query)), cookies(std::move(cookies))
  {
  }

  // Case-insensitive header lookup (HTTP header names are case-insensitive).
  std::optional<std::string> get_header(std::string_view name) const noexcept;
  std::string header_or(std::string_view name, std::string_view fallback = "") const noexcept;
  std::string query_param(std::string_view name, std::string_view fallback = "") const noexcept;
  std::string param(std::string_view name, std::string_view fallback = "") const noexcept;
  std::string cookie(std::string_view name, std::string_view fallback = "") const noexcept;
};
} // namespace nomos::http
