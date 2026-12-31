#include <filesystem>
#include "live/live.h"
#include "studio.h"
#include "agent.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <chrono>
#include <cstddef>
#include <exception>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>  // IWYU pragma: keep
#if defined(__MINGW32__) && __has_include(<psdk_inc/_socket_types.h>) && __has_include(<psdk_inc/_wsadata.h>) && __has_include(<psdk_inc/_ip_types.h>)
#include <psdk_inc/_socket_types.h>
#include <minwindef.h>
#include <winerror.h>
#include <psdk_inc/_wsadata.h>
#include <psdk_inc/_ip_types.h>
#include <inaddr.h>
#endif
#else
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace scadagent::studio {
namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalid_socket = INVALID_SOCKET;
using SocketLength = int;
void close_socket(Socket socket)
{
  closesocket(socket);
}
#else
using Socket = int;
constexpr Socket invalid_socket = -1;
using SocketLength = socklen_t;
void close_socket(Socket socket)
{
  close(socket);
}
#endif

constexpr std::size_t max_header_bytes = 16uz * 1024;
constexpr std::size_t max_body_bytes = 1024uz * 1024;
constexpr std::size_t max_response_bytes = 16uz * 1024 * 1024;
constexpr auto client_timeout = std::chrono::seconds(10);

struct HttpError : std::runtime_error {
  int status;
  HttpError(int code, const std::string& message) : std::runtime_error(message), status(code) {}
};

struct Request {
  std::string method;
  std::string target;
  std::map<std::string, std::string> headers;
  std::string body;
};

std::string lowercase(std::string value)
{
  for (char& character : value) {
    if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
  }
  return value;
}

std::string trim(const std::string& value)
{
  const auto first = value.find_first_not_of(" \t");
  if (first == std::string::npos) return {};
  const auto last = value.find_last_not_of(" \t");
  return value.substr(first, last - first + 1);
}

std::string random_token()
{
  std::random_device source;
  constexpr char hex[] = "0123456789abcdef";
  std::string result;
  result.reserve(64);
  for (int i = 0; i < 32; ++i) {
    const auto value = static_cast<unsigned>(source()) & 0xffU;
    result.push_back(hex[value >> 4U]);
    result.push_back(hex[value & 0x0fU]);
  }
  return result;
}

void set_client_timeouts(Socket socket)
{
#ifdef _WIN32
  const DWORD timeout_ms = 1000;
  if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout_ms),
                 sizeof(timeout_ms)) == SOCKET_ERROR ||
      setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&timeout_ms),
                 sizeof(timeout_ms)) == SOCKET_ERROR) {
    throw std::runtime_error("failed to configure client socket timeout");
  }
#else
  const timeval timeout{1, 0};
  if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
      setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0) {
    throw std::runtime_error("failed to configure client socket timeout");
  }
#ifdef SO_NOSIGPIPE
  const int no_sigpipe = 1;
  if (setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe)) < 0) {
    throw std::runtime_error("failed to disable SIGPIPE for client socket");
  }
#endif
#endif
}

