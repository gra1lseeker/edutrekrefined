#!/usr/bin/env python3
"""EduTrek MVP: сервер определения стола по измерениям RSSI от нескольких приёмников.

Наблюдения от приёмников — строки вида:
    OBS,<receiver_id>,<millis>,<rssi>
например:
    OBS,R01,12345,-71
    OBS,R02,12387,-84

Источники:
    python3 edutrek_server.py stdin                 # читает строки из stdin
    python3 edutrek_server.py replay FILE.csv       # воспроизводит CSV (receiver,ms,rssi)
    python3 edutrek_server.py serial PORT [--baud N]
    python3 edutrek_server.py udp [--port N]

Вывод (печатается только при смене решения):
    DECIDE,<tag>,<table>,<confidence>,<delta_db>,<now_ms>
    UNDECIDED,<tag>,<reason>,<now_ms>
При --verbose дополнительно печатаются все RECV-строки.
"""

from __future__ import annotations

import argparse
import csv
import math
import socket
import sys
import threading
import time
from dataclasses import dataclass
from typing import Dict, List, Optional, TextIO

PROTOCOL_VERSION = "1"
DEFAULT_RECEIVER_TO_TABLE: Dict[str, str] = {"R01": "T1", "R02": "T2"}


@dataclass
class Observation:
    receiver: str
    ms: int
    rssi: int
    tag: Optional[str] = None


@dataclass
class Decision:
    tag: str
    table: Optional[str]
    confidence: float
    delta_db: float
    ms: int
    reason: str = ""


