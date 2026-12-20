#!/usr/bin/env python3
"""Static safety/regression checks for R2's unattended overnight service."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class OvernightServiceTests(unittest.TestCase):
    def test_fixed_private_clock_offset_rolls_over_without_rebasing(self):
        from datetime import datetime, timezone

        offset = -852076800
        baseline = datetime(2026, 10, 13, 12, 0, 0, tzinfo=timezone.utc)
        baseline_virtual = datetime.fromtimestamp(baseline.timestamp() + offset, timezone.utc)
        self.assertEqual(
            baseline_virtual,
            datetime(1999, 10, 13, 12, 0, 0, tzinfo=timezone.utc),
        )

        before = datetime(1999, 12, 31, 23, 59, 59, tzinfo=timezone.utc)
        host_before = before.timestamp() - offset
        virtual_before = datetime.fromtimestamp(host_before + offset, timezone.utc)
        virtual_after = datetime.fromtimestamp(host_before + 1 + offset, timezone.utc)
        self.assertEqual(virtual_before, before)
        self.assertEqual(virtual_after, datetime(2000, 1, 1, 0, 0, 0, tzinfo=timezone.utc))

    def test_shell_has_signal_driven_noninteractive_mode(self):
        source = (ROOT / "shell.c").read_text(encoding="utf-8")
        self.assertIn('getenv("R2_SERVICE_MODE")', source)
        self.assertIn('!strcmp(service_mode_value, "1")', source)
        self.assertIn("if (service_mode) {", source)
        self.assertIn("sigsuspend(&wait_mask)", source)
        self.assertNotIn("pause();", source)
        self.assertIn("sigprocmask(SIG_BLOCK, &service_signals, &original_mask)", source)
        self.assertIn("SIGTERM", source)
        self.assertIn("static atomic_int shell_shutdown", source)
        self.assertIn("atomic_is_lock_free(&shell_shutdown)", source)
        self.assertIn("static atomic_int tv_control_stop", source)
        self.assertIn("int server_fd = tv_control_fd", source)
        self.assertIn("accept4(server_fd", source)
        core = (ROOT / "r2.c").read_text(encoding="utf-8")
        self.assertIn("r2_shutdown();", core)
        loop = source[source.index("int r2_shell_run(void)"):]
        marker = loop.index("[R2 READY] Core initialized; entering shell.")
        self.assertLess(loop.index("signal(SIGTERM, shell_signal_handler)"), marker)
        self.assertLess(loop.index("tv_control_start()"), marker)
        self.assertLess(loop.index("shell_watch_start()"), marker)
        self.assertLess(loop.index("!sigismember(&pending, SIGTERM)"), marker)
        self.assertIn("static atomic_int shutting_down", core)
        self.assertIn("atomic_is_lock_free(&shutting_down)", core)
        self.assertIn("setvbuf(stdout, NULL, _IOLBF, 0)", core)
        self.assertIn("sigprocmask(SIG_BLOCK, &service_signals, NULL)", core)
        self.assertNotIn('safely.\\\\n");', core)
        self.assertLess(core.index("sigprocmask(SIG_BLOCK, &service_signals, NULL)"),
                        core.index("if (r2_init() != 0)"))

    def test_runner_checks_local_model_and_private_clock(self):
        source = (ROOT / "tools/r2_service_runner.sh").read_text(encoding="utf-8")
        self.assertIn("Llama 3.1 conversation and Qwen3-VL visual generation", source)
        self.assertIn("R2_VISION_MODEL=qwen3-vl:4b-instruct-q4_K_M", source)
        self.assertIn("refusing symlinked R2 database", source)
        self.assertIn("r2_fridge.db", source)
        self.assertIn("r2_rewards.db", source)
        self.assertIn("r2_addictions.db", source)
        self.assertIn("for helper in ffmpeg ffprobe pactl xdotool", source)
        self.assertIn("no local MP3 player", source)
        self.assertIn("VLC or python3-vlc is unavailable", source)
        self.assertIn("Tkinter is unavailable", source)
        self.assertIn("preflight_ollama_model.py", source)
        self.assertIn('"R2_OLLAMA_BASE_URL=$R2_OLLAMA_BASE_URL"', source)
        probe = (ROOT / "tools/preflight_ollama_model.py").read_text(encoding="utf-8")
        self.assertIn('os.environ.get("R2_OLLAMA_BASE_URL", DEFAULT_API_BASE)', probe)
        self.assertIn('f"{api_base}/api/tags"', probe)
        self.assertIn('f"{api_base}/api/chat"', probe)
        self.assertIn('f"{api_base}/api/ps"', probe)
        self.assertIn("r2_ollama_chat_url(ollama_url, sizeof(ollama_url))", (ROOT / "r2.c").read_text(encoding="utf-8"))
        self.assertIn("r2_ollama_chat_url(ollama_url, sizeof(ollama_url))", (ROOT / "Visual.c").read_text(encoding="utf-8"))
        self.assertIn("export R2_OLLAMA_BASE_URL", source)
        self.assertIn("--wait-seconds 60 --timeout 180", source)
        self.assertIn("Llama 3.1 conversation and Qwen3-VL visual generation", source)
        self.assertIn("LD_PRELOAD", source)
        self.assertIn("FAKETIME_DONT_RESET=1", source)
        self.assertIn("FAKETIME_DONT_FAKE_MONOTONIC=1", source)
        launcher = (ROOT / "R2_Launch_Code.sh").read_text(encoding="utf-8")
        self.assertIn("FAKETIME_DONT_FAKE_MONOTONIC=1", launcher)
        self.assertIn("R2_SERVICE_MODE=1", source)
        self.assertIn('"R2_OLLAMA_TIMEOUT_SECONDS=${R2_OLLAMA_TIMEOUT_SECONDS:-}"', source)
        self.assertIn('export HOME="$R2_ROOT"', source)
        self.assertIn('"HOME=$R2_ROOT"', source)
        self.assertIn("systemd-inhibit --what=sleep", source)
        self.assertLess(source.index("exec systemd-inhibit"), source.index('log "Waiting for local Llama 3.1 conversation and Qwen3-VL visual generation..."'))
        self.assertIn("FAKETIME_OFFSET=-852076800", source)
        self.assertIn("R2_EPOCH=$((REAL_EPOCH + FAKETIME_OFFSET))", source)
        self.assertNotIn('R2_START="1999-${CURRENT_MONTH}', source)
        self.assertNotIn("FAKETIME_OFFSET=$((R2_EPOCH - REAL_EPOCH))", source)
        self.assertNotIn("apt-get update", source)
        self.assertNotIn("ollama pull", source)

    def test_unit_restarts_failures_and_runs_as_dedicated_user(self):
        source = (ROOT / "deploy/r2-3po.service").read_text(encoding="utf-8")
        self.assertIn("User=r2", source)
        self.assertIn("SupplementaryGroups=audio video render", source)
        self.assertIn("Environment=HOME=/home/x/R2_Home", source)
        self.assertIn("R2_SVC_NETLOCK", source)
        self.assertIn("--uid-owner r2", source)
        self.assertIn("--dport 11435", source)
        self.assertIn("ip6tables", source)
        self.assertIn("ExecStopPost=", source)
        self.assertIn("Restart=always", source)
        self.assertIn("RestartSec=10", source)
        self.assertIn("TimeoutStopSec=240", source)
        self.assertIn("WantedBy=multi-user.target", source)
        ollama_unit = (ROOT / "deploy/r2-ollama.service").read_text(encoding="utf-8")
        self.assertIn("User=r2", ollama_unit)
        self.assertIn("OLLAMA_HOST=127.0.0.1:11435", ollama_unit)
        self.assertIn("OLLAMA_MODELS=/home/x/R2_Home/.ollama/models", ollama_unit)
        self.assertIn("R2_OLLAMA_NETLOCK", ollama_unit)
        self.assertIn("--dport 11435", ollama_unit)
        self.assertIn("--dport 11434", ollama_unit)  # interactive launcher stays supported
        self.assertIn("R2_OLLAMA_NETLOCK -j REJECT", ollama_unit)
        ollama_runner = (ROOT / "tools/r2_ollama_runner.sh").read_text(encoding="utf-8")
        self.assertIn("OLLAMA_HOST", ollama_runner)
        self.assertIn('exec "$OLLAMA_BIN" serve', ollama_runner)
        self.assertIn("R2_SERVICE_MODE=1", source)
        self.assertIn("r2-ollama.service", source)
        self.assertIn("Environment=R2_OLLAMA_BASE_URL=http://127.0.0.1:11435", source)
        self.assertIn("Environment=R2_MODEL=llama3.1:8b", source)
        self.assertIn("Environment=R2_VISION_MODEL=qwen3-vl:4b-instruct-q4_K_M", source)
        # GPU layer policy is selected by the runner from actual hardware or
        # an explicit override, not hard-coded in the systemd unit.
        self.assertNotIn("Environment=R2_OLLAMA_NUM_GPU=", source)
        self.assertIn("GTX 1050 Ti", (ROOT / "tools/r2_service_runner.sh").read_text(encoding="utf-8"))
        self.assertIn("R2_OLLAMA_NUM_GPU=20", (ROOT / "tools/r2_service_runner.sh").read_text(encoding="utf-8"))
        launcher = (ROOT / "R2_Launch_Code.sh").read_text(encoding="utf-8")
        self.assertIn("Checking the local Ollama API and required model", launcher)
        self.assertIn('run_as_r2 mktemp -d -- "$R2_ROOT/.r2-build.XXXXXXXX"', launcher)
        self.assertIn('TEMP_EXEC="$R2_BUILD_DIR/r2"', launcher)
        self.assertIn('r2_build_cleanup', launcher)
        self.assertIn('mv -fT -- "$TEMP_EXEC" "$R2_EXEC"', launcher)
        self.assertIn("preflight_ollama_model.py", launcher)
        self.assertIn("Conversation model: llama3.1:8b", launcher)
        self.assertIn("Visual perception model: qwen3-vl:4b-instruct-q4_K_M", launcher)
        self.assertLess(launcher.index("Checking the local Ollama API"), launcher.index('echo "[3/4] Recompiling R2..."'))
        self.assertIn("systemctl is-active --quiet r2-3po.service", launcher)
        self.assertIn("two R2 cores", launcher)
        self.assertIn("pgrep -x r2", launcher)
        self.assertIn("R2_3PO_UID_NETLOCK", launcher)
        self.assertIn('--uid-owner "$R2_UID"', launcher)
        self.assertIn("--dport 11434", launcher)
        self.assertIn('R2_HOME_DIR="/home/r2"', launcher)
        self.assertIn('HOME="$R2_HOME_DIR"', launcher)
        self.assertIn('R2_ROOT="/home/x/R2_Home"', launcher)
        self.assertIn("An R2 core is already running", launcher)
        self.assertIn('REAL_EPOCH="$(date \'+%s\')"' , launcher)
        self.assertIn("FAKETIME_OFFSET=-852076800", launcher)
        self.assertIn("R2_EPOCH=$((REAL_EPOCH + FAKETIME_OFFSET))", launcher)
        self.assertNotIn('R2_START="1999-${CURRENT_MONTH}', launcher)
        self.assertNotIn("FAKETIME_OFFSET=$((R2_EPOCH - REAL_EPOCH))", launcher)
        self.assertIn("no relaunch reset", launcher)
        self.assertIn('R2_OLLAMA_TIMEOUT_SECONDS="${R2_OLLAMA_TIMEOUT_SECONDS:-}"', launcher)
        self.assertIn('run_as_r2 gcc -std=c11 -Wall -Wextra -Werror -O2', launcher)
        self.assertIn('if [[ -z "${R2_OLLAMA_NUM_GPU+x}" ]]; then', launcher)
        self.assertIn("GTX 1050 Ti", launcher)
        self.assertIn("export R2_OLLAMA_NUM_GPU=20", launcher)
        self.assertIn('R2_OLLAMA_NUM_GPU="${R2_OLLAMA_NUM_GPU}"', launcher)
        self.assertIn("R2_RUNTIME_GROUPS=", launcher)
        self.assertIn('R2_RUNTIME_GROUPS+=",${DEVICE_GID}"', launcher)
        self.assertIn("for DEVICE_GROUP in audio video; do", launcher)
        self.assertIn('R2_HANDOFF=(sudo -n setpriv --reuid="$R2_UID" --regid="$R2_GID" --groups="$R2_RUNTIME_GROUPS" --', launcher)
        self.assertNotIn('sudo -u r2 -g r2 -G "$R2_RUNTIME_GROUPS"', launcher)
        self.assertNotIn("usermod -aG audio", launcher)

    def test_installer_is_non_destructive_and_does_not_update_apt(self):
        source = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        wrapper = (ROOT / "tools/install_r2_overnight.sh").read_text(encoding="utf-8")
        self.assertIn("r2_rewards.db", source)
        self.assertIn("r2_addictions.db", source)
        self.assertIn('run_as_r2 mktemp -d -- "$R2_ROOT/.r2-build.XXXXXXXX"', source)
        self.assertIn('TEMP_EXEC="$R2_BUILD_DIR/r2"', source)
        self.assertIn('mv -fT -- "$TEMP_EXEC" "$R2_EXEC"', source)
        self.assertEqual(source.count('mv -fT -- "$restore_exec" "$R2_EXEC"'), 1)
        self.assertIn('BACKUP_EXEC="$(run_as_r2 mktemp "$R2_ROOT/r2.previous.XXXXXX")"', source)
        self.assertIn('cp "$R2_EXEC" "$BACKUP_EXEC"', source)
        self.assertIn("rollback_previous_executable() {", source)
        self.assertIn('run_as_r2 cp "$BACKUP_EXEC" "$restore_exec"', source)
        self.assertIn("NEW_EXEC_INSTALLED=1", source)
        self.assertIn("automatic executable rollback", source)
        self.assertIn("trap cleanup_on_exit EXIT", source)
        self.assertIn('run_as_r2 chmod 0755 "$R2_EXEC"', source)
        self.assertIn("refusing symlinked existing executable", source)
        self.assertEqual(source.count("rollback_previous_executable || log"), 1)
        self.assertLess(source.index('cp "$R2_EXEC" "$BACKUP_EXEC"'),
                        source.index('mv -fT -- "$TEMP_EXEC" "$R2_EXEC"'))
        self.assertLess(
            source.index('if probe_placement "$PREFLIGHT_GPU" "$PREFLIGHT_CTX" 60'),
            source.index('BACKUP_EXEC="$(run_as_r2 mktemp "$R2_ROOT/r2.previous.XXXXXX")"'),
        )
        self.assertIn('if ! root_run systemctl start r2-3po.service; then', source)
        self.assertLess(source.index('if ! wait_for_core_ready; then'),
                        source.index('if ! publish_boot_links; then'))
        self.assertNotIn("systemctl enable --now r2-3po.service", source)
        self.assertLess(source.index('if ! publish_boot_links; then'),
                        source.index('fail "R2 invocation changed during boot-link publication'))
        self.assertLess(source.index('fail "R2 invocation changed during boot-link publication'),
                        source.index('INSTALL_SUCCEEDED=1'))
        self.assertEqual(source.count("systemctl start r2-3po.service"), 1)
        bootstrap = ROOT / "tools/r2_install_root_bootstrap.sh"
        desktop = ROOT / "R2_Launch_Code.sh"
        for entrypoint, args in (
            (bootstrap, []),
            (bootstrap, ["--help"]),
            (bootstrap, ["--activate-reviewed", "extra"]),
            (desktop, ["--help"]),
            (desktop, ["--activate-reviewed", "extra"]),
        ):
            result = subprocess.run(["bash", str(entrypoint), *args], capture_output=True,
                                    text=True, timeout=5)
            self.assertEqual(result.returncode, 2)
            self.assertIn("No action taken", result.stderr)
        self.assertIn("copy_ollama_model.py", source)
        self.assertIn("R2_OLLAMA_UNIT_EOF", source)
        self.assertIn("R2_SERVICE_UNIT_EOF", source)
        self.assertIn("do not execute this mutable source-tree script as root", wrapper)
        self.assertNotIn("root_run ", wrapper)
        # The privileged bootstrap's embedded units are the exact definitions
        # installed by root; they must stay synchronized with reviewed repo units.
        ollama_unit = (ROOT / "deploy/r2-ollama.service").read_text(encoding="utf-8").rstrip("\n")
        r2_unit = (ROOT / "deploy/r2-3po.service").read_text(encoding="utf-8").rstrip("\n")
        ollama_marker = 'cat > "$UNIT_STAGING_DIR/r2-ollama.service" <<\'R2_OLLAMA_UNIT_EOF\'\n'
        r2_marker = 'cat > "$UNIT_STAGING_DIR/r2-3po.service" <<\'R2_SERVICE_UNIT_EOF\'\n'
        ollama_start = source.index(ollama_marker) + len(ollama_marker)
        r2_start = source.index(r2_marker) + len(r2_marker)
        ollama_end = source.index("\nR2_OLLAMA_UNIT_EOF", ollama_start)
        r2_end = source.index("\nR2_SERVICE_UNIT_EOF", r2_start)
        self.assertEqual(source[ollama_start:ollama_end], ollama_unit)
        self.assertEqual(source[r2_start:r2_end], r2_unit)
        self.assertIn("if ! root_run systemctl start r2-ollama.service; then", source)
        self.assertNotIn("systemctl enable --now r2-ollama.service", source)
        self.assertIn("preflight_ollama_model.py", source)
        self.assertIn("PREFLIGHT_GPU=20", source)
        self.assertIn("PREFLIGHT_CTX=8192", source)
        self.assertIn('R2_OLLAMA_NUM_GPU="$1" R2_OLLAMA_NUM_CTX="$2"', source)
        self.assertIn("for layers in 20 12 8 4", source)
        self.assertNotIn("ollama pull", source)
        self.assertNotIn("apt-get update", source)
        self.assertIn("pgrep -x r2", source)
        self.assertIn("FAKETIME_FOUND", source)
        self.assertIn("refusing symlinked R2 database", source)
        self.assertIn("audit-snapshot-", source)
        self.assertIn("integrity audit failed", source)
        self.assertIn('systemctl is-active --quiet r2-3po.service', source)
        self.assertIn("did not reach active state", source)
        self.assertIn('restore_exec="$(run_as_r2 mktemp "$R2_ROOT/r2.restore.XXXXXX")"', source)
        self.assertNotIn('r2.restore.${BASHPID}', source)
        self.assertIn("wait_for_core_ready()", source)
        self.assertIn('grep -Fx "[R2 READY] Core initialized; entering shell."', source)
        self.assertNotIn('grep -Fq "Starting R2 with private clock"', source)


    def test_readiness_waits_for_the_current_invocation(self):
        source = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        start = source.index("wait_for_core_ready() {")
        end = source.index("\n}", start) + 2
        fixture = r"""
