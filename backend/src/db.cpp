#include "db.h"

#include <algorithm>
#include <stdexcept>

namespace {

std::string column_text(sqlite3_stmt* stmt, int index) {
  const unsigned char* text = sqlite3_column_text(stmt, index);
  return text ? reinterpret_cast<const char*>(text) : "";
}

}  // namespace

Database::~Database() {
  if (db_) {
    sqlite3_close(db_);
    db_ = nullptr;
  }
}

bool Database::open(const std::string& path, std::string& err) {
  std::lock_guard<std::mutex> lock(mu_);
  if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
    err = db_ ? sqlite3_errmsg(db_) : "sqlite3_open failed";
    return false;
  }
  sqlite3_busy_timeout(db_, 3000);
  exec_locked("PRAGMA journal_mode=WAL;");
  exec_locked("PRAGMA foreign_keys=ON;");
  return true;
}

void Database::exec_locked(const char* sql) {
  char* message = nullptr;
  if (sqlite3_exec(db_, sql, nullptr, nullptr, &message) != SQLITE_OK) {
    std::string text = message ? message : "sqlite error";
    sqlite3_free(message);
    throw std::runtime_error(text);
  }
}

void Database::init_schema() {
  std::lock_guard<std::mutex> lock(mu_);
  exec_locked(R"sql(
    CREATE TABLE IF NOT EXISTS users(
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      name TEXT NOT NULL,
      email TEXT UNIQUE,
      created_at TEXT NOT NULL DEFAULT (datetime('now'))
    );
    CREATE TABLE IF NOT EXISTS tags(
      tag_id TEXT PRIMARY KEY,
      user_id INTEGER REFERENCES users(id),
      label TEXT,
      updated_at TEXT NOT NULL DEFAULT (datetime('now'))
    );
    CREATE TABLE IF NOT EXISTS contacts(
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      user_a INTEGER NOT NULL REFERENCES users(id),
      user_b INTEGER NOT NULL REFERENCES users(id),
      created_at TEXT NOT NULL DEFAULT (datetime('now')),
      UNIQUE(user_a, user_b)
    );
    CREATE TABLE IF NOT EXISTS interactions(
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      kind TEXT NOT NULL,
      tag_a TEXT,
      tag_b TEXT,
      receiver_id TEXT,
      rssi_a INTEGER,
      rssi_b INTEGER,
      created_at TEXT NOT NULL DEFAULT (datetime('now'))
    );
    CREATE TABLE IF NOT EXISTS observations(
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      tag_id TEXT NOT NULL,
      receiver_id TEXT NOT NULL,
      rssi INTEGER NOT NULL,
      ts_ms INTEGER NOT NULL,
      smoothed REAL,
      distance_m REAL,
      received_at INTEGER NOT NULL,
      created_at TEXT NOT NULL DEFAULT (datetime('now'))
    );
    CREATE INDEX IF NOT EXISTS idx_obs_tag_receiver_time
      ON observations(tag_id, receiver_id, ts_ms);
    CREATE INDEX IF NOT EXISTS idx_obs_received ON observations(received_at);
    CREATE INDEX IF NOT EXISTS idx_interactions_created ON interactions(created_at);
  )sql");
}

long Database::create_user(const std::string& name, const std::string& email, std::string& err) {
  std::lock_guard<std::mutex> lock(mu_);
  sqlite3_stmt* stmt = nullptr;
  const char* sql = "INSERT INTO users(name, email) VALUES(?, NULLIF(?,''))";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    err = sqlite3_errmsg(db_);
    return -1;
  }
  sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, email.c_str(), -1, SQLITE_TRANSIENT);
  const int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  if (rc != SQLITE_DONE) {
    err = sqlite3_errmsg(db_);
    return -1;
  }
  return static_cast<long>(sqlite3_last_insert_rowid(db_));
}

std::vector<User> Database::list_users() {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<User> out;
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, "SELECT id, name, COALESCE(email,''), created_at FROM users ORDER BY id", -1,
                         &stmt, nullptr) != SQLITE_OK) {
    return out;
  }
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    User user;
    user.id = sqlite3_column_int64(stmt, 0);
    user.name = column_text(stmt, 1);
    user.email = column_text(stmt, 2);
    user.created_at = column_text(stmt, 3);
    out.push_back(std::move(user));
  }
  sqlite3_finalize(stmt);
  return out;
}

