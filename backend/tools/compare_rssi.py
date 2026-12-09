#!/usr/bin/env python3
"""Compare causal RSSI filters on deterministic synthetic BLE traces."""

import argparse
import math
import random

from rssi_filter import MODES, FilterConfig, RssiFilter

STEP_MS = 15_000


def make_trace(seed):
    rng = random.Random(seed)
    ts_ms = 0
    while ts_ms < 2 * STEP_MS:
        truth = -82 if ts_ms < STEP_MS else -61
        if not (7000 <= ts_ms < 12_000) and rng.random() >= 0.14:
            spike = rng.choice((-22, 18)) if rng.random() < 0.08 else 0
            raw = round(truth + rng.gauss(0, 3) + spike)
            yield ts_ms, truth, raw
        ts_ms += rng.randint(150, 350)


def scores(mode, traces):
    squared_errors = []
    switch_delays = []
    for trace in traces:
        smoother = RssiFilter(FilterConfig(mode)) if mode != "raw" else None
        streak = 0
        delay = None
        for ts_ms, truth, raw in trace:
            value = smoother.update(raw, ts_ms) if smoother else raw
            if (2000 <= ts_ms < 7000 or 14_000 <= ts_ms < STEP_MS or
                    STEP_MS + 3000 <= ts_ms):
                squared_errors.append((value - truth) ** 2)
            if ts_ms >= STEP_MS and delay is None:
                streak = streak + 1 if value >= -70 else 0
                if streak == 3:
                    delay = (ts_ms - STEP_MS) / 1000
        switch_delays.append(delay)
    rmse = math.sqrt(sum(squared_errors) / len(squared_errors))
    observed = [value for value in switch_delays if value is not None]
    delay = sum(observed) / len(observed) if observed else float("nan")
    return rmse, delay, len(observed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--traces", type=int, default=128)
    args = parser.parse_args()
    if args.traces < 1:
        parser.error("--traces must be positive")
    traces = [list(make_trace(seed)) for seed in range(args.traces)]
    print(f"{'mode':<12} {'steady RMSE dB':>14} {'enter delay s':>14} {'entered':>10}")
    for mode in ("raw", *MODES):
        rmse, delay, entered = scores(mode, traces)
        print(f"{mode:<12} {rmse:14.2f} {delay:14.2f} {entered:>4}/{args.traces:<5}")


if __name__ == "__main__":
    main()