set -euo pipefail
fixture_seconds=0
fixture_invocation=0123456789abcdef0123456789abcdef
replacement=fedcba9876543210fedcba9876543210
log() { printf '%s\n' "$*"; }
sleep() { fixture_seconds=$((fixture_seconds + 100)); }
root_run() {
    case "$1 $2" in
        'systemctl show')
            if [[ "$1 $2 $3 $4 $5 $6" != "systemctl show -p InvocationID --value r2-3po.service" ]]; then
                exit 2
            fi
            if [[ "$scenario" == restarted && "$fixture_seconds" -ge 200 ]]; then
                printf '%s\n' "$replacement"
            else
                printf '%s\n' "$fixture_invocation"
            fi
            ;;
        'systemctl is-active')
            [[ "$scenario" != failed || "$fixture_seconds" -lt 200 ]]
            ;;
        'journalctl -u')
            [[ "$4" == "_SYSTEMD_INVOCATION_ID=$fixture_invocation" ]] || exit 2
            if [[ "$scenario" == slow && "$fixture_seconds" -ge 400 ]]; then
                printf '%s\n' "[R2 READY] Core initialized; entering shell."
            fi
            ;;
        *) exit 2 ;;
    esac
}
"""
        for scenario, status, elapsed in (
            ("slow", 0, 400),
            ("failed", 1, 200),
            ("restarted", 1, 200),
            ("timeout", 1, 5400),
        ):
            with self.subTest(scenario=scenario):
                result = subprocess.run(
                    ["bash", "-c", source[start:end].replace("SECONDS", "fixture_seconds") + "\n" + fixture
                     + '\nscenario="$1"\nrc=0\nwait_for_core_ready || rc=$?'
                     + '\nprintf "%s %s\n" "$rc" "$fixture_seconds"\n', "_", scenario],
                    capture_output=True, text=True, check=True, timeout=10,
                )
                self.assertEqual(result.stdout.splitlines()[-1], f"{status} {elapsed}")


    def test_interrupted_activation_stops_core_before_restoring_executable(self):
        source = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        cleanup = source[source.index("cleanup_unit_staging() {"):
                         source.index("wait_for_core_ready() {")]
        rollback = source[source.index("rollback_previous_executable() {"):
                          source.index('[[ -d "$R2_SOURCE" ]]')]
        for prior, stop_status, state, state_status, expected in (
            ("existing", 0, "inactive", 3, "previous"),
            ("existing", 1, "inactive", 3, "candidate"),
            ("existing", 0, "unknown", 4, "candidate"),
            ("existing", 0, "inactive", 1, "candidate"),
            ("lost", 0, "inactive", 3, "candidate"),
            ("absent", 0, "inactive", 3, None),
        ):
            with self.subTest(prior=prior, stop=stop_status, state=state), tempfile.TemporaryDirectory() as temp:
                folder = Path(temp)
                live = folder / "r2"
                backup = folder / "previous"
                live.write_text("candidate")
                if prior == "existing":
                    backup.write_text("previous")
                script = r"""
