#!/usr/bin/env python3
"""Verify concurrent CLI power-on requests cannot launch duplicate emulators."""
from __future__ import annotations

import fcntl
import json
import os
import signal
import sqlite3
import time
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONSOLE = ROOT / "GameBoyAdvance.py"


def call(env: dict[str, str], *args: str) -> dict:
    proc = subprocess.run(
        [sys.executable, str(CONSOLE), "--json", *args],
        env=env, text=True, capture_output=True, timeout=10,
    )
    if not proc.stdout.strip():
        raise AssertionError(f"No JSON output for {args}: {proc.stderr}")
    return json.loads(proc.stdout)


with tempfile.TemporaryDirectory(prefix="r2-gameboy-lock-") as temp:
    root = Path(temp) / "device"
    rom_dir = root / "Cartridges"
    rom_dir.mkdir(parents=True)
    rom = bytearray(0x200)
    rom[0xA0:0xAC] = b"LOCK TEST   "
    (rom_dir / "LockTest.gba").write_bytes(rom)

    launches = Path(temp) / "emulator-launches.txt"
    emulator = Path(temp) / "fake-mgba"
    emulator.write_text(
        "#!/usr/bin/env python3\n"
        "import os, time\n"
        "from pathlib import Path\n"
        f"with Path({str(launches)!r}).open('a', encoding='utf-8') as out:\n"
        "    out.write(f'{os.getpid()}\\n')\n"
        "time.sleep(60)\n",
        encoding="utf-8",
    )
    emulator.chmod(0o755)
    env = os.environ.copy()
    env["R2_GAMEBOY_ROOT"] = str(root)
    env["R2_MGBA_EXECUTABLE"] = str(emulator)
    assert call(env, "insert", "LockTest.gba")["ok"]

    with (root / "State" / ".console.lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        busy = call(env, "status")
        assert not busy["ok"] and "busy" in busy["message"], busy

    # Kill the actual CLI after the child has started, but while final
    # startup is blocked on the fixture's event hook. Its pending ownership
    # must already be durable, and the next status must stop that exact child.
    # Run the normal module with one injected synchronization point, rather
    # than estimating the 150ms startup window.
    crash_script = """
import importlib.util, os, signal, sys
spec = importlib.util.spec_from_file_location("console", sys.argv[1])
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
original = module.start_pending_emulator
def interrupted(*args, **kwargs):
    result = original(*args, **kwargs)
    os.kill(os.getpid(), signal.SIGKILL)
    return result
module.start_pending_emulator = interrupted
sys.exit(module.main(["--json", "power", "on"]))
"""
    crashed = subprocess.run([sys.executable, "-c", crash_script, str(CONSOLE)],
                             env=env, capture_output=True, timeout=10)
    assert crashed.returncode == -signal.SIGKILL
    with sqlite3.connect(root / "State" / "console_state.db") as db:
        pending = db.execute("SELECT emulator_pid FROM console_pending_launch").fetchone()
        assert pending is not None
        assert db.execute("SELECT power_state FROM console_state WHERE id=1").fetchone()[0] == "off"
        assert db.execute("SELECT COUNT(*) FROM console_events WHERE event_type='game_session_started'").fetchone()[0] == 0
    recovered = call(env, "status")
    assert recovered["power_state"] == "off" and not recovered["game_running"], recovered
    with sqlite3.connect(root / "State" / "console_state.db") as db:
        assert db.execute("SELECT COUNT(*) FROM console_pending_launch").fetchone()[0] == 0
    # A reparented exited child can briefly remain a zombie, but must not run.
    try:
        proc_stat = Path(f"/proc/{pending[0]}/stat").read_text()
    except FileNotFoundError:
        pass
    else:
        assert proc_stat[proc_stat.rfind(")") + 2:].split()[0] in ("Z", "X", "x")
    if launches.exists():
        launches.unlink()

    children = [
        subprocess.Popen(
            [sys.executable, str(CONSOLE), "--json", "power", "on"],
            env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        for _ in range(2)
    ]
    outputs = []
    try:
        for child in children:
            stdout, stderr = child.communicate(timeout=10)
            if not stdout.strip():
                raise AssertionError(f"Power-on produced no JSON: {stderr}")
            outputs.append(json.loads(stdout))
        assert sum(bool(result.get("ok")) for result in outputs) == 1, outputs
        launch_count = len(launches.read_text(encoding="utf-8").splitlines())
        assert launch_count == 1, f"Expected one emulator launch, got {launch_count}"
        assert call(env, "power", "off")["ok"]
    finally:
        for child in children:
            if child.poll() is None:
                child.kill()
                child.wait(timeout=3)
        if launches.exists():
            for pid in launches.read_text(encoding="utf-8").splitlines():
                try:
                    os.kill(int(pid), signal.SIGKILL)
                except ProcessLookupError:
                    pass

print("Game Boy CLI process-serialization regression passed.")
