#!/usr/bin/env python3
"""Smoke-тест HTTP API EduTrek backend (только стандартная библиотека).

Поднимает собранный бинарник на временной БД и последовательно проверяет
пользователей, привязку меток, наблюдения, сглаживание, присутствие,
обмен контактами и CSV-выгрузку.

Запуск:  python3 tests/smoke.py [--bin bin/edutrek-backend] [--www www]
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
failures = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global failures
    if condition:
        print(f"  ok   {name}")
    else:
        failures += 1
        print(f"  FAIL {name} {detail}")


def free_port() -> int:
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


class Client:
    def __init__(self, base: str) -> None:
        self.base = base

    def call(self, method: str, path: str, payload=None, form=None):
        data = None
        headers = {}
        if payload is not None:
            data = json.dumps(payload).encode()
            headers["Content-Type"] = "application/json"
        if form is not None:
            data = urllib.parse.urlencode(form).encode()
            headers["Content-Type"] = "application/x-www-form-urlencoded"
        req = urllib.request.Request(self.base + path, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=10) as response:
                body = response.read().decode()
                try:
                    return response.status, json.loads(body), body
                except json.JSONDecodeError:
                    return response.status, None, body
        except urllib.error.HTTPError as exc:
            body = exc.read().decode()
            try:
                return exc.code, json.loads(body), body
            except json.JSONDecodeError:
                return exc.code, None, body

    def get(self, path: str):
        return self.call("GET", path)

    def post(self, path: str, payload=None, form=None):
        return self.call("POST", path, payload=payload, form=form)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join(ROOT, "bin", "edutrek-backend"))
    parser.add_argument("--www", default=os.path.join(os.path.dirname(ROOT), "frontend"))
    args = parser.parse_args()

    if not os.path.isfile(args.bin):
        print(f"binary not found: {args.bin}\nrun `make` first", file=sys.stderr)
        return 2

    port = free_port()
    client = Client(f"http://127.0.0.1:{port}")
    tmp = tempfile.mkdtemp(prefix="edutrek-smoke-")
    www = os.path.join(tmp, "www")
    journal = os.path.join(tmp, "journal.jsonl")
    shutil.copytree(args.www, www)
    proc = subprocess.Popen(
        [args.bin, "--port", str(port), "--db", os.path.join(tmp, "t.db"), "--www", www,
         "--log", journal],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        deadline = time.time() + 10
        while time.time() < deadline:
            try:
                if client.get("/api/v1/health")[0] == 200:
                    break
            except OSError:
                time.sleep(0.1)
        else:
            proc.kill()
            print("server did not start:", proc.communicate()[1].decode(), file=sys.stderr)
            return 2

        print("health")
        status, data, _ = client.get("/api/v1/health")
        check("200 + ok", status == 200 and data and data["ok"] is True)

        print("users")
        status, data, _ = client.post("/api/v1/users", {"name": "Алиса", "email": "a@x.io"})
        check("create alice", status == 201 and data["id"] > 0, str(data))
        alice = data["id"]
        status, data, _ = client.post("/api/v1/users", {"name": "Боб"})
        check("create bob", status == 201, str(data))
        bob = data["id"]
        status, data, _ = client.post("/api/v1/users", {"name": "Алиса", "email": "a@x.io"})
        check("duplicate email -> 409", status == 409, str(data))
        status, data, _ = client.post("/api/v1/users", {"email": "no-name@x.io"})
        check("missing name -> 400", status == 400, str(data))
        status, data, _ = client.get("/api/v1/users")
        check("list users", status == 200 and len(data["items"]) == 2, str(data.get("items")))

        print("tags")
        status, _, body = client.post("/admin/bind", form={"tag_id": "T01", "user_id": alice, "label": "бейдж"})
        check("bind T01", status == 200 and "Алиса" in body)
        client.post("/admin/bind", form={"tag_id": "T02", "user_id": bob})
        status, data, _ = client.get("/api/v1/tags")
        check("list tags", len(data["items"]) == 2, str(data))

        print("observations")
        smoothed = []
        for rssi in (-70, -68, -66, -64, -62, -60):
            status, data, _ = client.post(
                "/api/v1/observations",
                {"tag_id": "T01", "receiver_id": "S01", "rssi": rssi, "ts_ms": 1000},
            )
            check(f"post rssi={rssi}", status == 200 and data["samples"] >= 1, str(data))
            smoothed.append(data["smoothed"])
        check("smoothed is monotonic", all(b >= a for a, b in zip(smoothed, smoothed[1:])), str(smoothed))
        status, data, _ = client.post("/api/v1/observations", {"tag_id": "T01", "receiver_id": "S01"})
        check("rssi required -> 400", status == 400, str(data))
        status, data, _ = client.post(
            "/api/v1/observations", {"tag_id": "T01", "receiver_id": "S01", "rssi": -10}
        )
        check("rssi -10 accepted", status == 200, str(data))

        print("presence")
        status, data, _ = client.get("/api/v1/presence?ttl=60")
        items = data["items"]
        check("single row per tag", len(items) == 1, str(items))
        check("latest rssi wins", items and items[0]["rssi"] == -10, str(items))
        check("user bound", items and items[0]["user"] == "Алиса", str(items))

        print("signal")
        status, data, _ = client.get("/api/v1/signal?tag_id=T01&receiver_id=S01")
        check("signal state", status == 200 and data["samples"] == 7, str(data))

        print("events + contacts")
        status, data, _ = client.post(
            "/api/v1/events",
            {"kind": "exchange", "tag_a": "T01", "tag_b": "T02", "receiver_id": "S01", "rssi_a": -60},
        )
        check("contact created", status == 200 and data["contact_created"] is True, str(data))
        status, data, _ = client.post(
            "/api/v1/events", {"kind": "exchange", "tag_a": "T01", "tag_b": "T02"}
        )
        check("exchange idempotent", data["contact_created"] is False, str(data))
        status, data, _ = client.get("/api/v1/contacts")
        check("contacts list", len(data["items"]) == 1, str(data))
        pair = {data["items"][0]["user_a"], data["items"][0]["user_b"]}
        check("contact pair", pair == {alice, bob}, str(pair))
        status, data, _ = client.post("/api/v1/events", {"kind": "enter", "tag_a": "T01"})
        check("non-exchange event", status == 200 and data["contact_created"] is False)
        status, data, _ = client.get("/api/v1/interactions?limit=10")
        check("interactions logged", len(data["items"]) == 3, str(data))

        print("series + journal")
        status, data, _ = client.get("/api/v1/series?tag_id=T01&bucket_s=1&window_s=60")
        check("series ok", status == 200 and data["items"], str(data))
        point = data["items"][0]
        check("series aggregates", point["samples"] >= 1 and "smoothed_avg" in point, str(point))

        with open(journal, encoding="utf-8") as handle:
            records = [json.loads(line) for line in handle if line.strip()]
        check("journal observations", any(r["type"] == "observation" for r in records), str(records[:2]))
        check("journal exchange", any(r.get("kind") == "exchange" for r in records))

        print("observations csv")
        status, _, body = client.get("/api/v1/observations.csv?tag_id=T01")
        lines = body.strip().splitlines()
        check("csv header", lines[0].startswith("tag_id,receiver_id,rssi"), lines[0])
        check("csv rows", len(lines) == 8, f"{len(lines)} lines")
        status, _, body = client.get("/api/v1/observations?tag_id=T01&limit=3")
        check("observations json limit", len(json.loads(body)["items"]) == 3)

        print("stats")
        status, data, _ = client.get("/api/v1/stats")
        check("stats ok", status == 200 and data["users"] == 2, str(data))
        check("stats tags bound", data["tags"] == 2 and data["tags_bound"] == 2, str(data))
        check("stats contacts", data["contacts"] == 1, str(data))
        check("stats observations", data["observations"] == 7, str(data))
        check("stats last ts", data["last_observation_ts"] > 0, str(data))

        print("admin")
        status, _, body = client.get("/admin")
        check("admin page", status == 200 and "htmx.min.js" in body)
        status, _, body = client.get("/static/htmx.min.js")
        check("htmx static", status == 200 and "htmx" in body.lower())
        status, _, body = client.get("/static/app.js")
        check("app.js static", status == 200 and "loadTags" in body)
        status, _, body = client.get("/static/styles.css")
        check("styles static", status == 200 and "--accent" in body)
        status, _, body = client.get("/admin/presence")
        check("presence fragment", status == 200 and ("people" in body or "empty" in body), body[:80])
        status, _, body = client.get("/")
        check("root serves admin", status == 200 and "EduTrek" in body)
        check("admin has chart", 'id="chart"' in body, "no chart")
        status, _, body = client.get("/admin/stats")
        check("stats fragment", status == 200 and "kpi" in body)
        status, _, body = client.get("/admin/interactions")
        check("interactions fragment", status == 200 and "exchange" in body)

        print("receiver middleware")
        trace = os.path.join(tmp, "receiver.log")
        with open(trace, "w", encoding="utf-8") as handle:
            handle.write(
                "BOOT,R01\n"
                "OBS,R01,T09,0,-80\n"
                "OBS,R01,T09,250,-80\n"
                "OBS,R01,T09,500,-80\n"
                "OBS,R01,T09,750,-40\n"
                "ENTER,R01,T09,-40,750\n"
                "OBS,R02,T09,750,-50\n"
            )
        replay = subprocess.run(
            [sys.executable, os.path.join(ROOT, "tools", "receiver_bridge.py"), "--replay", trace,
             "--api", client.base, "--mode", "hampel-ema"],
            capture_output=True, text=True, timeout=15,
        )
        check("HTTP replay accepted 5 observations and one event",
              replay.returncode == 0 and "6 request(s), 0 failure(s)" in replay.stdout,
              replay.stdout + replay.stderr)
        status, data, _ = client.get("/api/v1/signal?tag_id=T09&receiver_id=R01")
        check("no double smoothing and no duplicate event observations",
              status == 200 and data["samples"] == 4 and data["smoothed"] == -80, str(data))
        status, data, _ = client.get("/api/v1/signal?tag_id=T09&receiver_id=R02")
        check("another receiver has independent state",
              status == 200 and data["samples"] == 1 and data["smoothed"] == -50, str(data))
        status, data, _ = client.get("/api/v1/observations?tag_id=T09&receiver_id=R01")
        latest = data["items"][0]
        check("database keeps raw and smoothed",
              status == 200 and latest["rssi"] == -40 and latest["smoothed"] == -80, str(latest))
        status, data, _ = client.get("/api/v1/series?tag_id=T09&receiver_id=R01&bucket_s=1&window_s=60")
        check("receiver uptime mapped to graph time", status == 200 and bool(data["items"]), str(data))
        status, _, _ = client.post(
            "/api/v1/observations",
            {"tag_id": "T09", "receiver_id": "R01", "rssi": -64,
             "filter": {"mode": "median", "smoothed": -130, "samples": 1}},
        )
        check("invalid upstream estimate rejected", status == 400)
        status, data, _ = client.post(
            "/api/v1/observations", {"tag_id": "T09", "receiver_id": "R01", "rssi": -74}
        )
        check("old client can return to backend filter",
              status == 200 and data["samples"] == 1 and data["smoothed"] == -74, str(data))

        print()
        if failures:
            print(f"FAILED: {failures} check(s)")
            return 1
        print("all checks passed")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
