#include "api.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>

#include "state.h"
#include "util.h"

using json = nlohmann::json;

namespace {

struct SignalResult {
  double smoothed = 0.0;
  double distance = 0.0;
  std::size_t samples = 0;
};

struct FilteredObservation {
  double smoothed;
  std::size_t samples;
  std::string mode;
};

SignalResult signal_update(AppState& state, const std::string& tag, const std::string& receiver,
                           int rssi, const std::optional<FilteredObservation>& filtered) {
  std::lock_guard<std::mutex> lock(state.filters_mu);
  const auto key = std::make_pair(tag, receiver);
  auto it = state.filters.find(key);
  if (it == state.filters.end()) {
    it = state.filters.emplace(key, SignalFilter(state.signal_cfg)).first;
  }
  const double smoothed = filtered
      ? it->second.accept_smoothed(filtered->smoothed, filtered->samples)
      : it->second.update(rssi);
  return {smoothed, it->second.distance_m(smoothed), it->second.samples()};
}
}  // namespace

HttpResponse api_health(AppState&) {
  return json_response({{"ok", true}, {"service", "edutrek-backend"}, {"version", "1.0"}});
}

HttpResponse api_observation(AppState& state, const HttpRequest& request) {
  json body;
  try {
    body = parse_body(request);
  } catch (const std::exception&) {
    return json_error("invalid json", 400);
  }
  if (!body.is_object() || !body.contains("tag_id") || !body["tag_id"].is_string() ||
      !body.contains("receiver_id") || !body["receiver_id"].is_string()) {
    return json_error("tag_id and receiver_id required", 400);
  }
  const std::string tag = body["tag_id"].get<std::string>();
  const std::string receiver = body["receiver_id"].get<std::string>();
  if (tag.empty() || receiver.empty()) return json_error("tag_id and receiver_id required", 400);
  if (!body.contains("rssi") || !body["rssi"].is_number_integer()) {
    return json_error("rssi (integer) required", 400);
  }
  const double raw = body["rssi"].get<double>();
  if (raw < -127 || raw > 20) return json_error("rssi out of range", 400);
  const int rssi = static_cast<int>(raw);
  if (body.contains("ts_ms")) {
    const auto& stamp = body["ts_ms"];
    if (!stamp.is_number_integer() ||
        (stamp.is_number_unsigned() &&
         stamp.get<unsigned long long>() > std::numeric_limits<long long>::max())) {
      return json_error("ts_ms must be a signed 64-bit integer", 400);
    }
  }
  const long long ts_ms = body.value("ts_ms", now_epoch() * 1000LL);

  std::optional<FilteredObservation> filtered;
  if (body.contains("filter")) {
    const auto& input = body["filter"];
    if (!input.is_object() || !input.contains("mode") || !input["mode"].is_string() ||
        !input.contains("smoothed") || !input["smoothed"].is_number() ||
        !input.contains("samples") || !input["samples"].is_number_integer()) {
      return json_error("filter needs mode, smoothed (number) and samples (integer)", 400);
    }
    const std::string mode = input["mode"].get<std::string>();
    const double smoothed = input["smoothed"].get<double>();
    const double samples = input["samples"].get<double>();
    if (mode != "mean" && mode != "median" && mode != "ema" &&
        mode != "hampel-ema" && mode != "kalman") {
      return json_error("unknown filter mode", 400);
    }
    if (!std::isfinite(smoothed) || smoothed < -127 || smoothed > 20 ||
        samples < 1 || samples > 2147483647) {
      return json_error("filter values out of range", 400);
    }
    filtered = FilteredObservation{smoothed, static_cast<std::size_t>(samples), mode};
  }

  SignalResult signal = signal_update(state, tag, receiver, rssi, filtered);
  state.db.add_observation(tag, receiver, rssi, ts_ms, signal.smoothed, signal.distance, now_epoch());
  json record = {{"t", now_epoch()},
                         {"type", "observation"},
                         {"tag_id", tag},
                         {"receiver_id", receiver},
                         {"rssi", rssi},
                         {"ts_ms", ts_ms},
                         {"smoothed", signal.smoothed},
                         {"distance_m", signal.distance}};
  if (filtered) record["filter_mode"] = filtered->mode;
  append_journal(state, record);

  return json_response({{"ok", true},
                        {"tag_id", tag},
                        {"receiver_id", receiver},
                        {"rssi", rssi},
                        {"smoothed", signal.smoothed},
                        {"distance_m", signal.distance},
                        {"samples", signal.samples}});
}