bool Database::bind_tag(const std::string& tag_id, long user_id, const std::string& label,
                        std::string& err) {
  std::lock_guard<std::mutex> lock(mu_);
  sqlite3_stmt* stmt = nullptr;
  const char* sql =
      "INSERT INTO tags(tag_id, user_id, label) VALUES(?,?,?) "
      "ON CONFLICT(tag_id) DO UPDATE SET user_id=excluded.user_id, label=excluded.label, "
      "updated_at=datetime('now')";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  sqlite3_bind_text(stmt, 1, tag_id.c_str(), -1, SQLITE_TRANSIENT);
  if (user_id > 0) {
    sqlite3_bind_int64(stmt, 2, user_id);
  } else {
    sqlite3_bind_null(stmt, 2);
  }
  sqlite3_bind_text(stmt, 3, label.c_str(), -1, SQLITE_TRANSIENT);
  const int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  if (rc != SQLITE_DONE) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  return true;
}

std::vector<TagRow> Database::list_tags() {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<TagRow> out;
  sqlite3_stmt* stmt = nullptr;
  const char* sql =
      "SELECT t.tag_id, t.user_id, COALESCE(u.name,''), COALESCE(t.label,'') "
      "FROM tags t LEFT JOIN users u ON u.id=t.user_id ORDER BY t.tag_id";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    TagRow row;
    row.tag_id = column_text(stmt, 0);
    if (sqlite3_column_type(stmt, 1) != SQLITE_NULL) {
      row.user_id = sqlite3_column_int64(stmt, 1);
    }
    row.user_name = column_text(stmt, 2);
    row.label = column_text(stmt, 3);
    out.push_back(std::move(row));
  }
  sqlite3_finalize(stmt);
  return out;
}

std::optional<long> Database::user_for_tag(const std::string& tag_id) {
  std::lock_guard<std::mutex> lock(mu_);
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, "SELECT user_id FROM tags WHERE tag_id=? AND user_id IS NOT NULL", -1,
                         &stmt, nullptr) != SQLITE_OK) {
    return std::nullopt;
  }
  sqlite3_bind_text(stmt, 1, tag_id.c_str(), -1, SQLITE_TRANSIENT);
  std::optional<long> result;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    result = static_cast<long>(sqlite3_column_int64(stmt, 0));
  }
  sqlite3_finalize(stmt);
  return result;
}

void Database::add_observation(const std::string& tag_id, const std::string& receiver_id, int rssi,
                               long long ts_ms, double smoothed, double distance_m,
                               long long received_at) {
  std::lock_guard<std::mutex> lock(mu_);
  sqlite3_stmt* stmt = nullptr;
  const char* sql =
      "INSERT INTO observations(tag_id,receiver_id,rssi,ts_ms,smoothed,distance_m,received_at) "
      "VALUES(?,?,?,?,?,?,?)";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return;
  sqlite3_bind_text(stmt, 1, tag_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, receiver_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, 3, rssi);
  sqlite3_bind_int64(stmt, 4, ts_ms);
  sqlite3_bind_double(stmt, 5, smoothed);
  sqlite3_bind_double(stmt, 6, distance_m);
  sqlite3_bind_int64(stmt, 7, received_at);
  sqlite3_step(stmt);
  sqlite3_finalize(stmt);
}

std::vector<PresenceRow> Database::presence(long long since_epoch) {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<PresenceRow> out;
  sqlite3_stmt* stmt = nullptr;
  const char* sql =
      "SELECT o.tag_id, o.receiver_id, COALESCE(u.name,''), o.rssi, o.smoothed, o.distance_m, "
      "o.received_at "
      "FROM observations o "
      "JOIN (SELECT MAX(id) AS m FROM observations GROUP BY tag_id, receiver_id) x "
      "  ON o.id = x.m "
      "LEFT JOIN tags t ON t.tag_id=o.tag_id "
      "LEFT JOIN users u ON u.id=t.user_id "
      "WHERE o.received_at >= ? "
      "ORDER BY o.received_at DESC, o.tag_id";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
  sqlite3_bind_int64(stmt, 1, since_epoch);
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    PresenceRow row;
    row.tag_id = column_text(stmt, 0);
    row.receiver_id = column_text(stmt, 1);
    row.user_name = column_text(stmt, 2);
    row.rssi = sqlite3_column_int(stmt, 3);
    row.smoothed = sqlite3_column_double(stmt, 4);
    row.distance_m = sqlite3_column_double(stmt, 5);
    row.received_at = sqlite3_column_int64(stmt, 6);
    out.push_back(std::move(row));
  }
  sqlite3_finalize(stmt);
  return out;
}

