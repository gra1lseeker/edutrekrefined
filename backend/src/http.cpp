#include "http.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace {

std::string to_lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

std::string url_decode(const std::string& input) {
  std::string out;
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    const char c = input[i];
    if (c == '+') {
      out.push_back(' ');
    } else if (c == '%' && i + 2 < input.size()) {
      auto hex = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
      };
      const int hi = hex(input[i + 1]);
      const int lo = hex(input[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>(hi * 16 + lo));
        i += 2;
      } else {
        out.push_back(c);
      }
    } else {
      out.push_back(c);
    }
  }
  return out;
}

std::map<std::string, std::string> parse_pairs(const std::string& text, char separator) {
  std::map<std::string, std::string> result;
  std::size_t start = 0;
  while (start <= text.size()) {
    const std::size_t end = text.find(separator, start);
    const std::string part = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (!part.empty()) {
      const std::size_t eq = part.find('=');
      std::string key = eq == std::string::npos ? part : part.substr(0, eq);
      std::string value = eq == std::string::npos ? "" : part.substr(eq + 1);
      result[url_decode(key)] = url_decode(value);
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return result;
}

const char* status_text(int status) {
  switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 500: return "Internal Server Error";
    default: return "OK";
  }
}

std::string content_type_for(const std::string& path) {
  auto ends_with = [&](const char* suffix) {
    const std::size_t n = std::strlen(suffix);
    return path.size() >= n && path.compare(path.size() - n, n, suffix) == 0;
  };
  if (ends_with(".js")) return "application/javascript; charset=utf-8";
  if (ends_with(".css")) return "text/css; charset=utf-8";
  if (ends_with(".html")) return "text/html; charset=utf-8";
  if (ends_with(".png")) return "image/png";
  if (ends_with(".svg")) return "image/svg+xml";
  return "application/octet-stream";
}

bool send_all(int fd, const std::string& data) {
  std::size_t sent = 0;
  while (sent < data.size()) {
    const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, 0);
    if (n <= 0) return false;
    sent += static_cast<std::size_t>(n);
  }
  return true;
}

}  // namespace

std::string HttpRequest::param(const std::string& key, const std::string& fallback) const {
  const auto it = query.find(key);
  return it == query.end() ? fallback : it->second;
}

std::string HttpRequest::header(const std::string& key, const std::string& fallback) const {
  const auto it = headers.find(to_lower(key));
  return it == headers.end() ? fallback : it->second;
}

std::string HttpRequest::form(const std::string& key, const std::string& fallback) const {
  if (to_lower(header("content-type")).find("application/x-www-form-urlencoded") == std::string::npos) {
    return fallback;
  }
  const auto fields = parse_pairs(body, '&');
  const auto it = fields.find(key);
  return it == fields.end() ? fallback : it->second;
}

HttpResponse HttpResponse::json(const std::string& body, int status) {
  HttpResponse response;
  response.status = status;
  response.body = body;
  return response;
}

HttpResponse HttpResponse::html(const std::string& body, int status) {
  HttpResponse response;
  response.status = status;
  response.content_type = "text/html; charset=utf-8";
  response.body = body;
  return response;
}

HttpResponse HttpResponse::text(const std::string& body, int status) {
  HttpResponse response;
  response.status = status;
  response.content_type = "text/plain; charset=utf-8";
  response.body = body;
  return response;
}

void HttpServer::get(const std::string& path, Handler handler) {
  routes_.push_back({"GET", path, std::move(handler)});
}

void HttpServer::post(const std::string& path, Handler handler) {
  routes_.push_back({"POST", path, std::move(handler)});
}

bool HttpServer::listen(const std::string& host, int port, std::string& err) {
  listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listen_fd_ < 0) {
    err = "socket() failed";
    return false;
  }
  int yes = 1;
  ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<uint16_t>(port));
  if (::inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) {
    err = "invalid listen address";
    return false;
  }
  if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    err = "bind() failed: " + std::string(std::strerror(errno));
    return false;
  }
  if (::listen(listen_fd_, 64) < 0) {
    err = "listen() failed";
    return false;
  }

  while (true) {
    sockaddr_in client{};
    socklen_t len = sizeof(client);
    const int fd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&client), &len);
    if (fd < 0) continue;
    std::thread([this, fd]() { handle_connection(fd); }).detach();
  }
  return true;
}

