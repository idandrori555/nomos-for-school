#include "socket.hpp"

#ifdef NOMOS_IS_WINDOWS
#include <winsock2.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <array>

namespace nomos::internal
{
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

// read request
std::string SocketEngine::read_request(socket_t client_fd)
{
  std::string out;
  out.reserve(consts::MAX_CHUNK_SIZE);
  std::array<char, consts::MAX_CHUNK_SIZE> buffer{};

  // Read at least one chunk, then keep draining while the peer filled our
  // buffer (truncated bodies otherwise). Caps total size to avoid OOM.
  constexpr size_t MAX_REQUEST_BYTES = 1 << 20; // 1 MiB
  while (out.size() < MAX_REQUEST_BYTES)
  {
#ifdef NOMOS_IS_WINDOWS
    long bytes_read = recv(client_fd, buffer.data(), static_cast<int>(buffer.size() - 1), 0);
#else
    long bytes_read = read(client_fd, buffer.data(), buffer.size() - 1);
#endif
    if (bytes_read <= 0)
      break;

    out.append(buffer.data(), static_cast<size_t>(bytes_read));

    // Short read => peer (likely) has no more data ready right now.
    if (static_cast<size_t>(bytes_read) < buffer.size() - 1)
      break;

    // Full chunk: check if we already have the full request (headers +
    // Content-Length body). If yes, stop instead of blocking on more reads.
    size_t header_end = out.find("\r\n\r\n");
    if (header_end != std::string::npos)
    {
      size_t body_len = out.size() - (header_end + 4);
      size_t content_len = 0;
      size_t cl = out.find("Content-Length:");
      if (cl == std::string::npos)
        cl = out.find("content-length:");
      if (cl != std::string::npos && cl < header_end)
      {
        try
        {
          size_t vstart = out.find(':', cl) + 1;
          content_len = static_cast<size_t>(std::stoul(out.substr(vstart, header_end - vstart)));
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
void SocketEngine::send_response(socket_t client_fd, std::string_view response)
{
  size_t total_sent = 0;
  while (total_sent < response.size())
  {
#ifdef NOMOS_IS_WINDOWS
    int sent = send(client_fd, response.data() + total_sent, static_cast<int>(response.size() - total_sent), 0);
#else
    ssize_t sent = write(client_fd, response.data() + total_sent, response.size() - total_sent);
#endif
    if (sent <= 0)
      break; // Handle connection closed or error

    total_sent += sent;
  }
}

// close socket
void SocketEngine::close_connection(socket_t fd)
{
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
