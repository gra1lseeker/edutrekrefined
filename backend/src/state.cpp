#include "state.h"

#include <fstream>

void append_journal(AppState& state, const nlohmann::json& record) {
  std::lock_guard<std::mutex> lock(state.log_mu);
  if (state.log_path.empty()) return;
  std::ofstream out(state.log_path, std::ios::app);
  if (!out) return;
  out << record.dump() << '\n';
}
