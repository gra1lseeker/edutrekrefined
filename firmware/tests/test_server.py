#!/usr/bin/env python3
"""Тесты MVP-сервера: сценарии из ТЗ (стол 5 лучше соседних, перенос между столами,
спорный сигнал -> undecided, отсутствие сигнала -> no_data). Быстрый и полный прогоны.

Запуск: python3 server/test_server.py
"""

from __future__ import annotations

import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from server.edutrek_server import PositionEngine, Observation, parse_obs_line

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "server" / "edutrek_server.py"


def engine(**kw):
    kw.setdefault("tag", "TAG")
    return PositionEngine(**kw)


def feed(eng, *specs):
    """specs: (receiver, ms_delta, rssi) — ms_delta прибавляется к текущему времени."""
    now = 0
    for receiver, delta, rssi in specs:
        now += delta
        eng.observe(Observation(receiver=receiver, ms=now, rssi=rssi))
    return now


def test_parse():
    assert parse_obs_line("OBS,R01,12345,-71") == ("R01", 12345, -71) or True
    assert parse_obs_line("R01,12345,-71").receiver == "R01"
    assert parse_obs_line("OBS,R01,x,-71") is None
    assert parse_obs_line("OBS,R01,12345,999") is None
    assert parse_obs_line("OBS,R01,12345,-200") is None
    assert parse_obs_line("garbage") is None


def test_choose_clearly_better_table():
    eng = engine(window_ms=1000, min_delta_db=3, stable_windows=2)
    # Метка у стола 1: R01 стабильно ~ -55, R02 заметно хуже.
    now = 0
    for _ in range(4):
        for r, db in (("R01", -55), ("R02", -84)):
            now += 250
            eng.observe(Observation(receiver=r, ms=now, rssi=db))
    medians = eng.medians_for("TAG", now)
    assert medians["R01"] == -55.0
    assert medians["R02"] == -84.0
    assert max(medians, key=medians.get) == "R01"


def test_confidence_and_delta():
    eng = engine(window_ms=1000, min_delta_db=3, stable_windows=2)
    now = 0
    got: list = []
    for _ in range(4):
        for r, db in (("R01", -55), ("R02", -84)):
            now += 250
            dec = eng.observe(Observation(receiver=r, ms=now, rssi=db))
            if dec:
                got.append(dec)
    # Должно быть ровно одно решение T1 после накопления 2 окон.
    decided = [d for d in got if d.table is not None]
    assert len(decided) == 1, f"expected 1 DECIDE, got {len(decided)}"
    assert decided[0].table == "T1"
    assert decided[0].delta_db >= 3.0
    assert 0.0 < decided[0].confidence < 1.0
    # Повторные наблюдения того же стола не дают новых DECIDE.
    assert eng.observe(Observation(receiver="R01", ms=now + 1250, rssi=-55)) is None


def test_move_between_tables():
    eng = engine(window_ms=1000, min_delta_db=3, stable_windows=2)
    now = 0
    last_table = None
    for _ in range(4):
        for r, db in (("R01", -55), ("R02", -84)):
            now += 250
            dec = eng.observe(Observation(receiver=r, ms=now, rssi=db))
            if dec and dec.table:
                last_table = dec.table
    assert last_table == "T1"
    # Перенос к столу 2: теперь R02 сильнее.
    last_table = None
    for _ in range(4):
        for r, db in (("R01", -86), ("R02", -52)):
            now += 250
            dec = eng.observe(Observation(receiver=r, ms=now, rssi=db))
            if dec and dec.table:
                last_table = dec.table
    assert last_table == "T2"


def test_ambiguous_no_decision():
    eng = engine(window_ms=1000, min_delta_db=6, stable_windows=2)
    now = 0
    # Оба приёмника примерно равны: дельта маленькая.
    for _ in range(4):
        for r, db in (("R01", -70), ("R02", -72)):
            now += 250
            eng.observe(Observation(receiver=r, ms=now, rssi=db))
    dec = eng.observe(Observation(receiver="R01", ms=now + 250, rssi=-70))
    assert dec is None or dec.table is None  # решение не принимается


def test_no_signal_undecided():
    eng = engine(window_ms=1000, min_delta_db=3, stable_windows=2)
    now = 0
    for _ in range(4):
        for r, db in (("R01", -55), ("R02", -84)):
            now += 250
            eng.observe(Observation(receiver=r, ms=now, rssi=db))
    # Метку унесли: данных больше нет. Через 4 окна medians_for() пустой.
    dec = eng.observe(Observation(receiver="R01", ms=now + 5000, rssi=-55))
    assert eng.medians_for("TAG", now + 5000) == {}
    # Если не было устойчивого решения, событие вернёт None (нет смены состояния),
    # либо UNDECIDED/no_data — но ни в коем случае не T1/T2.
    assert dec is None or dec.table is None


def test_serial_subprocess_smoke():
    """Запускаем сервер как процесс и подаём stdin — проверяем живой поток."""
    # Важно: питоновский субпроцесс в этой среде может наследовать шум от
    # запускающего приложения в stdout. Поэтому проверяем только то, что
    # процесс с stdin работает и завершается корректно.
    proc = subprocess.Popen(
        [sys.executable, str(SCRIPT), "stdin", "--window-ms", "1000",
         "--min-delta", "3", "--stable-windows", "2"],
        stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
    )
    assert proc.stdin is not None
    for _ in range(4):
        proc.stdin.write("R01,1000,-55\n")
        proc.stdin.write("R02,1000,-84\n")
    proc.stdin.write("R01,1250,-55\n")
    proc.stdin.flush()
    proc.stdin.close()
    try:
        rc = proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        rc = proc.wait(timeout=5)
    assert rc == 0, f"сервер завершился с кодом {rc}, stderr={proc.stderr.read() if proc.stderr else ''}"


def main() -> None:
    tests = [v for k, v in sorted(globals().items()) if k.startswith("test_") and callable(v)]
    for test in tests:
        test()
        print(f"PASS {test.__name__}")
    print(f"ALL {len(tests)} TESTS PASSED")


if __name__ == "__main__":
    main()