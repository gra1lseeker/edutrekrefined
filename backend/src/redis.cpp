#include "redis.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <sstream>

RedisClient::~RedisClient() {
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
}

bool RedisClient::connect(const std::string& host, int port, std::string& err) {
  fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd_ < 0) {
    err = "redis socket() failed";
    return false;
  }
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<uint16_t>(port));
  if (::inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) {
    err = "redis: invalid host";
    ::close(fd_);
    fd_ = -1;
    return false;
  }
  if (::connect(fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    err = std::string("redis connect failed: ") + std::strerror(errno);
    ::close(fd_);
    fd_ = -1;
    return false;
  }
  return true;
}

bool RedisClient::read_line(std::string& line, std::string& err) {
  while (true) {
    const std::size_t pos = buffer_.find("\r\n");
    if (pos != std::string::npos) {
      line = buffer_.substr(0, pos);
      buffer_.erase(0, pos + 2);
      return true;
    }
    char chunk[1024];
    const ssize_t n = ::recv(fd_, chunk, sizeof(chunk), 0);
    if (n <= 0) {
      err = "redis: connection closed";
      return false;
    }
    buffer_.append(chunk, static_cast<std::size_t>(n));
  }
}

bool RedisClient::read_exact(std::size_t size, std::string& out, std::string& err) {
  while (buffer_.size() < size + 2) {
    char chunk[1024];
    const ssize_t n = ::recv(fd_, chunk, sizeof(chunk), 0);
    if (n <= 0) {
      err = "redis: connection closed";
      return false;
    }
    buffer_.append(chunk, static_cast<std::size_t>(n));
  }
  out = buffer_.substr(0, size);
  buffer_.erase(0, size + 2);
  return true;
}

bool RedisClient::command(const std::vector<std::string>& args, std::string& reply, std::string& err) {
  if (fd_ < 0) {
    err = "redis: not connected";
    return false;
  }
  std::string request = "*" + std::to_string(args.size()) + "\r\n";
  for (const auto& arg : args) {
    request += "$" + std::to_string(arg.size()) + "\r\n" + arg + "\r\n";
  }
  std::size_t sent = 0;
  while (sent < request.size()) {
    const ssize_t n = ::send(fd_, request.data() + sent, request.size() - sent, 0);
    if (n <= 0) {
      err = "redis: send failed";
      return false;
    }
    sent += static_cast<std::size_t>(n);
  }

  std::string line;
  if (!read_line(line, err)) return false;
  if (line.empty()) {
    err = "redis: empty reply";
    return false;
  }
  switch (line[0]) {
    case '+': {
      reply = line.substr(1);
      return true;
    }
    case '-': {
      err = line.substr(1);
      return false;
    }
    case ':': {
      reply = line.substr(1);
      return true;
    }
    case '$': {
      const int size = std::stoi(line.substr(1));
      if (size < 0) {
        reply.clear();
        return true;
      }
      return read_exact(static_cast<std::size_t>(size), reply, err);
    }
    default:
      err = "redis: unexpected reply";
      return false;
  }
}

bool RedisClient::setex(const std::string& key, int ttl_seconds, const std::string& value,
                        std::string& err) {
  std::string reply;
  return command({"SETEX", key, std::to_string(ttl_seconds), value}, reply, err);
}

bool RedisClient::get(const std::string& key, std::string& value, std::string& err) {
  return command({"GET", key}, value, err);
}