#pragma once

#include "types.hpp"
#include <string>
#include <string_view>

namespace nomos::http
{
class Response
{
private:
  types::socket_t m_client_fd;
  void *m_ssl{nullptr}; // Opaque SSL* when serving HTTPS
  types::status_t m_status;
  mutable bool m_sent{false};
  std::string m_body;
  types::Headers m_headers;

  static std::string get_status_line(types::status_t status) noexcept;
  static std::string get_headers_str(const types::Headers &headers) noexcept;
  static std::string_view get_content_type(std::string_view file_path) noexcept;

public:
  Response(types::socket_t client_fd, void *ssl = nullptr) noexcept;
  ~Response() noexcept = default;

  Response &status(types::status_t status) noexcept;
  Response &headers(const types::Headers &headers) noexcept;
  Response &header(const std::string &key, const std::string &value) noexcept;
  Response &body(std::string body) noexcept;
  Response &json(std::string_view json_body) noexcept;
  Response &file(std::string_view file_path) noexcept;
  void redirect(std::string_view url, types::status_t status = 302) noexcept;
  void send_status(types::status_t status) noexcept;
  void send(std::string_view response = "") const noexcept;
  bool is_sent() const noexcept { return m_sent; }
};
} // namespace nomos::http