set -euo pipefail
R2_ROOT="$1"
R2_EXEC="$1/r2"
BACKUP_EXEC="$1/previous"
TEMP_EXEC="$1/pending"
R2_BUILD_DIR=""
UNIT_STAGING_DIR=""
INSTALL_SUCCEEDED=0
NEW_EXEC_INSTALLED=1
CORE_START_ATTEMPTED=1
OLLAMA_STATE_CAPTURED=0
UNIT_CHANGE_ATTEMPTED=0
UNIT_ROLLBACK_DIR=""
UNIT_REPLACE_DIR=""
PRIOR_EXEC_PRESENT=1
if [[ "$2" == absent ]]; then PRIOR_EXEC_PRESENT=0; BACKUP_EXEC=""; fi
STOP_STATUS="$3"
ACTIVE_STATE="$4"
ACTIVE_STATUS="$5"
log() { printf '%s\n' "$*"; }
root_run() {
    case "$*" in
        "systemctl stop r2-3po.service")
            [[ "$(cat "$R2_EXEC")" == candidate ]] || return 2
            printf 'stop attempted\n'
            return "$STOP_STATUS" ;;
        "systemctl is-active r2-3po.service")
            printf '%s\n' "$ACTIVE_STATE"; return "$ACTIVE_STATUS" ;;
        *) return 2 ;;
    esac
}
run_as_r2() { "$@"; }
""" + cleanup + rollback + 'kill -TERM "$BASHPID"\n'
                result = subprocess.run(
                    ["bash", "-c", script, "fixture", temp, prior, str(stop_status),
                     state, str(state_status)], capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, 143, result)
                self.assertIn("stop attempted", result.stdout)
                if expected is None:
                    self.assertFalse(live.exists())
                else:
                    self.assertEqual(live.read_text(), expected)
                if prior == "lost":
                    self.assertIn("rollback copy is unavailable", result.stdout)

    def test_interactive_build_replacement_rejects_directory_and_cleans_candidate(self):
        launcher = (ROOT / "R2_Launch_Code.sh").read_text(encoding="utf-8")
        cleanup = launcher[launcher.index("r2_build_cleanup() {"):
                           launcher.index("r2_network_cleanup() {")]
        reserve = launcher[launcher.index('if ! R2_BUILD_DIR="$(run_as_r2 mktemp -d'):
                           launcher.index("run_as_r2 gcc -std=c11")]
        replace = launcher[launcher.index('if ! run_as_r2 test -f "$TEMP_EXEC"'):
                           launcher.index('echo "Compilation successful."')]
        for destination in ("file", "directory", "symlink-directory"):
            with self.subTest(destination=destination), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                live = root / "r2"
                target = root / "target"
                target.mkdir()
                if destination == "file":
                    live.write_text("previous")
                elif destination == "directory":
                    live.mkdir()
                else:
                    live.symlink_to(target, target_is_directory=True)
                script = """
