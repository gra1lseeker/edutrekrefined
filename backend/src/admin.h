#pragma once

// HTML-фрагменты дашборда (серверный рендер для HTMX).

#include <string>

#include "http.h"

struct AppState;

std::string users_fragment(AppState& state);
std::string tags_fragment(AppState& state);
std::string stats_fragment(AppState& state);
std::string presence_fragment(AppState& state);
std::string contacts_fragment(AppState& state);
std::string interactions_fragment(AppState& state);

HttpResponse admin_users(AppState& state, const HttpRequest& request);
HttpResponse admin_bind(AppState& state, const HttpRequest& request);
