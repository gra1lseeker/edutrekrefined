#!/usr/bin/env python3
"""Мост EduTrek от строк USB Serial до API наблюдений и событий."""

from __future__ import annotations

import argparse
from collections import OrderedDict
from dataclasses import dataclass
import json
import sys
import time
import urllib.error
import urllib.request

from rssi_filter import MODES, FilterConfig, RssiFilter

OBSERVATIONS = "/api/v1/observations"
EVENTS = "/api/v1/events"
UINT32_MASK = (1 << 32) - 1
MAX_RECEIVERS = 64
MAX_STREAMS = 1024


def post(api: str, path: str, payload: dict, timeout: float = 2.0) -> bool:
    data = json.dumps(payload).encode()
    req = urllib.request.Request(
        api + path, data=data, headers={"Content-Type": "application/json"}, method="POST"
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as response:
            response.read()
        return True
    except (urllib.error.URLError, TimeoutError) as exc:
        print(f"  ! POST {path} failed: {exc}", file=sys.stderr)
        return False


@dataclass
class ReceiverClock:
    uptime_ms: int
    epoch_ms: int
    continuous: bool = False


class ReceiverBridge:
    def __init__(self, config: FilterConfig | None, now_ms=None):
        self.config = config
        self.now_ms = now_ms if now_ms is not None else lambda: time.time_ns() // 1_000_000
        self.clocks: OrderedDict[str, ReceiverClock] = OrderedDict()
        self.filters: OrderedDict[tuple[str, str], RssiFilter] = OrderedDict()

    def reset_receiver(self, receiver: str) -> None:
        self.clocks.pop(receiver, None)
        for key in list(self.filters):
            if key[0] == receiver:
                del self.filters[key]

    def _clock(self, receiver: str, uptime_ms: int) -> ReceiverClock:
        clock = self.clocks.get(receiver)
        if clock is not None:
            elapsed = (uptime_ms - clock.uptime_ms) & UINT32_MASK
            if elapsed < 1 << 31:
                clock.uptime_ms = uptime_ms
                clock.epoch_ms += elapsed
                self.clocks.move_to_end(receiver)
                return clock
            self.reset_receiver(receiver)

        if len(self.clocks) == MAX_RECEIVERS:
            self.reset_receiver(next(iter(self.clocks)))
        clock = ReceiverClock(uptime_ms, self.now_ms())
        self.clocks[receiver] = clock
        return clock

    def parse_line(self, line: str) -> list[tuple[str, dict]]:
        parts = [part.strip() for part in line.split(",")]
        kind = parts[0]
        if kind == "BOOT" and len(parts) == 2:
            self.reset_receiver(parts[1])
            return []
        if kind == "CONTACT_EXCHANGE" and len(parts) >= 5 and all(parts[1:3]) and parts[4]:
            return [(EVENTS, {"kind": "exchange", "tag_a": parts[1],
                              "tag_b": parts[2], "receiver_id": parts[4]})]
        if kind == "LEAVE" and len(parts) >= 4 and all(parts[1:3]):
            return [(EVENTS, {"kind": "leave", "tag_a": parts[2], "receiver_id": parts[1]})]
        if kind not in ("OBS", "ENTER", "CLICK_SEEN") or len(parts) < 5:
            return []
        receiver, tag = parts[1:3]
        if not receiver or not tag:
            return []
        stamp, reading = (parts[3], parts[4]) if kind == "OBS" else (parts[4], parts[3])
        try:
            uptime_ms, rssi = int(stamp), int(reading)
        except ValueError:
            return []
        if not (0 <= uptime_ms <= UINT32_MASK and -127 <= rssi <= 20):
            return []

        clock = self._clock(receiver, uptime_ms)
        calls = []
        if kind == "OBS" or not clock.continuous:
            payload = {"tag_id": tag, "receiver_id": receiver, "rssi": rssi, "ts_ms": clock.epoch_ms}
            if self.config is not None:
                key = (receiver, tag)
                filter_state = self.filters.pop(key, None)
                if filter_state is None:
                    if len(self.filters) == MAX_STREAMS:
                        self.filters.popitem(last=False)
                    filter_state = RssiFilter(self.config)
                self.filters[key] = filter_state
                smoothed = filter_state.update(rssi, clock.epoch_ms)
                payload["filter"] = {
                    "mode": self.config.mode, "smoothed": round(smoothed, 3),
                    "samples": filter_state.samples,
                }
            calls.append((OBSERVATIONS, payload))

        if kind == "OBS":
            clock.continuous = True
        else:
            calls.append((EVENTS, {"kind": "enter" if kind == "ENTER" else "click",
                                   "tag_a": tag, "receiver_id": receiver, "rssi_a": rssi}))
        return calls


def handle_line(bridge: ReceiverBridge, api: str, line: str, dry_run: bool) -> tuple[int, int]:
    calls = bridge.parse_line(line)
    failed = 0
    for path, payload in calls:
        if dry_run:
            print(f"  -> {path} {json.dumps(payload, ensure_ascii=False)}")
        elif not post(api, path, payload):
            failed += 1
    return len(calls), failed


def replay(args, config: FilterConfig | None) -> int:
    bridge = ReceiverBridge(config)
    sent = failed = 0
    with open(args.replay, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            requests, errors = handle_line(bridge, args.api, line, args.dry_run)
            sent += requests
            failed += errors
    print(f"replay done: {sent} request(s), {failed} failure(s)")
    return 1 if failed else 0


def read_serial(args, config: FilterConfig | None) -> int:
    try:
        import serial
    except ImportError:
        print("pyserial is required: install firmware/requirements.txt", file=sys.stderr)
        return 2

    print(f"bridge: {args.port} @ {args.baud} -> {args.api}")
    try:
        while True:
            try:
                with serial.Serial(args.port, args.baud, timeout=1) as port:
                    bridge = ReceiverBridge(config)
                    print(f"connected: {args.port}")
                    pending = bytearray()
                    discard = False
                    while True:
                        raw = port.readline(256)
                        if not raw:
                            continue
                        complete = raw.endswith(b"\n")
                        if discard or len(pending) + len(raw) > 256:
                            pending.clear()
                            discard = not complete
                            continue
                        pending.extend(raw)
                        if not complete:
                            continue
                        line = pending.decode("utf-8", errors="replace").strip()
                        pending.clear()
                        if args.verbose:
                            print(f"< {line}")
                        handle_line(bridge, args.api, line, args.dry_run)
            except serial.SerialException as exc:
                print(f"serial: {exc}; retry in 2s", file=sys.stderr)
                time.sleep(2)
    except KeyboardInterrupt:
        print("\nstopped")
        return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--api", default="http://127.0.0.1:8080")
    parser.add_argument("--port", default="/dev/ttyACM2")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--mode", choices=MODES, default=FilterConfig.mode)
    parser.add_argument("--window", type=int, default=FilterConfig.window)
    parser.add_argument("--tau-ms", type=int, default=FilterConfig.tau_ms)
    parser.add_argument("--reset-ms", type=int, default=FilterConfig.reset_ms)
    parser.add_argument("--backend-filter", action="store_true", help="использовать прежний фильтр сервера")
    parser.add_argument("--replay", help="файл лога вместо живого порта")
    parser.add_argument("--dry-run", action="store_true", help="только печатать запросы")
    parser.add_argument("--verbose", action="store_true", help="печатать входящие строки")
    args = parser.parse_args()
    try:
        config = None if args.backend_filter else FilterConfig(args.mode, args.window, args.tau_ms, args.reset_ms)
    except ValueError as exc:
        parser.error(str(exc))
    return replay(args, config) if args.replay else read_serial(args, config)


if __name__ == "__main__":
    sys.exit(main())