R2_ROOT="$1"
R2_EXEC="$1/r2"
R2_BUILD_DIR=""
TEMP_EXEC=""
run_as_r2() { "$@"; }
""" + cleanup + reserve + '\nprintf candidate > "$TEMP_EXEC"\n' + replace
                result = subprocess.run(["bash", "-c", script, "fixture", temp],
                                        capture_output=True, text=True, timeout=5)
                if destination == "directory":
                    self.assertNotEqual(result.returncode, 0, result)
                    self.assertEqual(list(live.iterdir()), [])
                else:
                    self.assertEqual(result.returncode, 0, result)
                    self.assertFalse(live.is_symlink())
                    self.assertEqual(live.read_text(), "candidate")
                self.assertEqual(list(target.iterdir()), [])
                self.assertEqual(list(root.glob(".r2-build.*")), [])

    def test_installer_restores_private_ollama_state_after_early_failure(self):
        installer = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        self.assertIn("OLLAMA_WAS_ACTIVE=0", installer)
        self.assertIn("OLLAMA_STOP_ATTEMPTED=0", installer)
        self.assertIn("UNIT_CHANGE_ATTEMPTED=0", installer)
        self.assertIn(
            'if unit_active r2-ollama.service; then',
            installer,
        )
        self.assertIn(
            'OLLAMA_ENABLED_STATE="$(unit_enablement r2-ollama.service)"',
            installer,
        )
        self.assertIn("OLLAMA_WAS_ACTIVE=1", installer)
        self.assertIn("enabled|enabled-runtime|linked|linked-runtime|disabled", installer)
        self.assertIn("CORE_ENABLED_STATE=", installer)
        self.assertNotIn("OLLAMA_WAS_ENABLED", installer)
        self.assertIn("OLLAMA_STATE_CAPTURED=1", installer)
        self.assertIn('if [[ "$INSTALL_SUCCEEDED" != "1"', installer)
        self.assertIn('systemctl stop r2-3po.service', installer)
        self.assertNotIn('systemctl disable --now r2-3po.service', installer)
        self.assertIn('INSTALL_SUCCEEDED=1', installer)
        self.assertIn('--gameboy-root "$R2_ROOT/Devices/GameBoyAdvance"', installer)
        self.assertIn('run_as_r2 rm -f -- "$R2_EXEC"', installer)
        self.assertNotIn('root_run systemctl disable ', installer)
        self.assertIn("restore_unit_configuration", installer)
        self.assertIn("restore_ollama_activity", installer)
        self.assertIn('NEW_EXEC_INSTALLED=0', installer)
        model_copy_section = installer.index("# Keep the desktop user's Ollama service untouched.")
        stop_at = installer.index(
            'if ! root_run systemctl stop r2-ollama.service >/dev/null 2>&1; then',
            model_copy_section,
        )
        self.assertLess(installer.index("OLLAMA_STATE_CAPTURED=1"), stop_at)
        state_check_at = installer.index(
            'unit_stopped r2-ollama.service "$OLLAMA_ENABLED_STATE"',
            stop_at,
        )
        model_copy_at = installer.index('run_as_r2 python3 "$MODEL_COPY_SCRIPT"', model_copy_section)
        self.assertLess(stop_at, state_check_at)
        self.assertLess(state_check_at, model_copy_at)
        self.assertIn("pgrep -u r2 -x ollama", installer)
        self.assertIn("unit_stopped()", installer)
        self.assertIn("OLLAMA_ENABLED_STATE=", installer)
        self.assertIn("could not verify that the private Ollama service stopped", installer)
        self.assertIn("could not verify that no r2-owned Ollama process remains", installer)

    def test_installer_restores_exact_unit_and_link_state(self):
        # Exercise the original cleanup functions against isolated directory
        # entries; never invoke systemd or modify a real service.
        source = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        cleanup = source[source.index("cleanup_unit_staging() {"):
                         source.index("wait_for_core_ready() {")]
        cleanup = cleanup.replace("/run/r2-3po-unit-rollback.XXXXXXXX",
                                  '"$R2_ROOT/.rollback.XXXXXXXX"')
        for scenario in ("early", "runtime", "conflict", "first_install", "partial_units", "reload_failure"):
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as temp:
                folder = Path(temp)
                units = folder / "etc"
                runtime = folder / "run"
                wants = units / "multi-user.target.wants"
                runtime_wants = runtime / "multi-user.target.wants"
                units.mkdir()
                runtime_wants.mkdir(parents=True)
                outside = folder / "original-private.service"
                outside.write_text("original linked model unit\n")
                ollama = units / "r2-ollama.service"
                core = units / "r2-3po.service"
                runtime_link = runtime_wants / ollama.name
                unrelated = folder / "unrelated.service"
                unrelated.write_text("unrelated unit\n")
                if scenario != "first_install":
                    wants.mkdir()
                    ollama.symlink_to(outside)
                    runtime_link.symlink_to(ollama)
                    core.write_text("original core unit\n")
                    core.chmod(0o640)
                    (wants / core.name).symlink_to(unrelated if scenario == "conflict"
                                                  else "../r2-3po.service")
                    (wants / "unrelated.service").symlink_to(unrelated)
                script = r"""