bool timed_out_error()
{
#ifdef _WIN32
  const int error = WSAGetLastError();
  return error == WSAETIMEDOUT || error == WSAEWOULDBLOCK || error == WSAEINTR;
#else
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

std::ptrdiff_t receive_bytes(Socket socket, char *data, std::size_t capacity)
{
#ifdef _WIN32
  const int size = static_cast<int>(std::min<std::size_t>(capacity, static_cast<std::size_t>(INT_MAX)));
  return recv(socket, data, size, 0);
#else
  return recv(socket, data, capacity, 0);
#endif
}

void send_all(Socket socket, std::string_view data, std::chrono::steady_clock::time_point deadline)
{
  std::size_t offset = 0;
  while (offset < data.size()) {
    if (std::chrono::steady_clock::now() >= deadline) throw HttpError(408, "client write timeout");
#ifdef _WIN32
    const int size = static_cast<int>(std::min<std::size_t>(data.size() - offset, INT_MAX));
    const int sent = send(socket, data.data() + offset, size, 0);
#else
#ifdef MSG_NOSIGNAL
    const ssize_t sent = send(socket, data.data() + offset, data.size() - offset, MSG_NOSIGNAL);
#else
    const ssize_t sent = send(socket, data.data() + offset, data.size() - offset, 0);
#endif
#endif
    if (sent > 0) {
      offset += static_cast<std::size_t>(sent);
    } else if (sent < 0 && timed_out_error()) {
      continue;
    } else {
      throw HttpError(408, "client disconnected while writing response");
    }
  }
}

Request read_request(Socket socket)
{
  set_client_timeouts(socket);
  const auto deadline = std::chrono::steady_clock::now() + client_timeout;
  std::string wire;
  wire.reserve(4096);
  std::array<char, 4096> buffer{};
  std::size_t header_end = std::string::npos;
  while ((header_end = wire.find("\r\n\r\n")) == std::string::npos) {
    if (wire.size() >= max_header_bytes) throw HttpError(413, "request headers are too large");
    if (std::chrono::steady_clock::now() >= deadline) throw HttpError(408, "client read timeout");
    const auto received = receive_bytes(socket, buffer.data(), buffer.size());
    if (received == 0) throw HttpError(400, "client closed before completing headers");
    if (received < 0) {
      if (timed_out_error()) continue;
      throw HttpError(400, "failed to read request headers");
    }
    wire.append(buffer.data(), static_cast<std::size_t>(received));
  }
  if (header_end > max_header_bytes) throw HttpError(413, "request headers are too large");

  const std::string_view header_block(wire.data(), header_end + 2);
  const std::size_t first_end = header_block.find("\r\n");
  if (first_end == std::string_view::npos) throw HttpError(400, "invalid request line");
  const std::string_view request_line = header_block.substr(0, first_end);
  const std::size_t first_space = request_line.find(' ');
  const std::size_t second_space = first_space == std::string_view::npos
                                     ? std::string_view::npos
                                     : request_line.find(' ', first_space + 1);
  if (first_space == std::string_view::npos || second_space == std::string_view::npos ||
      request_line.find(' ', second_space + 1) != std::string_view::npos ||
      request_line.substr(second_space + 1) != "HTTP/1.1") {
    throw HttpError(400, "invalid HTTP/1.1 request line");
  }

  Request request;
  request.method = std::string(request_line.substr(0, first_space));
  request.target = std::string(request_line.substr(first_space + 1, second_space - first_space - 1));
  std::size_t line_start = first_end + 2;
  while (line_start < header_end) {
    const std::size_t line_end = header_block.find("\r\n", line_start);
    if (line_end == std::string_view::npos || line_end == line_start) {
      throw HttpError(400, "malformed request header");
    }
    const std::string_view line = header_block.substr(line_start, line_end - line_start);
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) throw HttpError(400, "malformed request header");
    std::string name = lowercase(std::string(line.substr(0, colon)));
    for (const unsigned char c : name) {
      const bool token =
        (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        std::string_view("!#$%&'*+-.^_`|~").find(static_cast<char>(c)) != std::string_view::npos;
      if (!token) throw HttpError(400, "invalid request header name");
    }
    std::string value = trim(std::string(line.substr(colon + 1)));
    for (const unsigned char c : value) {
      if ((c < 0x20 && c != '\t') || c == 0x7f) throw HttpError(400, "invalid request header value");
    }
    if (!request.headers.emplace(std::move(name), std::move(value)).second) {
      throw HttpError(400, "duplicate request headers are not allowed");
    }
    line_start = line_end + 2;
  }

  const std::size_t body_start = header_end + 4;
  request.body = wire.substr(body_start);
  return request;
}

std::size_t content_length(const Request& request)
{
  const auto found = request.headers.find("content-length");
  if (found == request.headers.end()) throw HttpError(400, "Content-Length is required");
  std::size_t length = 0;
  const char *begin = found->second.data();
  const char *end = begin + found->second.size();
  const auto parsed = std::from_chars(begin, end, length);
  if (parsed.ec != std::errc{} || parsed.ptr != end) throw HttpError(400, "invalid Content-Length");
  if (length > max_body_bytes) throw HttpError(413, "JSON request exceeds 1 MiB");
  return length;
}

void read_body(Socket socket, Request& request, std::size_t expected,
               std::chrono::steady_clock::time_point deadline)
{
  if (request.body.size() > expected) throw HttpError(400, "unexpected bytes after request body");
  std::array<char, 8192> buffer{};
  while (request.body.size() < expected) {
    if (std::chrono::steady_clock::now() >= deadline) throw HttpError(408, "client body timeout");
    const auto received = receive_bytes(socket, buffer.data(), buffer.size());
    if (received == 0) throw HttpError(400, "client closed before completing request body");
    if (received < 0) {
      if (timed_out_error()) continue;
      throw HttpError(400, "failed to read request body");
    }
    const auto amount = static_cast<std::size_t>(received);
    if (request.body.size() + amount > expected)
      throw HttpError(400, "unexpected bytes after request body");
    request.body.append(buffer.data(), amount);
  }
}

void check_json_depth(std::string_view text)
{
  bool in_string = false;
  bool escaped = false;
  std::size_t depth = 0;
  for (const char character : text) {
    if (in_string) {
      if (escaped) escaped = false;
      else if (character == '\\') escaped = true;
      else if (character == '"') in_string = false;
      continue;
    }
    if (character == '"') in_string = true;
    else if (character == '{' || character == '[') {
      if (++depth > 64) throw HttpError(400, "JSON nesting exceeds depth 64");
    } else if (character == '}' || character == ']') {
      if (depth != 0) --depth;
    }
  }
}

void require_allowed_headers(const Request& request, bool api)
{
  static const std::set<std::string> page_headers{"accept",
                                                  "accept-encoding",
                                                  "accept-language",
                                                  "cache-control",
                                                  "connection",
                                                  "host",
                                                  "origin",
                                                  "priority",
                                                  "pragma",
                                                  "sec-ch-ua",
                                                  "sec-ch-ua-mobile",
                                                  "sec-ch-ua-platform",
                                                  "sec-fetch-dest",
                                                  "sec-fetch-mode",
                                                  "sec-fetch-site",
                                                  "sec-fetch-user",
                                                  "upgrade-insecure-requests",
                                                  "user-agent"};
  static const std::set<std::string> api_headers{
    "accept",           "accept-encoding",    "accept-language", "cache-control",
    "connection",       "content-length",     "content-type",    "host",
    "origin",           "priority",           "pragma",          "sec-ch-ua",
    "sec-ch-ua-mobile", "sec-ch-ua-platform", "sec-fetch-dest",  "sec-fetch-mode",
    "sec-fetch-site",   "user-agent",         "x-studio-token"};
  const auto& allowed = api ? api_headers : page_headers;
  for (const auto& [name, value] : request.headers) {
    (void)value;
    if (!allowed.contains(name)) throw HttpError(400, "unsupported request header: " + name);
  }
}

std::string_view reason_phrase(int status)
{
  switch (status) {
  case 200: return "OK";
  case 400: return "Bad Request";
  case 401: return "Unauthorized";
  case 404: return "Not Found";
  case 405: return "Method Not Allowed";
  case 408: return "Request Timeout";
  case 413: return "Content Too Large";
  case 415: return "Unsupported Media Type";
  case 500: return "Internal Server Error";
  default:  return "Error";
  }
}

void send_response(Socket socket, int status, std::string_view content_type, std::string_view body)
{
  if (body.size() > max_response_bytes) {
    status = 500;
    content_type = "application/json; charset=utf-8";
    body = R"({"error":"response exceeded 16 MiB"})";
  }
  std::string headers = "HTTP/1.1 " + std::to_string(status) + " ";
  headers.append(reason_phrase(status)).append("\r\n");
  headers += "Content-Type: ";
  headers += content_type;
  headers += "\r\nContent-Length: ";
  headers += std::to_string(body.size());
  headers += "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n";
  headers += "Referrer-Policy: no-referrer\r\n";
  headers += "Content-Security-Policy: default-src 'none'; connect-src 'self'; img-src 'self' data:; ";
  headers += "style-src 'self' 'unsafe-inline'; script-src 'self' 'unsafe-inline'; ";
  headers += "base-uri 'none'; form-action 'self'; frame-ancestors 'none'\r\n\r\n";
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  send_all(socket, headers, deadline);
  send_all(socket, body, deadline);
}

bool constant_time_equal(std::string_view left, std::string_view right)
{
  if (left.size() != right.size()) return false;
  unsigned char difference = 0;
  for (std::size_t index = 0; index < left.size(); ++index) {
    difference |= static_cast<unsigned char>(static_cast<unsigned>(left[index]) ^
                                             static_cast<unsigned>(right[index]));
  }
  return difference == 0;
}

void serve_client(Socket socket, const std::string& host, const std::string& origin,
                  const std::string& token, const fs::path& root)
{
  try {
    Request request = read_request(socket);
    const auto host_header = request.headers.find("host");
    if (host_header == request.headers.end() || host_header->second != host) {
      throw HttpError(400, "Host must exactly match the local server address");
    }
    if (request.method == "GET" && request.target == "/") {
      require_allowed_headers(request, false);
      if (request.headers.contains("content-length") || !request.body.empty()) {
        throw HttpError(400, "GET requests must not contain a body");
      }
      const auto origin_header = request.headers.find("origin");
      if (origin_header != request.headers.end() && origin_header->second != origin) {
        throw HttpError(401, "Origin does not match this local server");
      }
      auto html = page();
      if (!root.empty()) html.replace(html.find("<body>"), 6, "<body data-live>");
      send_response(socket, 200, "text/html; charset=utf-8", html);
      return;
    }
    if (request.method != "POST" || request.target != "/api") {
      throw HttpError(request.method == "GET" || request.method == "POST" ? 404 : 405,
                      "unsupported HTTP method or route");
    }
    require_allowed_headers(request, true);
    const auto origin_header = request.headers.find("origin");
    if (origin_header == request.headers.end() || origin_header->second != origin) {
      throw HttpError(401, "Origin does not match this local server");
    }
    const auto token_header = request.headers.find("x-studio-token");
    if (token_header == request.headers.end() || !constant_time_equal(token_header->second, token)) {
      throw HttpError(401, "invalid studio token");
    }
    const auto content_type = request.headers.find("content-type");
    if (content_type == request.headers.end())
      throw HttpError(415, "Content-Type must be application/json");
    const std::string type = lowercase(trim(content_type->second));
    if (type != "application/json" && type != "application/json; charset=utf-8") {
      throw HttpError(415, "Content-Type must be application/json");
    }
    const std::size_t length = content_length(request);
    const auto deadline = std::chrono::steady_clock::now() + client_timeout;
    read_body(socket, request, length, deadline);
    check_json_depth(request.body);
    Json parsed;
    try {
      parsed = Json::parse(request.body);
    } catch (const Json::exception& error) {
      throw HttpError(400, std::string("invalid JSON: ") + error.what());
    }
    if (!parsed.is_object() || parsed.size() != 2 || !parsed.contains("tool") ||
        !parsed.contains("arguments") || !parsed.at("tool").is_string() ||
        !parsed.at("arguments").is_object()) {
      throw HttpError(400, "JSON body must contain exactly string tool and object arguments");
    }
    const Json result = !root.empty() && parsed.at("tool") == "live"
                          ? live::execute(root, parsed.at("arguments"))
                          : dispatch(parsed);
    const std::string body = result.dump();
    send_response(socket, 200, "application/json; charset=utf-8", body);
  } catch (const HttpError& error) {
    const Json body{{"error", error.what()}};
    try {
      send_response(socket, error.status, "application/json; charset=utf-8", body.dump());
    } catch (...) {
      // A disconnected client cannot receive a second response.
      return;
    }
  } catch (const std::exception& error) {
    const Json body{{"error", error.what()}};
    try {
      send_response(socket, 500, "application/json; charset=utf-8", body.dump());
    } catch (...) {
      // A disconnected client cannot receive a second response.
      return;
    }
  } catch (...) {
    const Json body{{"error", "internal server error"}};
    try {
      send_response(socket, 500, "application/json; charset=utf-8", body.dump());
    } catch (...) {
      // A disconnected client cannot receive a second response.
      return;
    }
  }
}

}  // namespace
}  // namespace scadagent::studio

