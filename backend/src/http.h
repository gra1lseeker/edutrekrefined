#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

struct HttpRequest {
  std::string method;
  std::string path;
  std::map<std::string, std::string> query;
  std::map<std::string, std::string> headers;
  std::string body;

  std::string param(const std::string& key, const std::string& fallback = "") const;
  std::string header(const std::string& key, const std::string& fallback = "") const;
  std::string form(const std::string& key, const std::string& fallback = "") const;
};

struct HttpResponse {
  int status = 200;
  std::string content_type = "application/json; charset=utf-8";
  std::string body;

  static HttpResponse json(const std::string& body, int status = 200);
  static HttpResponse html(const std::string& body, int status = 200);
  static HttpResponse text(const std::string& body, int status = 200);
};

class HttpServer {
 public:
  using Handler = std::function<HttpResponse(const HttpRequest&)>;

  void get(const std::string& path, Handler handler);
  void post(const std::string& path, Handler handler);
  void set_static_dir(const std::string& dir) { static_dir_ = dir; }
  // Отдаёт файл из static_dir_ (index.html, app.js, …) с корректным MIME.
  bool serve_document(const std::string& name, HttpResponse& response) const;
  bool listen(const std::string& host, int port, std::string& err);

 private:
  struct Route {
    std::string method;
    std::string path;
    Handler handler;
  };

  void handle_connection(int fd);
  const Route* find_route(const std::string& method, const std::string& path) const;
  bool serve_static(const std::string& path, HttpResponse& response) const;

  std::vector<Route> routes_;
  std::string static_dir_;
  int listen_fd_ = -1;
};