set -euo pipefail
R2_ROOT="$1"
scenario="$2"
SYSTEM_UNIT_DIR="$1/etc"
UNIT_DEST="$1/etc/r2-3po.service"
OLLAMA_UNIT_DEST="$1/etc/r2-ollama.service"
WANTS_DIR="$1/etc/multi-user.target.wants"
RUNTIME_WANTS="$1/run/multi-user.target.wants"
UNIT_STAGING_DIR="$1/staging"
mkdir "$UNIT_STAGING_DIR"
printf 'candidate model unit\n' > "$UNIT_STAGING_DIR/r2-ollama.service"
printf 'candidate core unit\n' > "$UNIT_STAGING_DIR/r2-3po.service"
chmod 0644 "$UNIT_STAGING_DIR/"*.service
UNIT_ROLLBACK_DIR=""
UNIT_REPLACE_DIR=""
UNIT_CHANGE_ATTEMPTED=0
BOOT_LINK_CHANGE_ATTEMPTED=0
WANTS_CREATED=0
INSTALL_SUCCEEDED=0
NEW_EXEC_INSTALLED=0
CORE_START_ATTEMPTED=0
OLLAMA_STATE_CAPTURED=1
OLLAMA_STOP_ATTEMPTED=1
OLLAMA_NEW_START_ATTEMPTED=0
OLLAMA_WAS_ACTIVE=0
model_active=0
reload_calls=0
if [[ "$scenario" == runtime || "$scenario" == early ]]; then
    OLLAMA_WAS_ACTIVE=1
    model_active=1
