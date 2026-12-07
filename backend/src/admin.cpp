#include "admin.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>

#include "state.h"
#include "util.h"

std::string users_fragment(AppState& state) {
  std::ostringstream out;
  const auto users = state.db.list_users();
  if (users.empty()) {
    return R"(<p class="empty">Пока никого. Добавьте первого участника.</p>)";
  }
  out << "<table><thead><tr><th>#</th><th>Имя</th><th>Email</th><th>Добавлен</th></tr></thead><tbody>";
  for (const auto& user : users) {
    out << "<tr><td class=\"num\">" << user.id << "</td><td><b>" << html_escape(user.name)
        << "</b></td><td class=\"muted\">" << (user.email.empty() ? "—" : html_escape(user.email))
        << "</td><td class=\"muted when\">" << html_escape(user.created_at) << "</td></tr>";
  }
  out << "</tbody></table>";
  return out.str();
}

std::string tags_fragment(AppState& state) {
  std::ostringstream out;
  const auto tags = state.db.list_tags();
  if (tags.empty()) {
    return R"(<p class="empty">Меток нет. Привяжите бейдж к участнику.</p>)";
  }
  out << "<table><thead><tr><th>Метка</th><th>Участник</th><th>Подпись</th><th></th></tr></thead><tbody>";
  for (const auto& row : tags) {
    const std::string tag = html_escape(row.tag_id);
    out << "<tr><td><code>" << tag << "</code></td><td>";
    if (row.user_id) {
      out << "<b>" << html_escape(row.user_name) << "</b>";
    } else {
      out << "<span class=\"muted\">не привязана</span>";
    }
    out << "</td><td class=\"muted\">" << (row.label.empty() ? "—" : html_escape(row.label))
        << "</td><td class=\"right\">";
    if (row.user_id) {
      const std::string vals =
          nlohmann::json{{"tag_id", row.tag_id}, {"user_id", "0"}}.dump();
      out << "<button class=\"ghost\" hx-post=\"/admin/bind\" hx-target=\"#tags\" "
             "hx-swap=\"innerHTML\" hx-vals=\"" << html_escape(vals)
          << "\">Отвязать</button>";
    }
    out << "</td></tr>";
  }
  out << "</tbody></table>";
  return out.str();
}

std::string stats_fragment(AppState& state) {
  const Stats stats = state.db.stats();
  const long long now = now_epoch();
  const long long age = stats.last_observation_ts > 0 ? now - stats.last_observation_ts : -1;

  std::ostringstream out;
  out << "<div class=\"kpi\"><span class=\"kpi-label\">Участники</span><b>" << stats.users
      << "</b><span class=\"kpi-sub\">контактов: " << stats.contacts << "</span></div>"
      << "<div class=\"kpi\"><span class=\"kpi-label\">Метки</span><b>" << stats.tags_bound
      << " <small>/ " << stats.tags << "</small></b><span class=\"kpi-sub\">привязано к людям</span></div>"
      << "<div class=\"kpi\"><span class=\"kpi-label\">События</span><b>" << stats.interactions
      << "</b><span class=\"kpi-sub\">обменов и визитов</span></div>"
      << "<div class=\"kpi\"><span class=\"kpi-label\">Наблюдения</span><b>" << stats.observations
      << "</b><span class=\"kpi-sub\">";
  if (age < 0) {
    out << "сигналов ещё не было";
  } else if (age < 60) {
    out << "последний сигнал " << age << " с назад";
  } else if (age < 3600) {
    out << "последний сигнал " << (age / 60) << " мин назад";
  } else {
    out << "последний сигнал " << (age / 3600) << " ч назад";
  }
  out << "</span></div>";
  return out.str();
}

