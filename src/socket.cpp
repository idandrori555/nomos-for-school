#include "socket.hpp"

#ifdef NOMOS_IS_WINDOWS
#include <winsock2.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifdef NOMOS_ENABLE_TLS
#include <openssl/err.h>
#include <openssl/ssl.h>
#endif

#include <array>

namespace nomos::internal
{
// ---------------------------------------------------------------------------
// TLS lifecycle (OpenSSL when NOMOS_ENABLE_TLS is enabled)
// ---------------------------------------------------------------------------

SocketEngine::~SocketEngine() noexcept
{
#ifdef NOMOS_ENABLE_TLS
  if (ssl_ctx != nullptr)
  {
    SSL_CTX_free(static_cast<SSL_CTX *>(ssl_ctx));
    ssl_ctx = nullptr;
  }
#endif
}

std::expected<void, SocketError> SocketEngine::init_tls(std::string_view cert_file, std::string_view key_file) noexcept
{
#ifdef NOMOS_ENABLE_TLS
  if (ssl_ctx != nullptr)
  {
    SSL_CTX_free(static_cast<SSL_CTX *>(ssl_ctx));
    ssl_ctx = nullptr;
  }

  SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
  if (ctx == nullptr)
    return std::unexpected(SocketError::TlsInitFailed);

  std::string cert_path{cert_file};
  std::string key_path{key_file};

  if (SSL_CTX_use_certificate_chain_file(ctx, cert_path.c_str()) <= 0 ||
      SSL_CTX_use_PrivateKey_file(ctx, key_path.c_str(), SSL_FILETYPE_PEM) <= 0 ||
      SSL_CTX_check_private_key(ctx) != 1)
  {
    SSL_CTX_free(ctx);
    return std::unexpected(SocketError::TlsInitFailed);
  }

  ssl_ctx = ctx;
  return {};
#else
  (void)cert_file;
  (void)key_file;
  return std::unexpected(SocketError::TlsInitFailed);
#endif
}

// ---------------------------------------------------------------------------
// Socket setup & accept
// ---------------------------------------------------------------------------

// init bind and listen
std::expected<void, SocketError> SocketEngine::listen(port_t port) noexcept
{
#ifdef NOMOS_IS_WINDOWS
  WSADATA wsa_data;
  if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0)
  {
    return std::unexpected(SocketError::CreateFailed);
  }
#endif
  server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd == consts::INVALID_SOCKET)
    return std::unexpected(SocketError::CreateFailed);

  int opt = 1;
#ifdef NOMOS_IS_WINDOWS
  if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&opt), sizeof(opt)) < 0)
#else
  if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