fi
R2_BUILD_DIR=""
TEMP_EXEC=""
BACKUP_EXEC=""
R2_EXEC="$1/r2"
log() { printf '%s\n' "$*"; }
run_as_r2() { "$@"; }
root_run() {
    local unit path
    case "$*" in
        "systemctl daemon-reload")
            reload_calls=$((reload_calls + 1))
            if [[ "$scenario" == reload_failure && "$reload_calls" == 1 ]]; then return 1; fi
            return 0 ;;
        "systemctl is-enabled r2-ollama.service"|"systemctl is-enabled r2-3po.service")
            unit="$3"
            path="$1"
            path="$R2_ROOT/etc/$unit"
            if [[ -L "$path" && "$(readlink "$path")" == /dev/null ]]; then
                printf 'masked\n'
            elif [[ -L "$WANTS_DIR/$unit" ]]; then
                printf 'enabled\n'
            elif [[ -L "$RUNTIME_WANTS/$unit" ]]; then
                printf 'enabled-runtime\n'
            elif [[ -L "$path" ]]; then
                printf 'linked\n'
            elif [[ -f "$path" ]]; then
                printf 'disabled\n'
            else
                # Missing unit files may produce only an error and status 4.
                return 4
            fi ;;
        "systemctl show -p LoadState --value r2-ollama.service"|"systemctl show -p LoadState --value r2-3po.service")
            path="$R2_ROOT/etc/$6"
            [[ ! -e "$path" && ! -L "$path" ]] || return 1
            printf 'not-found\n' ;;
        "systemctl stop r2-ollama.service")
            printf 'stop\n' >> "$R2_ROOT/actions"
            model_active=0 ;;
        "systemctl start r2-ollama.service")
            if [[ -L "$OLLAMA_UNIT_DEST" ]]; then
                printf 'start-original\n' >> "$R2_ROOT/actions"
            else
                printf 'start-candidate\n' >> "$R2_ROOT/actions"
            fi
            model_active=1 ;;
        "systemctl is-active r2-ollama.service")
            if [[ "$model_active" == 1 ]]; then printf 'active\n'; return 0; fi
            printf 'inactive\n'
            if [[ ! -e "$OLLAMA_UNIT_DEST" && ! -L "$OLLAMA_UNIT_DEST" ]]; then return 4; fi
            return 3 ;;
        "systemctl is-active --quiet r2-ollama.service")
            [[ "$model_active" == 1 ]] ;;
        *) return 2 ;;
    esac
}
""" + cleanup + r"""
OLLAMA_ENABLED_STATE="$(unit_enablement r2-ollama.service)"
CORE_ENABLED_STATE="$(unit_enablement r2-3po.service)"
capture_unit_configuration
root_run systemctl stop r2-ollama.service
if [[ "$scenario" == early ]]; then exit 17; fi
if [[ "$scenario" == partial_units || "$scenario" == reload_failure ]]; then
    # Refuse the second rename only during candidate publication. Restoration
    # uses the real mv after the first failure and must leave the old unit intact.
    mv() {
        if [[ "$scenario" == partial_units && "$*" == *"$UNIT_DEST" && -f "$UNIT_REPLACE_DIR/artifact" ]] &&
           [[ "$(cat "$UNIT_REPLACE_DIR/artifact")" == 'candidate core unit' ]]; then
            return 1
        fi
        command mv "$@"
    }
    if publish_unit_configuration; then exit 18; fi
    exit 17