class PositionEngine:
    """Сравнивает сглаженные RSSI от нескольких приёмников и выбирает стол.

    Логика (по handoff):
    - медиана RSSI по окну window_ms для каждого приёмника;
    - лучший приёмник должен опережать второй минимум на min_delta_db;
    - решение считается принятым после stable_windows последовательных окон;
    - если нет данных ни по одному приёмнику — unresolved;
    - если данных недостаточно/сигнал спорный — undecided (не назначаем случайный стол).
    """

    def __init__(
        self,
        receiver_to_table: Optional[Dict[str, str]] = None,
        window_ms: int = 2500,
        min_delta_db: float = 3.0,
        stable_windows: int = 3,
        tag: str = "TAG",
        now_ms: Optional[callable] = None,
    ) -> None:
        self.receiver_to_table = receiver_to_table or dict(DEFAULT_RECEIVER_TO_TABLE)
        self.window_ms = max(100, window_ms)
        self.min_delta_db = min_delta_db
        self.stable_windows = max(1, stable_windows)
        self.tag = tag
        self._now_ms = now_ms or (lambda: int(time.monotonic() * 1000))

        # tag -> receiver -> {bucket_start_ms: [rssi,...]}
        self._history: Dict[str, Dict[str, Dict[int, List[int]]]] = {}
        self._stable: Dict[str, int] = {}
        self._last_decided: Dict[str, str] = {}
        self._last_stable_bucket: Dict[str, int] = {}

    def _bucket(self, ms: int) -> int:
        return ms // self.window_ms

    def _add(self, tag: str, receiver: str, rssi: int, ms: int) -> None:
        hist = self._history.setdefault(tag, {})
        samples = hist.setdefault(receiver, {})
        bucket = self._bucket(ms) * self.window_ms
        samples.setdefault(bucket, []).append(rssi)
        buckets = sorted(samples)
        while len(buckets) > 64:  # защита памяти: не более 64 окон на приёмник
            del samples[buckets[0]]
            buckets = buckets[1:]

    @staticmethod
    def _median(values: List[int]) -> float:
        ordered = sorted(values)
        n = len(ordered)
        if n % 2 == 1:
            return float(ordered[n // 2])
        return (ordered[n // 2 - 1] + ordered[n // 2]) / 2.0

    def medians_for(self, tag: str, now_ms: int) -> Dict[str, float]:
        """Медианы последнего закрытого окна (окно, закончившееся до now_ms).

        Если самое свежее окно с данными закончилось больше чем 2 окна назад,
        считаем сигнал устаревшим и возвращаем пустой словарь (no_data).
        """
        hist = self._history.get(tag, {})
        result: Dict[str, float] = {}
        current_bucket = self._bucket(now_ms)
        for receiver, samples in hist.items():
            # берём самое позднее окно, строго меньшее текущего
            candidates = [b for b in samples if b < current_bucket * self.window_ms]
            if not candidates:
                continue
            last_bucket = max(candidates)
            if now_ms - (last_bucket + self.window_ms) > 2 * self.window_ms:
                continue
            result[receiver] = self._median(samples[last_bucket])
        return result

    def _confidence(self, delta_db: float) -> float:
        return 1.0 / (1.0 + math.exp(-(delta_db - self.min_delta_db) / 1.5))

    def observe(self, obs: Observation) -> Optional[Decision]:
        tag = obs.tag or self.tag
        self._add(tag, obs.receiver, obs.rssi, obs.ms)
        medians = self.medians_for(tag, obs.ms)
        if not medians:
            return self._emit(tag, Decision(tag=tag, table=None, confidence=0.0,
                                            delta_db=0.0, ms=obs.ms, reason="no_data"))
        best_receiver, best_db = max(medians.items(), key=lambda kv: kv[1])
        others = [v for r, v in medians.items() if r != best_receiver]
        second_db = max(others) if others else -127.0
        delta = best_db - second_db
        table = self.receiver_to_table.get(best_receiver)
        confidence = self._confidence(delta)

        stable = self._stable.get(tag, 0)
        # Считаем стабильность по закрытым окнам, а не по каждому пакету:
        # одинаковый RSSI в пределах одного окна не должен накручивать счётчик.
        bucket = self._bucket(obs.ms) * self.window_ms
        last_bucket = self._last_stable_bucket.get(tag, -1)
        if bucket != last_bucket:
            if table is not None and delta >= self.min_delta_db:
                stable += 1
            else:
                stable = 0
            self._last_stable_bucket[tag] = bucket
        self._stable[tag] = stable

        if stable >= self.stable_windows:
            return self._emit(tag, Decision(tag=tag, table=table, confidence=confidence,
                                            delta_db=delta, ms=obs.ms, reason="stable"))
        return self._emit(tag, Decision(tag=tag, table=None, confidence=confidence,
                                        delta_db=delta, ms=obs.ms, reason="awaiting_confirmation"))

    def _emit(self, tag: str, decision: Decision) -> Optional[Decision]:
        """Печатает решение только при смене состояния (не спамит)."""
        key = decision.table if decision.table else ("UNDECIDED:" + decision.reason)
        prev = self._last_decided.get(tag)
        if key == prev:
            return None
        self._last_decided[tag] = key
        return decision


def parse_obs_line(line: str) -> Optional[Observation]:
    line = line.strip()
    if not line:
        return None
    if line.startswith("OBS,"):
        parts = line.split(",")
        if len(parts) >= 5:
            receiver, tag, ms_s, rssi_s = parts[1], parts[2], parts[3], parts[4]
        elif len(parts) >= 4:
            receiver, tag, ms_s, rssi_s = parts[1], None, parts[2], parts[3]
        else:
            return None
    else:
        parts = line.split(",")
        if len(parts) != 3:
            return None
        receiver, tag, ms_s, rssi_s = parts[0], None, parts[1], parts[2]
    try:
        ms = int(ms_s)
        rssi = int(rssi_s)
    except ValueError:
        return None
    if not receiver or rssi < -127 or rssi > 20:
        return None
    return Observation(receiver=receiver, ms=ms, rssi=rssi, tag=tag or None)


def show(decision: Optional[Decision], verbose: bool) -> None:
    if decision is None:
        return
    if decision.table:
        print(f"DECIDE,{decision.tag},{decision.table},{decision.confidence:.2f},"
              f"{decision.delta_db:.1f},{decision.ms}", flush=True)
    else:
        print(f"UNDECIDED,{decision.tag},{decision.reason},{decision.ms}", flush=True)


def run_stream(stream: TextIO, engine: PositionEngine, verbose: bool = False) -> None:
    for line in stream:
        obs = parse_obs_line(line)
        if obs is None:
            continue
        if verbose:
            print(f"RECV,{obs.receiver},{obs.rssi},{obs.ms}", flush=True)
        show(engine.observe(obs), verbose)


def run_udp(port: int, engine: PositionEngine, verbose: bool = False) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", port))
    print(f"LISTEN,udp,{port}", flush=True)
    while True:
        data, _ = sock.recvfrom(2048)
        for line in data.decode("utf-8", errors="replace").splitlines():
            obs = parse_obs_line(line)
            if obs is None:
                continue
            if verbose:
                print(f"RECV,{obs.receiver},{obs.rssi},{obs.ms}", flush=True)
            show(engine.observe(obs), verbose)


def run_serials(ports: List[str], baud: int, engine: PositionEngine, verbose: bool = False) -> None:
    """Читает несколько последовательных портов одновременно в один движок."""
    import queue as _queue
    import serial  # type: ignore

    lines: "_queue.Queue[str]" = _queue.Queue()

    def reader(port: str) -> None:
        ser = serial.Serial(port, baud, timeout=0.2)
        print(f"LISTEN,serial,{port}", flush=True)
        buf = ""
        while True:
            chunk = ser.read(4096)
            if not chunk:
                continue
            buf += chunk.decode("utf-8", errors="replace")
            while "\n" in buf:
                line, buf = buf.split("\n", 1)
                lines.put(line.strip())

    for port in ports:
        threading.Thread(target=reader, args=(port,), daemon=True).start()

    while True:
        line = lines.get()
        obs = parse_obs_line(line)
        if obs is None:
            continue
        if verbose:
            print(f"RECV,{obs.receiver},{obs.rssi},{obs.ms}", flush=True)
        show(engine.observe(obs), verbose)


def run_replay(path: str, engine: PositionEngine, fast: bool = False, verbose: bool = False) -> None:
    rows: List[Observation] = []
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            try:
                receiver = row["receiver"].strip()
                ms = int(row["ms"])
                rssi = int(row["rssi"])
            except (KeyError, ValueError):
                continue
            rows.append(Observation(receiver=receiver, ms=ms, rssi=rssi))

    started = time.monotonic()
    last_ms: Optional[int] = None
    for obs in rows:
        if not fast and last_ms is not None:
            delta = min(0.1, (obs.ms - last_ms) / 1000.0)
            if delta > 0:
                time.sleep(delta)
        last_ms = obs.ms
        if verbose:
            print(f"RECV,{obs.receiver},{obs.rssi},{obs.ms}", flush=True)
        show(engine.observe(obs), verbose)
    print(f"REPLAY_END,{len(rows)},{time.monotonic() - started:.2f}", flush=True)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    def add_common(p: argparse.ArgumentParser) -> None:
        p.add_argument("--window-ms", type=int, default=2500)
        p.add_argument("--min-delta", type=float, default=3.0)
        p.add_argument("--stable-windows", type=int, default=3)
        p.add_argument("--tag", default="TAG")
        p.add_argument("--tables", default="", help="приёмник:стол через запятую, напр. R01:T1,R02:T2")
        p.add_argument("--verbose", action="store_true")

    p_stdin = sub.add_parser("stdin")
    add_common(p_stdin)

    p_replay = sub.add_parser("replay")
    add_common(p_replay)
    p_replay.add_argument("file")
    p_replay.add_argument("--fast", action="store_true")

    p_serial = sub.add_parser("serial")
    add_common(p_serial)
    p_serial.add_argument("ports", nargs="+", help="один или несколько портов, напр. /dev/ttyACM0 /dev/ttyACM1")
    p_serial.add_argument("--baud", type=int, default=115200)

    p_udp = sub.add_parser("udp")
    add_common(p_udp)
    p_udp.add_argument("--port", type=int, default=9000)
    return parser


def make_engine(args: argparse.Namespace) -> PositionEngine:
    receiver_to_table: Optional[Dict[str, str]] = None
    if args.tables:
        receiver_to_table = {}
        for item in args.tables.split(","):
            r, _, t = item.partition(":")
            receiver_to_table[r.strip()] = t.strip()
    return PositionEngine(
        receiver_to_table=receiver_to_table,
        window_ms=args.window_ms,
        min_delta_db=args.min_delta,
        stable_windows=args.stable_windows,
        tag=args.tag,
    )


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    engine = make_engine(args)
    print(f"PROTOCOL,{PROTOCOL_VERSION}", flush=True)

    if args.command == "stdin":
        run_stream(sys.stdin, engine, verbose=args.verbose)
    elif args.command == "replay":
        run_replay(args.file, engine, fast=args.fast, verbose=args.verbose)
    elif args.command == "serial":
        run_serials(args.ports, args.baud, engine, verbose=args.verbose)
    elif args.command == "udp":
        run_udp(args.port, engine, verbose=args.verbose)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)