HttpResponse api_event(AppState& state, const HttpRequest& request) {
  json body;
  try {
    body = parse_body(request);
  } catch (const std::exception&) {
    return json_error("invalid json", 400);
  }
  const std::string kind = body.value("kind", "");
  const std::string tag_a = body.value("tag_a", "");
  const std::string tag_b = body.value("tag_b", "");
  const std::string receiver = body.value("receiver_id", "");
  if (kind.empty() || tag_a.empty()) return json_error("kind and tag_a required", 400);

  std::optional<int> rssi_a;
  std::optional<int> rssi_b;
  if (body.contains("rssi_a") && body["rssi_a"].is_number_integer()) rssi_a = body["rssi_a"].get<int>();
  if (body.contains("rssi_b") && body["rssi_b"].is_number_integer()) rssi_b = body["rssi_b"].get<int>();

  state.db.add_interaction(kind, tag_a, tag_b, receiver, rssi_a, rssi_b);
  append_journal(state, {{"t", now_epoch()},
                         {"type", "event"},
                         {"kind", kind},
                         {"tag_a", tag_a},
                         {"tag_b", tag_b},
                         {"receiver_id", receiver},
                         {"rssi_a", rssi_a ? json(*rssi_a) : json(nullptr)},
                         {"rssi_b", rssi_b ? json(*rssi_b) : json(nullptr)}});

  bool contact_created = false;
  if (kind == "exchange" && !tag_b.empty()) {
    const auto user_a = state.db.user_for_tag(tag_a);
    const auto user_b = state.db.user_for_tag(tag_b);
    if (user_a && user_b && *user_a != *user_b) {
      contact_created = state.db.add_contact(*user_a, *user_b);
    }
  }

  return json_response({{"ok", true}, {"kind", kind}, {"contact_created", contact_created}});
}

HttpResponse api_presence(AppState& state, const HttpRequest& request) {
  int ttl = 10;
  try {
    ttl = std::stoi(request.param("ttl", "10"));
  } catch (...) {
    ttl = 10;
  }
  ttl = std::clamp(ttl, 1, 3600);

  const std::string cache_key = "edutrek:presence:" + std::to_string(ttl);
  {
    std::lock_guard<std::mutex> lock(state.redis_mu);
    if (state.redis_ok) {
      std::string cached;
      std::string err;
      if (state.redis.get(cache_key, cached, err) && !cached.empty()) {
        return HttpResponse::json(cached);
      }
    }
  }

  const auto rows = state.db.presence(now_epoch() - ttl);
  json array = json::array();
  for (const auto& row : rows) {
    array.push_back({{"tag_id", row.tag_id},
                     {"receiver_id", row.receiver_id},
                     {"user", row.user_name},
                     {"rssi", row.rssi},
                     {"smoothed", row.smoothed},
                     {"distance_m", row.distance_m},
                     {"seen_ago_s", now_epoch() - row.received_at}});
  }
  json response = {{"ok", true}, {"ttl_s", ttl}, {"items", array}};
  const std::string dumped = response.dump();

  {
    std::lock_guard<std::mutex> lock(state.redis_mu);
    if (state.redis_ok) {
      std::string err;
      state.redis.setex(cache_key, 2, dumped, err);
    }
  }
  return HttpResponse::json(dumped);
}

HttpResponse api_stats(AppState& state) {
  const Stats stats = state.db.stats();
  return json_response({{"ok", true},
                        {"users", stats.users},
                        {"tags", stats.tags},
                        {"tags_bound", stats.tags_bound},
                        {"contacts", stats.contacts},
                        {"observations", stats.observations},
                        {"interactions", stats.interactions},
                        {"last_observation_ts", stats.last_observation_ts}});
}

HttpResponse api_users(AppState& state, const HttpRequest& request) {
  if (request.method == "POST") {
    json body;
    try {
      body = parse_body(request);
    } catch (const std::exception&) {
      return json_error("invalid json", 400);
    }
    const std::string name = body.value("name", "");
    const std::string email = body.value("email", "");
    if (name.empty()) return json_error("name required", 400);
    std::string err;
    const long id = state.db.create_user(name, email, err);
    if (id < 0) return json_error(err, 409);
    return json_response({{"ok", true}, {"id", id}}, 201);
  }

  json array = json::array();
  for (const auto& user : state.db.list_users()) {
    array.push_back({{"id", user.id},
                     {"name", user.name},
                     {"email", user.email},
                     {"created_at", user.created_at}});
  }
  return json_response({{"ok", true}, {"items", array}});
}

HttpResponse api_contacts(AppState& state) {
  json array = json::array();
  for (const auto& row : state.db.list_contacts()) {
    array.push_back({{"id", row.id},
                     {"user_a", row.user_a},
                     {"name_a", row.name_a},
                     {"user_b", row.user_b},
                     {"name_b", row.name_b},
                     {"created_at", row.created_at}});
  }
  return json_response({{"ok", true}, {"items", array}});
}

