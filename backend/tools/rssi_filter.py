"""Causal RSSI filters for a single pair of receiver and tag."""

from __future__ import annotations

import math
from collections import deque
from dataclasses import dataclass
from statistics import median

MODES = ("mean", "median", "ema", "hampel-ema", "kalman")


@dataclass(frozen=True)
class FilterConfig:
    mode: str = "median"
    window: int = 5
    tau_ms: int = 450
    reset_ms: int = 4000

    def __post_init__(self):
        if self.mode not in MODES:
            raise ValueError(f"unknown RSSI mode: {self.mode}")
        if not 3 <= self.window <= 101:
            raise ValueError("window must be in 3..101")
        if self.tau_ms <= 0 or self.reset_ms <= 0:
            raise ValueError("tau-ms and reset-ms must be positive")


class RssiFilter:
    def __init__(self, config: FilterConfig):
        self.config = config
        self.window: deque[int] = deque(maxlen=config.window)
        self.last_ms: int | None = None
        self.samples = 0
        self.value = 0.0
        self.variance = 16.0

    def update(self, rssi: int, ts_ms: int) -> float:
        if not -127 <= rssi <= 20:
            raise ValueError("RSSI outside -127..20 dBm")
        elapsed = ts_ms - self.last_ms if self.last_ms is not None else -1
        if elapsed < 0 or elapsed >= self.config.reset_ms:
            self.samples = 0
            self.window.clear()
            self.value = float(rssi)
            self.variance = 16.0

        mode = self.config.mode
        dt_ms = max(elapsed, 1)
        if mode == "hampel-ema" and len(self.window) >= 3:
            center = median(self.window)
            mad = median(abs(sample - center) for sample in self.window)
            limit = max(6.0, 3.0 * 1.4826 * mad)
            adjusted = center if abs(rssi - center) > limit else rssi
        else:
            adjusted = rssi

        # Keep raw samples in the window so a sustained step becomes the new center.
        self.window.append(rssi)
        if mode == "mean":
            self.value = sum(self.window) / len(self.window)
        elif mode == "median":
            self.value = float(median(self.window))
        elif self.samples and mode == "kalman":
            self.variance += 4.0 * dt_ms / 1000.0
            gain = self.variance / (self.variance + 16.0)
            self.value += gain * (rssi - self.value)
            self.variance *= 1.0 - gain
        elif self.samples:
            alpha = -math.expm1(-dt_ms / self.config.tau_ms)
            self.value += alpha * (adjusted - self.value)

        self.samples += 1
        self.last_ms = ts_ms
        return self.value
