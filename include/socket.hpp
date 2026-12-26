#pragma once

#include "const.hpp"
#include <expected>
#include <string>
#include <string_view>

namespace nomos::internal
{
using namespace nomos::types;

enum class SocketError
{
  CreateFailed,
  BindFailed,
  ListenFailed,
  TlsInitFailed,
};

struct SocketEngine
{
  socket_t server_fd{consts::INVALID_SOCKET};
  void *ssl_ctx{nullptr}; // Opaque SSL_CTX* when NOMOS_ENABLE_TLS is enabled

  SocketEngine() noexcept = default;
  ~SocketEngine() noexcept;

  SocketEngine(const SocketEngine &) = delete;
  SocketEngine &operator=(const SocketEngine &) = delete;

  // Initialize TLS context with PEM certificate chain and private key.
  std::expected<void, SocketError> init_tls(std::string_view cert_file, std::string_view key_file) noexcept;

  // init bind and listen
  std::expected<void, SocketError> listen(port_t port) noexcept;

  // accept connection
  socket_t accept_connection(void) noexcept;

  // Perform TLS handshake on an accepted socket (returns opaque SSL*, or nullptr on failure).
  static void *accept_tls(void *ssl_ctx, socket_t client_fd) noexcept;

  // read request
  static std::string read_request(socket_t client_fd, void *ssl = nullptr);

  // send response
  static void send_response(socket_t client_fd, std::string_view response, void *ssl = nullptr);

  // close socket
  static void close_connection(socket_t fd, void *ssl = nullptr);
};

}; // namespace nomos::internal
