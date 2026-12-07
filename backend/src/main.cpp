// EduTrek backend: точка входа, разбор аргументов и таблица маршрутов.
//
// Слои:
//   api.*    — REST API v1 (JSON)
//   admin.*  — HTML-фрагменты для HTMX
//   db.*     — SQLite
//   http.*   — минимальный HTTP-сервер и статика
//   state.h  — общее состояние процесса
//   signal_filter.* — сглаживание RSSI и оценка расстояния

#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

#include "admin.h"
#include "api.h"
#include "http.h"
#include "state.h"
#include "util.h"

namespace {

void print_usage() {
  std::cout << "Usage: edutrek-backend [options]\n"
            << "  --port N        HTTP port (default 8080)\n"
            << "  --db PATH       SQLite file (default edutrek.db)\n"
            << "  --www DIR       frontend dir (default ../frontend or frontend)\n"
            << "  --redis HOST:PORT  optional presence cache\n"
            << "  --log PATH      JSONL journal of observations and events\n"
            << "  --rssi1m DB     RSSI at 1 m (default -60)\n"
            << "  --path-loss N   path loss exponent (default 2.0)\n"
            << "  --median N      median window (default 5)\n"
            << "  --ema A         EMA alpha (default 0.3)\n"
            << "  --kalman-q Q    process noise (default 0.5)\n"
            << "  --kalman-r R    measurement noise (default 4.0)\n";
}

// Фронтенд лежит отдельным каталогом; ищем его рядом с backend/.
std::string default_frontend_dir() {
  const char* candidates[] = {"../frontend", "frontend", "www"};
  for (const char* candidate : candidates) {
    std::ifstream probe(std::string(candidate) + "/index.html");
    if (probe) return candidate;
  }
  return "../frontend";
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGPIPE, SIG_IGN);

  AppState state;
  int port = 8080;
  std::string db_path = "edutrek.db";
  std::string www_dir;
  std::string redis_addr;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto next = [&](const char* name) -> std::string {
      if (i + 1 >= argc) {
        std::cerr << "missing value for " << name << "\n";
        std::exit(2);
      }
      return argv[++i];
    };
    try {
      if (arg == "--port") port = std::stoi(next("--port"));
      else if (arg == "--db") db_path = next("--db");
      else if (arg == "--www") www_dir = next("--www");
      else if (arg == "--redis") redis_addr = next("--redis");
      else if (arg == "--log") state.log_path = next("--log");
      else if (arg == "--rssi1m") state.signal_cfg.rssi_at_1m = std::stod(next("--rssi1m"));
      else if (arg == "--path-loss") state.signal_cfg.path_loss_n = std::stod(next("--path-loss"));
      else if (arg == "--median") state.signal_cfg.median_window = std::stoul(next("--median"));
      else if (arg == "--ema") state.signal_cfg.ema_alpha = std::stod(next("--ema"));
      else if (arg == "--kalman-q") state.signal_cfg.kalman_q = std::stod(next("--kalman-q"));
      else if (arg == "--kalman-r") state.signal_cfg.kalman_r = std::stod(next("--kalman-r"));
      else if (arg == "--help" || arg == "-h") {
        print_usage();
        return 0;
      } else {
        print_usage();
        return 2;
      }
    } catch (const std::exception&) {
      std::cerr << "invalid value for " << arg << "\n";
      return 2;
    }
  }

  if (www_dir.empty()) www_dir = default_frontend_dir();

  std::string err;
  if (!state.db.open(db_path, err)) {
    std::cerr << "db open failed: " << err << "\n";
    return 1;
  }
  try {
    state.db.init_schema();
  } catch (const std::exception& exc) {
    std::cerr << "db schema failed: " << exc.what() << "\n";
    return 1;
  }

  if (!redis_addr.empty()) {
    const std::size_t colon = redis_addr.rfind(':');
    if (colon != std::string::npos) {
      const std::string host = redis_addr.substr(0, colon);
      const int redis_port = std::stoi(redis_addr.substr(colon + 1));
      std::string redis_err;
      if (state.redis.connect(host, redis_port, redis_err)) {
        state.redis_ok = true;
        std::cout << "redis connected: " << redis_addr << "\n";
      } else {
        std::cout << "redis disabled: " << redis_err << "\n";
      }
    }
  }

  HttpServer server;
  server.set_static_dir(www_dir);

  auto document = [&](const std::string& name) {
    return [&server, name](const HttpRequest&) {
      HttpResponse response;
      if (server.serve_document(name, response)) return response;
      return HttpResponse::html("<h1>frontend not found</h1>", 500);
    };
  };
  server.get("/", document("index.html"));
  server.get("/admin", document("index.html"));

  // REST API v1.
  server.get("/api/v1/health", [&](const HttpRequest&) { return api_health(state); });
  server.get("/api/v1/stats", [&](const HttpRequest&) { return api_stats(state); });
  server.post("/api/v1/observations",
              [&](const HttpRequest& req) { return api_observation(state, req); });
  server.post("/api/v1/events", [&](const HttpRequest& req) { return api_event(state, req); });
  server.get("/api/v1/presence", [&](const HttpRequest& req) { return api_presence(state, req); });
  server.get("/api/v1/users", [&](const HttpRequest& req) { return api_users(state, req); });
  server.post("/api/v1/users", [&](const HttpRequest& req) { return api_users(state, req); });
  server.get("/api/v1/contacts", [&](const HttpRequest&) { return api_contacts(state); });
  server.get("/api/v1/interactions",
             [&](const HttpRequest& req) { return api_interactions(state, req); });
  server.get("/api/v1/tags", [&](const HttpRequest&) { return api_tags(state); });
  server.get("/api/v1/observations",
             [&](const HttpRequest& req) { return api_observations(state, req); });
  server.get("/api/v1/observations.csv",
             [&](const HttpRequest& req) { return api_observations_csv(state, req); });
  server.get("/api/v1/series", [&](const HttpRequest& req) { return api_series(state, req); });
  server.get("/api/v1/signal", [&](const HttpRequest& req) { return api_signal(state, req); });

  // HTML-фрагменты дашборда.
  server.get("/admin/stats", [&](const HttpRequest&) {
    return HttpResponse::html(stats_fragment(state));
  });
  server.get("/admin/users", [&](const HttpRequest& req) { return admin_users(state, req); });
  server.post("/admin/users", [&](const HttpRequest& req) { return admin_users(state, req); });
  server.get("/admin/tags", [&](const HttpRequest&) {
    return HttpResponse::html(tags_fragment(state));
  });
  server.post("/admin/bind", [&](const HttpRequest& req) { return admin_bind(state, req); });
  server.get("/admin/presence", [&](const HttpRequest&) {
    return HttpResponse::html(presence_fragment(state));
  });
  server.get("/admin/contacts", [&](const HttpRequest&) {
    return HttpResponse::html(contacts_fragment(state));
  });
  server.get("/admin/interactions", [&](const HttpRequest&) {
    return HttpResponse::html(interactions_fragment(state));
  });

  std::cout << "EduTrek backend listening on http://127.0.0.1:" << port
            << " (db=" << db_path << ", frontend=" << www_dir << ")\n";
  if (!server.listen("0.0.0.0", port, err)) {
    std::cerr << "listen failed: " << err << "\n";
    return 1;
  }
  return 0;
}
