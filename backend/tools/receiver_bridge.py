#!/usr/bin/env python3
"""Мост: строки ресивера EduTrek -> HTTP API бэкенда.

Читает последовательный порт (или готовый лог через --replay) и превращает
строки прошивки в наблюдения RSSI и события взаимодействия:

    ENTER,S01,T02,-77,100689          -> observation + event kind="enter"
    CLICK_SEEN,S01,T02,-79,95624      -> observation + event kind="click"
    CONTACT_EXCHANGE,T01,T02,95624,S01 -> event kind="exchange"
    LEAVE,S01,T02,99273               -> event kind="leave"
    READY,...                         -> игнорируется

Примеры:
    .venv/bin/python tools/receiver_bridge.py --port /dev/ttyACM2
    .venv/bin/python tools/receiver_bridge.py --replay ../EduTrek_Badge_Final/stand.log
    python3 tools/receiver_bridge.py --replay log.txt --dry-run

Скрипт не падает при обрыве порта: переподключается и продолжает читать.
Сетевые ошибки печатаются, но не останавливают обработку.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
import urllib.error
import urllib.request


def post(api: str, path: str, payload: dict, timeout: float = 2.0) -> None:
    data = json.dumps(payload).encode()
    req = urllib.request.Request(
        api + path, data=data, headers={"Content-Type": "application/json"}, method="POST"
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as response:
            response.read()
    except (urllib.error.URLError, TimeoutError) as exc:
        print(f"  ! POST {path} failed: {exc}", file=sys.stderr)


def parse_line(line: str):
    """Возвращает список (path, payload) для одной строки прошивки."""
    parts = [p.strip() for p in line.strip().split(",")]
    if not parts or not parts[0]:
        return []

    kind = parts[0]

    if kind in ("ENTER", "CLICK_SEEN") and len(parts) >= 5:
        receiver, tag, rssi, ts_ms = parts[1], parts[2], parts[3], parts[4]
        try:
            rssi_value = int(rssi)
            ts_value = int(ts_ms)
        except ValueError:
            return []
        return [
            ("/api/v1/observations",
             {"tag_id": tag, "receiver_id": receiver, "rssi": rssi_value, "ts_ms": ts_value}),
            ("/api/v1/events",
             {"kind": "enter" if kind == "ENTER" else "click", "tag_a": tag,
              "receiver_id": receiver, "rssi_a": rssi_value}),
        ]

    if kind == "CONTACT_EXCHANGE" and len(parts) >= 5:
        tag_a, tag_b, ts_ms, receiver = parts[1], parts[2], parts[3], parts[4]
        return [
            ("/api/v1/events",
             {"kind": "exchange", "tag_a": tag_a, "tag_b": tag_b, "receiver_id": receiver}),
        ]

    if kind == "LEAVE" and len(parts) >= 4:
        receiver, tag, ts_ms = parts[1], parts[2], parts[3]
        return [("/api/v1/events", {"kind": "leave", "tag_a": tag, "receiver_id": receiver})]

    return []


def handle_line(api: str, line: str, dry_run: bool) -> int:
    calls = parse_line(line)
    for path, payload in calls:
        if dry_run:
            print(f"  -> {path} {json.dumps(payload, ensure_ascii=False)}")
        else:
            post(api, path, payload)
    return len(calls)


def replay(args) -> int:
    sent = 0
    with open(args.replay, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            sent += handle_line(args.api, line, args.dry_run)
    print(f"replay done: {sent} request(s)")
    return 0


def read_serial(args) -> int:
    try:
        import serial  # pyserial из .venv проекта
    except ImportError:
        print("pyserial is required: ../EduTrek_Badge_Final/.venv/bin/python", file=sys.stderr)
        return 2

    print(f"bridge: {args.port} @ {args.baud} -> {args.api}")
    while True:
        try:
            with serial.Serial(args.port, args.baud, timeout=1) as port:
                print(f"connected: {args.port}")
                while True:
                    raw = port.readline()
                    if not raw:
                        continue
                    line = raw.decode("utf-8", errors="replace").strip()
                    if not line:
                        continue
                    if args.verbose:
                        print(f"< {line}")
                    handle_line(args.api, line, args.dry_run)
        except serial.SerialException as exc:
            print(f"serial: {exc}; retry in 2s", file=sys.stderr)
            time.sleep(2)
        except KeyboardInterrupt:
            print("\nstopped")
            return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--api", default="http://127.0.0.1:8080")
    parser.add_argument("--port", default="/dev/ttyACM2")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--replay", help="файл лога вместо живого порта")
    parser.add_argument("--dry-run", action="store_true", help="только печатать запросы")
    parser.add_argument("--verbose", action="store_true", help="печатать входящие строки")
    args = parser.parse_args()

    if args.replay:
        return replay(args)
    return read_serial(args)


if __name__ == "__main__":
    sys.exit(main())