const HttpServer::Route* HttpServer::find_route(const std::string& method,
                                               const std::string& path) const {
  for (const auto& route : routes_) {
    if (route.method == method && route.path == path) return &route;
  }
  return nullptr;
}

bool HttpServer::serve_document(const std::string& name, HttpResponse& response) const {
  if (static_dir_.empty()) return false;
  if (name.empty() || name.find("..") != std::string::npos || name.find('/') != std::string::npos) {
    return false;
  }
  std::ifstream file(static_dir_ + "/" + name, std::ios::binary);
  if (!file) return false;
  std::ostringstream buffer;
  buffer << file.rdbuf();
  response.status = 200;
  response.content_type = content_type_for(name);
  response.body = buffer.str();
  return true;
}

bool HttpServer::serve_static(const std::string& path, HttpResponse& response) const {
  if (path.rfind("/static/", 0) != 0) return false;
  return serve_document(path.substr(std::strlen("/static/")), response);
}

void HttpServer::handle_connection(int fd) {
  std::string buffer;
  buffer.reserve(8192);
  char chunk[4096];

  std::size_t header_end = std::string::npos;
  while ((header_end = buffer.find("\r\n\r\n")) == std::string::npos) {
    const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
    if (n <= 0) {
      ::close(fd);
      return;
    }
    buffer.append(chunk, static_cast<std::size_t>(n));
    if (buffer.size() > 2 * 1024 * 1024) {
      ::close(fd);
      return;
    }
  }

  const std::string head = buffer.substr(0, header_end);
  std::string rest = buffer.substr(header_end + 4);

  std::istringstream stream(head);
  std::string request_line;
  std::getline(stream, request_line);
  if (!request_line.empty() && request_line.back() == '\r') request_line.pop_back();

  HttpRequest request;
  std::string target;
  {
    std::istringstream line(request_line);
    line >> request.method >> target;
  }

  const std::size_t question = target.find('?');
  request.path = question == std::string::npos ? target : target.substr(0, question);
  if (question != std::string::npos) {
    request.query = parse_pairs(target.substr(question + 1), '&');
  }

  std::string header_line;
  while (std::getline(stream, header_line)) {
    if (!header_line.empty() && header_line.back() == '\r') header_line.pop_back();
    const std::size_t colon = header_line.find(':');
    if (colon == std::string::npos) continue;
    std::string key = to_lower(header_line.substr(0, colon));
    std::string value = header_line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
    request.headers[key] = value;
  }

  std::size_t content_length = 0;
  {
    const auto it = request.headers.find("content-length");
    if (it != request.headers.end()) {
      try {
        content_length = static_cast<std::size_t>(std::stoul(it->second));
      } catch (...) {
        content_length = 0;
      }
    }
  }
  if (content_length > 2 * 1024 * 1024) content_length = 0;
  while (rest.size() < content_length) {
    const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
    if (n <= 0) break;
    rest.append(chunk, static_cast<std::size_t>(n));
  }
  request.body = rest.substr(0, content_length);

  HttpResponse response;
  const Route* route = find_route(request.method, request.path);
  if (route) {
    try {
      response = route->handler(request);
    } catch (const std::exception& exc) {
      response = HttpResponse::json(std::string("{\"error\":\"") + exc.what() + "\"}", 500);
    } catch (...) {
      response = HttpResponse::json("{\"error\":\"internal error\"}", 500);
    }
  } else if (request.method == "GET" && serve_static(request.path, response)) {
    // served static
  } else {
    response = HttpResponse::json("{\"error\":\"not found\"}", 404);
  }

  std::ostringstream out;
  out << "HTTP/1.1 " << response.status << " " << status_text(response.status) << "\r\n"
      << "Content-Type: " << response.content_type << "\r\n"
      << "Content-Length: " << response.body.size() << "\r\n"
      << "Connection: close\r\n"
      << "Cache-Control: no-store\r\n"
      << "\r\n"
      << response.body;
  send_all(fd, out.str());
  ::close(fd);
}