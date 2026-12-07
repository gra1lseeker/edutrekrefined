#include "../src/signal_filter.h"

#include <cassert>
#include <cmath>
#include <iostream>

int main() {
  // Модель расстояния: 1 м при RSSI_1M, 10 м при -20 дБ от опорного.
  {
    SignalFilter filter;
    assert(std::fabs(filter.distance_m(-60.0) - 1.0) < 1e-6);
    assert(std::fabs(filter.distance_m(-80.0) - 10.0) < 1e-6);
    assert(std::fabs(filter.distance_m(-40.0) - 0.1) < 1e-6);
  }

  // Сглаживание: шумный ряд не выходит за пределы входных значений.
  {
    SignalConfig cfg;
    cfg.median_window = 3;
    cfg.ema_alpha = 0.5;
    SignalFilter filter(cfg);
    double smoothed = 0.0;
    for (int i = 0; i < 30; ++i) {
      const int rssi = (i % 2 == 0) ? -80 : -60;
      smoothed = filter.update(rssi);
      assert(smoothed >= -80.0 - 1e-9 && smoothed <= -60.0 + 1e-9);
    }
    assert(filter.samples() == 30);
  }

  // Одиночный выброс гасится медианой, серия выбросов — сдвигает оценку.
  {
    SignalConfig cfg;
    cfg.median_window = 5;
    cfg.ema_alpha = 0.3;
    cfg.kalman_q = 0.1;
    cfg.kalman_r = 8.0;
    SignalFilter filter(cfg);
    for (int i = 0; i < 20; ++i) filter.update(-70);
    const double before = filter.smoothed();
    const double after_spike = filter.update(-30);
    assert(std::fabs(after_spike - before) < 1e-9);  // медиана окна не изменилась

    double after = after_spike;
    for (int i = 0; i < 10; ++i) after = filter.update(-30);
    assert(after > before + 5.0);  // устойчивый сдвиг фильтр отслеживает
    assert(after < -30.0);         // но не мгновенно
  }

  // Монотонность: стабильный вход сходится к своему значению.
  {
    SignalFilter filter;
    for (int i = 0; i < 40; ++i) filter.update(-55);
    assert(std::fabs(filter.smoothed() - (-55.0)) < 0.5);
  }

  std::cout << "signal tests: OK\n";
  return 0;
}