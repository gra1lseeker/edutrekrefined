#pragma once

// Состояние процесса: БД, фильтры сигнала, Redis и журнал.

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "db.h"
#include "redis.h"
#include "signal_filter.h"

struct AppState {
  Database db;
  SignalConfig signal_cfg;

  std::mutex filters_mu;
  std::map<std::pair<std::string, std::string>, SignalFilter> filters;

  std::mutex redis_mu;
  RedisClient redis;
  std::atomic<bool> redis_ok{false};

  // JSON-журнал (JSONL) всего, что пришло от ресиверов: наблюдений и событий.
  std::mutex log_mu;
  std::string log_path;
};

// Журнал не должен ронять обработчик: ошибки записи молча игнорируются.
void append_journal(AppState& state, const nlohmann::json& record);
