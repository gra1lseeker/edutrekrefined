#pragma once

#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <sqlite3.h>

struct User {
  long id = 0;
  std::string name;
  std::string email;
  std::string created_at;
};

struct TagRow {
  std::string tag_id;
  std::optional<long> user_id;
  std::string user_name;
  std::string label;
};

struct ContactRow {
  long id = 0;
  long user_a = 0;
  std::string name_a;
  long user_b = 0;
  std::string name_b;
  std::string created_at;
};

struct InteractionRow {
  long id = 0;
  std::string kind;
  std::string tag_a;
  std::string tag_b;
  std::string receiver_id;
  int rssi_a = 0;
  bool has_rssi_a = false;
  int rssi_b = 0;
  bool has_rssi_b = false;
  std::string created_at;
};

struct ObservationRow {
  std::string tag_id;
  std::string receiver_id;
  int rssi = 0;
  long long ts_ms = 0;
  double smoothed = 0.0;
  double distance_m = 0.0;
  std::string created_at;
};

struct PresenceRow {
  std::string tag_id;
  std::string receiver_id;
  std::string user_name;
  int rssi = 0;
  double smoothed = 0.0;
  double distance_m = 0.0;
  long long received_at = 0;
};

// Сводка для админки.
struct Stats {
  long users = 0;
  long tags = 0;
  long tags_bound = 0;
  long contacts = 0;
  long observations = 0;
  long interactions = 0;
  long long last_observation_ts = 0;
};

// Точка временного ряда: агрегат по бакету фиксированной ширины.
struct SeriesPoint {
  long long bucket_ms = 0;
  int samples = 0;
  double rssi_avg = 0.0;
  double smoothed_avg = 0.0;
  double distance_avg = 0.0;
};

class Database {
 public:
  Database() = default;
  ~Database();
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  bool open(const std::string& path, std::string& err);
  void init_schema();

  long create_user(const std::string& name, const std::string& email, std::string& err);
  std::vector<User> list_users();

  bool bind_tag(const std::string& tag_id, long user_id, const std::string& label, std::string& err);
  std::vector<TagRow> list_tags();
  std::optional<long> user_for_tag(const std::string& tag_id);

  void add_observation(const std::string& tag_id, const std::string& receiver_id, int rssi,
                       long long ts_ms, double smoothed, double distance_m, long long received_at);
  std::vector<PresenceRow> presence(long long since_epoch);
  std::vector<ObservationRow> observations(const std::string& tag_id, const std::string& receiver_id,
                                           int limit);
  std::vector<SeriesPoint> series(const std::string& tag_id, const std::string& receiver_id,
                                  long long since_ms, int bucket_s, int limit);

  void add_interaction(const std::string& kind, const std::string& tag_a, const std::string& tag_b,
                       const std::string& receiver_id, std::optional<int> rssi_a,
                       std::optional<int> rssi_b);
  std::vector<InteractionRow> list_interactions(int limit);

  bool add_contact(long user_a, long user_b);
  std::vector<ContactRow> list_contacts();

  Stats stats();

 private:
  void exec_locked(const char* sql);
  std::mutex mu_;
  sqlite3* db_ = nullptr;
};