fi
publish_unit_configuration
OLLAMA_NEW_START_ATTEMPTED=1
root_run systemctl start r2-ollama.service
if [[ "$scenario" == conflict ]]; then
    if publish_boot_links; then exit 18; fi
else
    publish_boot_links || exit 19
fi
exit 17
"""
                result = subprocess.run(["bash", "-c", script, "fixture", temp, scenario],
                                        capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 17, result)
                self.assertNotIn("rollback incomplete", result.stdout)
                self.assertNotIn("could not restore", result.stdout)
                self.assertEqual(outside.read_text(), "original linked model unit\n")
                self.assertEqual(unrelated.read_text(), "unrelated unit\n")
                self.assertEqual(list(folder.glob(".rollback.*")), [])
                self.assertEqual(list(units.glob(".r2-unit.*")), [])
                self.assertFalse((folder / "staging").exists())
                actions = (folder / "actions").read_text().splitlines()
                if scenario == "first_install":
                    self.assertFalse(ollama.exists())
                    self.assertFalse(core.exists())
                    self.assertFalse(wants.exists())
                    self.assertEqual(actions, ["stop", "start-candidate", "stop"])
                else:
                    self.assertTrue(ollama.is_symlink())
                    self.assertEqual(ollama.readlink(), outside)
                    self.assertEqual(core.read_text(), "original core unit\n")
                    self.assertEqual(core.stat().st_mode & 0o777, 0o640)
                    self.assertFalse((wants / ollama.name).is_symlink())
                    self.assertEqual((wants / core.name).readlink(),
                                     unrelated if scenario == "conflict" else Path("../r2-3po.service"))
                    self.assertEqual(runtime_link.readlink(), ollama)
                    self.assertEqual((wants / "unrelated.service").readlink(), unrelated)
                    expected_actions = (["stop", "start-original"] if scenario == "early"
                                        else ["stop", "start-candidate", "stop", "start-original"]
                                        if scenario == "runtime"
                                        else ["stop"] if scenario in ("partial_units", "reload_failure")
                                        else ["stop", "start-candidate", "stop"])
                    self.assertEqual(actions, expected_actions)

    def test_installer_refuses_symlinked_unit_parent_before_capture(self):
        source = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        helpers = source[source.index("unit_artifact_paths() {"):
                         source.index("cleanup_unit_replacement() {")]
        helpers = helpers.replace("/run/r2-3po-unit-rollback.XXXXXXXX",
                                  '"$R2_ROOT/.rollback.XXXXXXXX"')
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            units = root / "units"
            outside = root / "outside"
            units.mkdir()
            outside.mkdir()
            (outside / "unrelated.service").write_text("untouched")
            (units / "multi-user.target.wants").symlink_to(outside, target_is_directory=True)
            fixture = helpers + r"""