HttpResponse api_interactions(AppState& state, const HttpRequest& request) {
  int limit = 50;
  try {
    limit = std::stoi(request.param("limit", "50"));
  } catch (...) {
    limit = 50;
  }
  limit = std::clamp(limit, 1, 500);
  json array = json::array();
  for (const auto& row : state.db.list_interactions(limit)) {
    json item = {{"id", row.id},
                 {"kind", row.kind},
                 {"tag_a", row.tag_a},
                 {"tag_b", row.tag_b},
                 {"receiver_id", row.receiver_id},
                 {"created_at", row.created_at}};
    if (row.has_rssi_a) item["rssi_a"] = row.rssi_a;
    if (row.has_rssi_b) item["rssi_b"] = row.rssi_b;
    array.push_back(std::move(item));
  }
  return json_response({{"ok", true}, {"items", array}});
}

HttpResponse api_tags(AppState& state) {
  json array = json::array();
  for (const auto& row : state.db.list_tags()) {
    json item = {{"tag_id", row.tag_id}, {"label", row.label}, {"user_name", row.user_name}};
    if (row.user_id) item["user_id"] = *row.user_id;
    array.push_back(std::move(item));
  }
  return json_response({{"ok", true}, {"items", array}});
}

HttpResponse api_observations(AppState& state, const HttpRequest& request) {
  int limit = 500;
  try {
    limit = std::stoi(request.param("limit", "500"));
  } catch (...) {
    limit = 500;
  }
  limit = std::clamp(limit, 1, 5000);
  json array = json::array();
  for (const auto& row : state.db.observations(request.param("tag_id"), request.param("receiver_id"), limit)) {
    array.push_back({{"tag_id", row.tag_id},
                     {"receiver_id", row.receiver_id},
                     {"rssi", row.rssi},
                     {"ts_ms", row.ts_ms},
                     {"smoothed", row.smoothed},
                     {"distance_m", row.distance_m},
                     {"created_at", row.created_at}});
  }
  return json_response({{"ok", true}, {"items", array}});
}

HttpResponse api_observations_csv(AppState& state, const HttpRequest& request) {
  std::ostringstream csv;
  csv << "tag_id,receiver_id,rssi,ts_ms,smoothed,distance_m,created_at\n";
  for (const auto& row : state.db.observations(request.param("tag_id"), request.param("receiver_id"),
                                               5000)) {
    csv << row.tag_id << ',' << row.receiver_id << ',' << row.rssi << ',' << row.ts_ms << ','
        << fmt1(row.smoothed) << ',' << fmt1(row.distance_m) << ',' << row.created_at << '\n';
  }
  HttpResponse response = HttpResponse::text(csv.str());
  response.content_type = "text/csv; charset=utf-8";
  return response;
}

// Оконные агрегаты временного ряда: /api/v1/series?bucket_s=10&window_s=300
HttpResponse api_series(AppState& state, const HttpRequest& request) {
  int bucket_s = 10;
  int window_s = 300;
  int limit = 240;
  try {
    bucket_s = std::stoi(request.param("bucket_s", "10"));
    window_s = std::stoi(request.param("window_s", "300"));
    limit = std::stoi(request.param("limit", "240"));
  } catch (...) {
    bucket_s = 10;
    window_s = 300;
    limit = 240;
  }
  bucket_s = std::clamp(bucket_s, 1, 3600);
  window_s = std::clamp(window_s, 1, 86400);
  limit = std::clamp(limit, 1, 2000);

  const long long since_ms = (now_epoch() - window_s) * 1000LL;
  json array = json::array();
  for (const auto& point : state.db.series(request.param("tag_id"), request.param("receiver_id"),
                                          since_ms, bucket_s, limit)) {
    array.push_back({{"t_ms", point.bucket_ms},
                     {"samples", point.samples},
                     {"rssi_avg", point.rssi_avg},
                     {"smoothed_avg", point.smoothed_avg},
                     {"distance_m_avg", point.distance_avg}});
  }
  return json_response({{"ok", true}, {"bucket_s", bucket_s}, {"window_s", window_s}, {"items", array}});
}

HttpResponse api_signal(AppState& state, const HttpRequest& request) {
  const std::string tag = request.param("tag_id");
  const std::string receiver = request.param("receiver_id");
  if (tag.empty() || receiver.empty()) return json_error("tag_id and receiver_id required", 400);
  std::lock_guard<std::mutex> lock(state.filters_mu);
  const auto it = state.filters.find({tag, receiver});
  if (it == state.filters.end()) {
    return json_response({{"ok", true}, {"samples", 0}, {"smoothed", nullptr}});
  }
  return json_response({{"ok", true},
                        {"tag_id", tag},
                        {"receiver_id", receiver},
                        {"samples", it->second.samples()},
                        {"smoothed", it->second.smoothed()},
                        {"distance_m", it->second.distance_m(it->second.smoothed())}});
}