std::string presence_fragment(AppState& state) {
  const auto rows = state.db.presence(now_epoch() - 30);
  if (rows.empty()) {
    return R"(<p class="empty">В зоне никого за последние 30 секунд.</p>)";
  }
  std::ostringstream out;
  out << "<div class=\"people\">";
  for (const auto& row : rows) {
    const long long age = now_epoch() - row.received_at;
    double quality = (row.smoothed + 90.0) * 2.0;
    quality = std::clamp(quality, 3.0, 100.0);
    const char* tone = quality >= 66.0 ? "good" : (quality >= 33.0 ? "mid" : "weak");
    const std::string who = row.user_name.empty() ? "гость" : row.user_name;

    out << "<article class=\"person " << tone << "\"><div class=\"who\"><b>" << html_escape(who)
        << "</b><span class=\"chips\"><code>" << html_escape(row.tag_id) << "</code><code>"
        << html_escape(row.receiver_id) << "</code></span></div>"
        << "<div class=\"sig\"><div class=\"meter\"><i style=\"width:" << static_cast<int>(quality)
        << "%\"></i></div><span class=\"dbm\">" << static_cast<int>(std::lround(row.smoothed))
        << " дБм</span></div>"
        << "<div class=\"dist\"><b>" << fmt1(row.distance_m) << " м</b><span class=\"muted\">"
        << age << " с назад</span></div></article>";
  }
  out << "</div>";
  return out.str();
}

std::string contacts_fragment(AppState& state) {
  std::ostringstream out;
  const auto contacts = state.db.list_contacts();
  if (contacts.empty()) {
    return R"(<p class="empty">Контактов пока нет. Они появятся после обмена бейджами.</p>)";
  }
  out << "<table><thead><tr><th>#</th><th>Участник A</th><th>Участник B</th><th>Когда</th></tr></thead><tbody>";
  for (const auto& row : contacts) {
    out << "<tr><td class=\"num\">" << row.id << "</td><td><b>" << html_escape(row.name_a)
        << "</b> <span class=\"muted\">#" << row.user_a << "</span></td><td><b>"
        << html_escape(row.name_b) << "</b> <span class=\"muted\">#" << row.user_b
        << "</span></td><td class=\"muted when\">" << html_escape(row.created_at) << "</td></tr>";
  }
  out << "</tbody></table>";
  return out.str();
}

std::string interactions_fragment(AppState& state) {
  std::ostringstream out;
  const auto rows = state.db.list_interactions(50);
  if (rows.empty()) {
    return R"(<p class="empty">Событий пока нет.</p>)";
  }
  out << "<table><thead><tr><th>Тип</th><th>Участники</th><th>Ресивер</th><th>RSSI</th>"
         "<th>Когда</th></tr></thead><tbody>";
  for (const auto& row : rows) {
    std::string kind_class = "k-other";
    if (row.kind == "exchange") kind_class = "k-exchange";
    else if (row.kind == "enter") kind_class = "k-enter";
    else if (row.kind == "leave") kind_class = "k-leave";
    else if (row.kind == "click") kind_class = "k-click";

    out << "<tr><td><span class=\"kind " << kind_class << "\">" << html_escape(row.kind)
        << "</span></td><td><code>" << html_escape(row.tag_a) << "</code>";
    if (!row.tag_b.empty()) out << " ↔ <code>" << html_escape(row.tag_b) << "</code>";
    out << "</td><td class=\"muted\">" << (row.receiver_id.empty() ? "—" : html_escape(row.receiver_id))
        << "</td><td class=\"num\">";
    if (row.has_rssi_a) out << row.rssi_a;
    if (row.has_rssi_b) out << " / " << row.rssi_b;
    out << "</td><td class=\"muted when\">" << html_escape(row.created_at) << "</td></tr>";
  }
  out << "</tbody></table>";
  return out.str();
}

HttpResponse admin_users(AppState& state, const HttpRequest& request) {
  if (request.method == "POST") {
    const std::string name = request.form("name");
    const std::string email = request.form("email");
    if (!name.empty()) {
      std::string err;
      state.db.create_user(name, email, err);
    }
  }
  return HttpResponse::html(users_fragment(state));
}

HttpResponse admin_bind(AppState& state, const HttpRequest& request) {
  if (request.method == "POST") {
    const std::string tag = request.form("tag_id");
    long user_id = 0;
    try {
      user_id = std::stol(request.form("user_id", "0"));
    } catch (...) {
      user_id = 0;
    }
    if (!tag.empty()) {
      std::string err;
      state.db.bind_tag(tag, user_id, request.form("label"), err);
    }
  }
  return HttpResponse::html(tags_fragment(state));
}