R2_ROOT="$1"
SYSTEM_UNIT_DIR="$R2_ROOT/units"
WANTS_DIR="$SYSTEM_UNIT_DIR/multi-user.target.wants"
UNIT_DEST="$SYSTEM_UNIT_DIR/r2-3po.service"
OLLAMA_UNIT_DEST="$SYSTEM_UNIT_DIR/r2-ollama.service"
UNIT_ROLLBACK_DIR=""
log() { :; }
if capture_unit_configuration; then exit 1; fi
[[ -z "$UNIT_ROLLBACK_DIR" ]]
"""
            result = subprocess.run(["bash", "-c", fixture, "fixture", temp],
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result)
            self.assertEqual((outside / "unrelated.service").read_text(), "untouched")
            self.assertEqual(list(root.glob(".rollback.*")), [])

    def test_installer_reaches_smaller_gpu_policy(self):
        source = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        block = source[source.index("probe_placement()"):source.index("# Preserve the last known executable")]
        harness = """
set -eu
R2_MODEL=text R2_SOURCE=/unused R2_OLLAMA_BASE_URL=local
PREFLIGHT_GPU=20 PREFLIGHT_CTX=8192 PREFLIGHT_POLICY_DEFAULTED=1
PREFLIGHT_GPU_ARGS=()
log() { :; }
fail() { exit 19; }
root_run() { :; }
run_as_r2() {
    printf '%s %s\\n' "$4" "$5"
    if [[ "$4 $5" == "R2_OLLAMA_NUM_GPU=8 R2_OLLAMA_NUM_CTX=4096" ]]; then return 0; fi
    return "$PROBE_STATUS"
}
"""
        for status, attempts, final in ((75, 8, 0), (1, 1, 19)):
            result = subprocess.run(
                ["bash", "-c", f"PROBE_STATUS={status}\n" + harness + block],
                text=True, capture_output=True, check=False,
            )
            self.assertEqual(result.returncode, final, result.stderr)
            self.assertEqual(len(result.stdout.splitlines()), attempts)
            if final == 0:
                self.assertTrue(result.stdout.endswith("R2_OLLAMA_NUM_GPU=8 R2_OLLAMA_NUM_CTX=4096\n"))

    def test_installer_copies_both_local_models_before_build(self):
        installer = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
        start = installer.index("# The model store belongs to r2.")
        end = installer.index("# Reserve an exclusive runtime-owned directory", start)
        harness = """
set -eu
log() { :; }
fail() { exit 1; }
run_as_r2() {
    printf '%s\\n' "$4"
    [[ "$4" != "${FAIL_MODEL:-}" ]]
}
R2_ROOT=/unused
MODEL_COPY_SCRIPT=/unused/copier
"""
        harness += "\n".join(
            line for line in installer.splitlines()
            if line.startswith(("R2_MODEL=", "R2_VISION_MODEL="))
        ) + "\n"
        desired = ["llama3.1:8b", "qwen3-vl:4b-instruct-q4_K_M"]
        for failed in ("", *desired):
            result = subprocess.run(
                ["bash", "-c", f"FAIL_MODEL={failed}\n" + harness + installer[start:end]],
                text=True, capture_output=True, check=False,
            )
            self.assertEqual(result.returncode, int(bool(failed)), result.stderr)
            self.assertEqual(result.stdout.splitlines(), desired[:1] if failed == desired[0] else desired)


if __name__ == "__main__":
    unittest.main()
