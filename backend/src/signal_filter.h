#pragma once

#include <cstddef>
#include <deque>

// Настройки сглаживания и модели распространения сигнала.
struct SignalConfig {
  std::size_t median_window = 5;  // окно медианного фильтра, отсчётов
  double ema_alpha = 0.3;         // коэффициент EMA (0..1)
  double kalman_q = 0.5;          // шум процесса, дБ^2
  double kalman_r = 4.0;          // шум измерения, дБ^2
  double rssi_at_1m = -60.0;      // калибровка RSSI на 1 м
  double path_loss_n = 2.0;       // показатель затухания
};

// Каскад: медиана -> EMA -> 1D Калман. Даёт устойчивую оценку RSSI.
class SignalFilter {
 public:
  explicit SignalFilter(const SignalConfig& cfg = SignalConfig());

  double update(int rssi);                 // добавить отсчёт, вернуть сглаженное значение
  double accept_smoothed(double value, std::size_t samples);
  double smoothed() const { return smoothed_; }
  double distance_m(double rssi_db) const; // оценка расстояния по модели log-distance
  std::size_t samples() const { return samples_; }

 private:
  SignalConfig cfg_;
  std::deque<int> window_;
  double ema_ = 0.0;
  bool ema_init_ = false;
  double x_ = 0.0;
  double p_ = 1.0;
  bool kalman_init_ = false;
  double smoothed_ = 0.0;
  std::size_t samples_ = 0;
  bool external_ = false;
};
