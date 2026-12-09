#include "signal_filter.h"

#include <algorithm>
#include <cmath>
#include <vector>

SignalFilter::SignalFilter(const SignalConfig& cfg) : cfg_(cfg) {
  if (cfg_.median_window < 1) cfg_.median_window = 1;
  if (cfg_.ema_alpha < 0.01) cfg_.ema_alpha = 0.01;
  if (cfg_.ema_alpha > 1.0) cfg_.ema_alpha = 1.0;
  if (cfg_.kalman_q < 0.0) cfg_.kalman_q = 0.0;
  if (cfg_.kalman_r <= 0.0) cfg_.kalman_r = 1.0;
  if (cfg_.path_loss_n < 0.5) cfg_.path_loss_n = 0.5;
}

double SignalFilter::update(int rssi) {
  if (external_) *this = SignalFilter(cfg_);
  window_.push_back(rssi);
  while (window_.size() > cfg_.median_window) window_.pop_front();

  std::vector<int> values(window_.begin(), window_.end());
  std::sort(values.begin(), values.end());
  double median;
  const std::size_t n = values.size();
  if (n % 2 == 1) {
    median = static_cast<double>(values[n / 2]);
  } else {
    median = (static_cast<double>(values[n / 2 - 1]) + values[n / 2]) / 2.0;
  }

  if (!ema_init_) {
    ema_ = median;
    ema_init_ = true;
  } else {
    ema_ = cfg_.ema_alpha * median + (1.0 - cfg_.ema_alpha) * ema_;
  }

  if (!kalman_init_) {
    x_ = ema_;
    p_ = 1.0;
    kalman_init_ = true;
  } else {
    p_ += cfg_.kalman_q;
    const double k = p_ / (p_ + cfg_.kalman_r);
    x_ += k * (ema_ - x_);
    p_ *= (1.0 - k);
  }

  smoothed_ = x_;
  ++samples_;
  return smoothed_;
}

double SignalFilter::accept_smoothed(double value, std::size_t samples) {
  smoothed_ = value;
  samples_ = samples;
  external_ = true;
  return smoothed_;
}

double SignalFilter::distance_m(double rssi_db) const {
  const double exponent = (cfg_.rssi_at_1m - rssi_db) / (10.0 * cfg_.path_loss_n);
  double distance = std::pow(10.0, exponent);
  if (distance < 0.05) distance = 0.05;
  if (distance > 50.0) distance = 50.0;
  return distance;
}