std::vector<ObservationRow> Database::observations(const std::string& tag_id,
                                                   const std::string& receiver_id, int limit) {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<ObservationRow> out;
  std::string sql =
      "SELECT tag_id, receiver_id, rssi, ts_ms, COALESCE(smoothed,0), COALESCE(distance_m,0), "
      "created_at FROM observations WHERE 1=1";
  if (!tag_id.empty()) sql += " AND tag_id=?";
  if (!receiver_id.empty()) sql += " AND receiver_id=?";
  sql += " ORDER BY id DESC LIMIT ?";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
  int index = 1;
  if (!tag_id.empty()) sqlite3_bind_text(stmt, index++, tag_id.c_str(), -1, SQLITE_TRANSIENT);
  if (!receiver_id.empty()) sqlite3_bind_text(stmt, index++, receiver_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, index, limit);
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    ObservationRow row;
    row.tag_id = column_text(stmt, 0);
    row.receiver_id = column_text(stmt, 1);
    row.rssi = sqlite3_column_int(stmt, 2);
    row.ts_ms = sqlite3_column_int64(stmt, 3);
    row.smoothed = sqlite3_column_double(stmt, 4);
    row.distance_m = sqlite3_column_double(stmt, 5);
    row.created_at = column_text(stmt, 6);
    out.push_back(std::move(row));
  }
  sqlite3_finalize(stmt);
  return out;
}

std::vector<SeriesPoint> Database::series(const std::string& tag_id, const std::string& receiver_id,
                                          long long since_ms, int bucket_s, int limit) {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<SeriesPoint> out;
  const long long bucket_ms = static_cast<long long>(std::max(bucket_s, 1)) * 1000;
  std::string sql =
      "SELECT (ts_ms / ?) * ? AS bucket, COUNT(*), AVG(rssi), COALESCE(AVG(smoothed),0), "
      "COALESCE(AVG(distance_m),0) FROM observations WHERE ts_ms >= ?";
  if (!tag_id.empty()) sql += " AND tag_id=?";
  if (!receiver_id.empty()) sql += " AND receiver_id=?";
  sql += " GROUP BY bucket ORDER BY bucket DESC LIMIT ?";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
  int index = 1;
  sqlite3_bind_int64(stmt, index++, bucket_ms);
  sqlite3_bind_int64(stmt, index++, bucket_ms);
  sqlite3_bind_int64(stmt, index++, since_ms);
  if (!tag_id.empty()) sqlite3_bind_text(stmt, index++, tag_id.c_str(), -1, SQLITE_TRANSIENT);
  if (!receiver_id.empty()) sqlite3_bind_text(stmt, index++, receiver_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, index, limit);
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    SeriesPoint point;
    point.bucket_ms = sqlite3_column_int64(stmt, 0);
    point.samples = sqlite3_column_int(stmt, 1);
    point.rssi_avg = sqlite3_column_double(stmt, 2);
    point.smoothed_avg = sqlite3_column_double(stmt, 3);
    point.distance_avg = sqlite3_column_double(stmt, 4);
    out.push_back(point);
  }
  sqlite3_finalize(stmt);
  // Отдаём в хронологическом порядке: старые -> новые.
  std::reverse(out.begin(), out.end());
  return out;
}

Stats Database::stats() {
  std::lock_guard<std::mutex> lock(mu_);
  Stats out;
  auto scalar = [&](const char* sql) -> long long {
    sqlite3_stmt* stmt = nullptr;
    long long value = 0;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
      value = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return value;
  };
  out.users = static_cast<long>(scalar("SELECT COUNT(*) FROM users"));
  out.tags = static_cast<long>(scalar("SELECT COUNT(*) FROM tags"));
  out.tags_bound = static_cast<long>(scalar("SELECT COUNT(*) FROM tags WHERE user_id IS NOT NULL"));
  out.contacts = static_cast<long>(scalar("SELECT COUNT(*) FROM contacts"));
  out.observations = static_cast<long>(scalar("SELECT COUNT(*) FROM observations"));
  out.interactions = static_cast<long>(scalar("SELECT COUNT(*) FROM interactions"));
  out.last_observation_ts = scalar("SELECT COALESCE(MAX(received_at),0) FROM observations");
  return out;
}

