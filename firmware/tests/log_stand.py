"""Run on Linux: python3 tests/log_stand.py."""
import os
from pathlib import Path
import pty
import select
import subprocess
import tempfile
import termios

script = Path(__file__).resolve().parents[1] / "log-stand.sh"

with tempfile.TemporaryDirectory() as directory:
    log = Path(directory) / "stand log.txt"
    log.write_text("previous run\n")
    master, slave = pty.openpty()
    port = os.ttyname(slave)
    saved = termios.tcgetattr(slave)
    args = ["bash", str(script)]
    assert subprocess.run(args, capture_output=True).returncode == 2
    assert subprocess.run(args + [str(log)], capture_output=True).returncode == 2
    assert subprocess.run(args + [port, port], capture_output=True).returncode == 2
    with subprocess.Popen(args + [port, str(log)], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as process:
        try:
            assert select.select([process.stderr], [], [], 4)[0]
            assert "Запись" in process.stderr.readline().decode()
            payload = b"ENTER,S01,T01,-55,100"
            os.write(master, payload + b"\r")
            assert not select.select([process.stdout], [], [], 1.25)[0]
            os.write(master, b"\n")
            assert select.select([process.stdout], [], [], 4)[0]
            assert process.stdout.readline() == payload + b"\n"
            assert log.read_bytes() == b"previous run\n" + payload + b"\n"
            process.terminate()
            assert process.wait(timeout=4) == 143
        finally:
            if process.poll() is None:
                process.kill()
    assert termios.tcgetattr(slave) == saved
    os.close(master)
    os.close(slave)

print("PASS: serial input, split CRLF, append, invalid arguments, SIGTERM, settings restoration")
