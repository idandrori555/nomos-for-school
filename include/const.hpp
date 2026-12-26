#pragma once

#include "types.hpp"
#include <string_view>

namespace nomos::consts
{
constexpr std::string_view HTTP_END = "\r\n";
constexpr std::string_view HTTP_METHOD_GET = "GET";
constexpr std::string_view HTTP_METHOD_POST = "POST";
constexpr std::string_view HTTP_METHOD_PUT = "PUT";
constexpr std::string_view HTTP_METHOD_PATCH = "PATCH";
constexpr std::string_view HTTP_METHOD_DELETE = "DELETE";
constexpr std::string_view HTTP_METHOD_OPTIONS = "OPTIONS";
constexpr std::string_view HTTP_METHOD_HEAD = "HEAD";
constexpr std::string_view HTTP_METHOD_ALL = "ALL";

constexpr types::status_t HTTP_STATUS_OK = 200;
constexpr types::status_t HTTP_STATUS_CREATED = 201;
constexpr types::status_t HTTP_STATUS_NO_CONTENT = 204;
constexpr types::status_t HTTP_STATUS_MOVED_PERMANENTLY = 301;
constexpr types::status_t HTTP_STATUS_FOUND = 302;
constexpr types::status_t HTTP_STATUS_BAD_REQUEST = 400;
constexpr types::status_t HTTP_STATUS_UNAUTHORIZED = 401;
constexpr types::status_t HTTP_STATUS_FORBIDDEN = 403;
constexpr types::status_t HTTP_STATUS_NOT_FOUND = 404;
constexpr types::status_t HTTP_STATUS_METHOD_NOT_ALLOWED = 405;
constexpr types::status_t HTTP_STATUS_TOO_MANY_REQUESTS = 429;
constexpr types::status_t HTTP_STATUS_INTERNAL_SERVER_ERROR = 500;

constexpr int MAX_CHUNK_SIZE = 4096;
constexpr int MAX_THREADS = 10;

constexpr const types::port_t INVALID_PORT = 0;

#ifdef NOMOS_IS_WINDOWS
// Winsock's INVALID_SOCKET is ~0, not -1.
constexpr const types::socket_t INVALID_SOCKET = static_cast<types::socket_t>(~0u);
#else
constexpr const types::socket_t INVALID_SOCKET = -1;
#endif

auto constexpr NomosEmptyLambda = [](void)
{
};
} // namespace nomos::consts
