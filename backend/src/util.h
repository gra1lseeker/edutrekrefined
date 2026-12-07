#pragma once

// Общие мелкие помощники для API и HTML-рендера.

#include <nlohmann/json.hpp>

#include <ctime>
#include <iomanip>
#include <sstream>
#include <string>

#include "http.h"

inline long long now_epoch() { return static_cast<long long>(std::time(nullptr)); }

inline std::string html_escape(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out.push_back(c);
    }
  }
  return out;
}

inline std::string fmt1(double value) {
  std::ostringstream text;
  text << std::fixed << std::setprecision(1) << value;
  return text.str();
}

inline HttpResponse json_response(const nlohmann::json& value, int status = 200) {
  return HttpResponse::json(value.dump(), status);
}

inline HttpResponse json_error(const std::string& message, int status) {
  return json_response({{"ok", false}, {"error", message}}, status);
}

inline nlohmann::json parse_body(const HttpRequest& request) {
  if (request.body.empty()) return nlohmann::json::object();
  return nlohmann::json::parse(request.body);
}