void Database::add_interaction(const std::string& kind, const std::string& tag_a,
                               const std::string& tag_b, const std::string& receiver_id,
                               std::optional<int> rssi_a, std::optional<int> rssi_b) {
  std::lock_guard<std::mutex> lock(mu_);
  sqlite3_stmt* stmt = nullptr;
  const char* sql =
      "INSERT INTO interactions(kind,tag_a,tag_b,receiver_id,rssi_a,rssi_b) VALUES(?,?,?,?,?,?)";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return;
  sqlite3_bind_text(stmt, 1, kind.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, tag_a.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 3, tag_b.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 4, receiver_id.c_str(), -1, SQLITE_TRANSIENT);
  if (rssi_a) sqlite3_bind_int(stmt, 5, *rssi_a); else sqlite3_bind_null(stmt, 5);
  if (rssi_b) sqlite3_bind_int(stmt, 6, *rssi_b); else sqlite3_bind_null(stmt, 6);
  sqlite3_step(stmt);
  sqlite3_finalize(stmt);
}

std::vector<InteractionRow> Database::list_interactions(int limit) {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<InteractionRow> out;
  sqlite3_stmt* stmt = nullptr;
  const char* sql =
      "SELECT id, kind, COALESCE(tag_a,''), COALESCE(tag_b,''), COALESCE(receiver_id,''), "
      "rssi_a, rssi_b, created_at FROM interactions ORDER BY id DESC LIMIT ?";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
  sqlite3_bind_int(stmt, 1, limit);
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    InteractionRow row;
    row.id = sqlite3_column_int64(stmt, 0);
    row.kind = column_text(stmt, 1);
    row.tag_a = column_text(stmt, 2);
    row.tag_b = column_text(stmt, 3);
    row.receiver_id = column_text(stmt, 4);
    if (sqlite3_column_type(stmt, 5) != SQLITE_NULL) {
      row.rssi_a = sqlite3_column_int(stmt, 5);
      row.has_rssi_a = true;
    }
    if (sqlite3_column_type(stmt, 6) != SQLITE_NULL) {
      row.rssi_b = sqlite3_column_int(stmt, 6);
      row.has_rssi_b = true;
    }
    row.created_at = column_text(stmt, 7);
    out.push_back(std::move(row));
  }
  sqlite3_finalize(stmt);
  return out;
}

bool Database::add_contact(long user_a, long user_b) {
  if (user_a <= 0 || user_b <= 0 || user_a == user_b) return false;
  const long a = std::min(user_a, user_b);
  const long b = std::max(user_a, user_b);
  std::lock_guard<std::mutex> lock(mu_);
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, "INSERT OR IGNORE INTO contacts(user_a,user_b) VALUES(?,?)", -1, &stmt,
                         nullptr) != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_int64(stmt, 1, a);
  sqlite3_bind_int64(stmt, 2, b);
  const int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return rc == SQLITE_DONE && sqlite3_changes(db_) > 0;
}

std::vector<ContactRow> Database::list_contacts() {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<ContactRow> out;
  sqlite3_stmt* stmt = nullptr;
  const char* sql =
      "SELECT c.id, c.user_a, COALESCE(ua.name,''), c.user_b, COALESCE(ub.name,''), c.created_at "
      "FROM contacts c "
      "LEFT JOIN users ua ON ua.id=c.user_a "
      "LEFT JOIN users ub ON ub.id=c.user_b "
      "ORDER BY c.id DESC";
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    ContactRow row;
    row.id = sqlite3_column_int64(stmt, 0);
    row.user_a = sqlite3_column_int64(stmt, 1);
    row.name_a = column_text(stmt, 2);
    row.user_b = sqlite3_column_int64(stmt, 3);
    row.name_b = column_text(stmt, 4);
    row.created_at = column_text(stmt, 5);
    out.push_back(std::move(row));
  }
  sqlite3_finalize(stmt);
  return out;
}