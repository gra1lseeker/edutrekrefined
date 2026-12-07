#pragma once

#include <string>
#include <vector>

// Минимальный Redis-клиент (RESP) для кеша присутствия.
// Если Redis недоступен, сервер работает без него.
class RedisClient {
 public:
  RedisClient() = default;
  ~RedisClient();
  RedisClient(const RedisClient&) = delete;
  RedisClient& operator=(const RedisClient&) = delete;

  bool connect(const std::string& host, int port, std::string& err);
  bool is_connected() const { return fd_ >= 0; }
  bool setex(const std::string& key, int ttl_seconds, const std::string& value, std::string& err);
  bool get(const std::string& key, std::string& value, std::string& err);

 private:
  bool command(const std::vector<std::string>& args, std::string& reply, std::string& err);
  bool read_line(std::string& line, std::string& err);
  bool read_exact(std::size_t size, std::string& out, std::string& err);

  int fd_ = -1;
  std::string buffer_;
};