#endif
  {
    close_connection(server_fd);
    return std::unexpected(SocketError::BindFailed); // Or create a specific error type
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(port);

  if (bind(server_fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0)
  {
    close_connection(server_fd);
    return std::unexpected(SocketError::BindFailed);
  }

  if (::listen(server_fd, SOMAXCONN) < 0)
    return std::unexpected(SocketError::ListenFailed);

  return {};
};

// accept connection
socket_t SocketEngine::accept_connection(void) noexcept
{
  sockaddr_in client_addr{};
#ifdef NOMOS_IS_WINDOWS
  int client_addr_len = sizeof(client_addr);
#else
  socklen_t client_addr_len = sizeof(client_addr);
#endif
  return accept(server_fd, reinterpret_cast<struct sockaddr *>(&client_addr), &client_addr_len);
};

// ---------------------------------------------------------------------------
// Per-connection I/O (branches on ssl != nullptr for TLS vs plain TCP)
// ---------------------------------------------------------------------------

// Perform TLS handshake on an accepted socket.
void *SocketEngine::accept_tls(void *ssl_ctx, socket_t client_fd) noexcept
{
#ifdef NOMOS_ENABLE_TLS
  if (ssl_ctx == nullptr || client_fd == consts::INVALID_SOCKET)
    return nullptr;

  SSL *ssl = SSL_new(static_cast<SSL_CTX *>(ssl_ctx));
  if (ssl == nullptr)
    return nullptr;

  if (SSL_set_fd(ssl, static_cast<int>(client_fd)) != 1 || SSL_accept(ssl) <= 0)
  {
    SSL_free(ssl);
    return nullptr;
  }

  return ssl;
#else
  (void)ssl_ctx;
  (void)client_fd;
  return nullptr;
#endif
}

// read request
std::string SocketEngine::read_request(socket_t client_fd, void *ssl)
{
  std::string out;
  out.reserve(consts::MAX_CHUNK_SIZE);
  std::array<char, consts::MAX_CHUNK_SIZE> buffer{};

  // Read at least one chunk, then keep draining while the peer filled our
  // buffer (truncated bodies otherwise). Caps total size to avoid OOM.
  constexpr size_t MAX_REQUEST_BYTES = 1 << 20; // 1 MiB
  while (out.size() < MAX_REQUEST_BYTES)
  {
    long bytes_read = 0;
#ifdef NOMOS_ENABLE_TLS
    if (ssl != nullptr)
      bytes_read = SSL_read(static_cast<SSL *>(ssl), buffer.data(), static_cast<int>(buffer.size() - 1));
    else
#endif
    {
#ifdef NOMOS_IS_WINDOWS
      bytes_read = recv(client_fd, buffer.data(), static_cast<int>(buffer.size() - 1), 0);
#else
      bytes_read = read(client_fd, buffer.data(), buffer.size() - 1);
#endif
    }
    if (bytes_read <= 0)
      break;

    out.append(buffer.data(), static_cast<size_t>(bytes_read));

    // Short read => peer (likely) has no more data ready right now.
    // For TLS, also drain any bytes already buffered inside OpenSSL.
    bool tls_pending = false;
#ifdef NOMOS_ENABLE_TLS
    if (ssl != nullptr)
      tls_pending = SSL_pending(static_cast<SSL *>(ssl)) > 0;
#endif
    if (static_cast<size_t>(bytes_read) < buffer.size() - 1 && !tls_pending)
      break;

    // Full chunk: check if we already have the full request (headers +
    // Content-Length body). If yes, stop instead of blocking on more reads.
    size_t header_end = out.find("\r\n\r\n");
    if (header_end != std::string::npos)
    {
      size_t body_len = out.size() - (header_end + 4);
      size_t content_len = 0;
      size_t cl_pos = out.find("Content-Length:");
      if (cl_pos == std::string::npos)
        cl_pos = out.find("content-length:");
      if (cl_pos != std::string::npos && cl_pos < header_end)
      {
        try
        {
          size_t value_start = out.find(':', cl_pos) + 1;
          content_len = static_cast<size_t>(std::stoul(out.substr(value_start, header_end - value_start)));
        }
        catch (...)
        {
          content_len = 0;
        }
      }
      if (body_len >= content_len)
        break;
    }
  }

  return out;
};

// send response
void SocketEngine::send_response(socket_t client_fd, std::string_view response, void *ssl)
{
  size_t total_sent = 0;
  while (total_sent < response.size())
  {
    long sent = 0;
#ifdef NOMOS_ENABLE_TLS
    if (ssl != nullptr)
      sent = SSL_write(static_cast<SSL *>(ssl), response.data() + total_sent, static_cast<int>(response.size() - total_sent));
    else
#endif
    {
#ifdef NOMOS_IS_WINDOWS
      sent = send(client_fd, response.data() + total_sent, static_cast<int>(response.size() - total_sent), 0);
#else
      sent = write(client_fd, response.data() + total_sent, response.size() - total_sent);
#endif
    }
    if (sent <= 0)
      break; // Handle connection closed or error

    total_sent += static_cast<size_t>(sent);
  }
}

// close socket
void SocketEngine::close_connection(socket_t fd, void *ssl)
{
#ifdef NOMOS_ENABLE_TLS
  if (ssl != nullptr)
  {
    SSL *ssl_ptr = static_cast<SSL *>(ssl);
    SSL_shutdown(ssl_ptr);
    SSL_free(ssl_ptr);
  }
#else
  (void)ssl;
#endif
  if (fd != consts::INVALID_SOCKET)
  {
#ifdef NOMOS_IS_WINDOWS
    closesocket(fd);
#else
    close(fd);
#endif
  }
}
}; // namespace nomos::internal
