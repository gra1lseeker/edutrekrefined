#pragma once

// REST API v1: телеметрия, события, чтение данных.

#include <string>

#include "http.h"

struct AppState;
struct HttpRequest;

HttpResponse api_health(AppState& state);
HttpResponse api_stats(AppState& state);
HttpResponse api_observation(AppState& state, const HttpRequest& request);
HttpResponse api_event(AppState& state, const HttpRequest& request);
HttpResponse api_presence(AppState& state, const HttpRequest& request);
HttpResponse api_users(AppState& state, const HttpRequest& request);
HttpResponse api_contacts(AppState& state);
HttpResponse api_interactions(AppState& state, const HttpRequest& request);
HttpResponse api_tags(AppState& state);
HttpResponse api_observations(AppState& state, const HttpRequest& request);
HttpResponse api_observations_csv(AppState& state, const HttpRequest& request);
HttpResponse api_series(AppState& state, const HttpRequest& request);
HttpResponse api_signal(AppState& state, const HttpRequest& request);