int main(int argc, char *const *argv)
{
#ifdef _WIN32
  WSADATA winsock{};
  if (WSAStartup(MAKEWORD(2, 2), &winsock) != 0) {
    std::cerr << "failed to initialize WinSock2\n";
    return 1;
  }
#endif
  try {
    using namespace scadagent::studio;
    std::filesystem::path root;
    if (argc != 1) {
      if (argc != 3 || std::string_view(argv[1]) != "--root" || !std::filesystem::is_directory(argv[2]))
        throw std::invalid_argument("Usage: openscad-eda-studio [--root EXISTING_DIRECTORY]");
      root = std::filesystem::canonical(argv[2]);
    }
    const Socket server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server == invalid_socket) throw std::runtime_error("failed to create localhost socket");
    const struct SocketGuard {
      Socket socket;
      ~SocketGuard()
      {
        if (socket != invalid_socket) close_socket(socket);
      }
    } server_guard{server};
    (void)server_guard;

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = 0;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) {
      throw std::runtime_error("failed to bind 127.0.0.1");
    }
    if (listen(server, 16) != 0) throw std::runtime_error("failed to listen on localhost");
    SocketLength address_length = sizeof(address);
    if (getsockname(server, reinterpret_cast<sockaddr *>(&address), &address_length) != 0) {
      throw std::runtime_error("failed to inspect localhost listener");
    }
    const auto port = ntohs(address.sin_port);
    const std::string host = "127.0.0.1:" + std::to_string(port);
    const std::string origin = "http://" + host;
    const std::string token = random_token();
    std::cout << origin << "/#" << token << std::endl;

    while (true) {
      sockaddr_in client_address{};
      SocketLength client_length = sizeof(client_address);
      const Socket client =
        accept(server, reinterpret_cast<sockaddr *>(&client_address), &client_length);
      if (client == invalid_socket) {
#ifdef _WIN32
        const int error = WSAGetLastError();
        if (error == WSAEINTR) continue;
#else
        if (errno == EINTR) continue;
#endif
        throw std::runtime_error("localhost accept failed");
      }
      const struct ClientGuard {
        Socket socket;
        ~ClientGuard()
        {
          if (socket != invalid_socket) close_socket(socket);
        }
      } client_guard{client};
      serve_client(client, host, origin, token, root);
    }
  } catch (const std::exception& error) {
    std::cerr << "openscad-eda-studio: " << error.what() << '\n';
#ifdef _WIN32
    WSACleanup();
#endif
    return 1;
  }
#ifdef _WIN32
  WSACleanup();
#endif
  return 0;
}
