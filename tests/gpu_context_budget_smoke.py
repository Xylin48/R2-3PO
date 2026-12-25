#!/usr/bin/env python3
"""Keep GTX 1050 Ti context defaults and recovery aligned across launch paths."""
from pathlib import Path
import subprocess
import tempfile
import os

ROOT = Path(__file__).resolve().parents[1]
launcher = (ROOT / "R2_Launch_Code.sh").read_text(encoding="utf-8")
runner = (ROOT / "tools/r2_service_runner.sh").read_text(encoding="utf-8")
core = (ROOT / "r2.c").read_text(encoding="utf-8")

for label, source in (("interactive launcher", launcher), ("overnight service", runner)):
    assert "nvidia-smi --query-gpu=name --format=csv,noheader" in source, label
    assert "grep -qi 'GTX 1050 Ti'" in source, label
    assert "export R2_OLLAMA_NUM_CTX=8192" in source, label
    assert '[[ -z "${R2_OLLAMA_NUM_CTX:-}" && "$R2_GTX_1050_TI" == "1" ]]' in source, label
    assert '"$R2_NVIDIA_VENDOR" == "0x10de" && "$R2_NVIDIA_CLASS" == 0x03*' in source, label
    assert '"$nvidia_device_id" == "0x1c82"' in source, label

# Interactive and overnight launch paths must use the same bounded retry matrix.
for label, source in (("interactive launcher", launcher), ("overnight service", runner)):
    assert '"$R2_OLLAMA_NUM_GPU_DEFAULTED" == "1" &&' in source, label
    assert 'GPU_LAYER_CANDIDATES=("$R2_OLLAMA_NUM_GPU_INITIAL" 12 8 4)' in source, label
    assert "CONTEXT_CANDIDATES=(4096 2048)" in source, label
    assert "CONTEXT_CANDIDATES=(8192 4096 2048)" in source, label
    assert 'export R2_OLLAMA_NUM_GPU="$GPU_LAYERS"' in source, label
    assert 'export R2_OLLAMA_NUM_CTX="$CONTEXT_TOKENS"' in source, label
    assert 'R2_OLLAMA_NUM_CTX_DEFAULTED" == "1' in source, label
    assert "explicitly configured context" in source, label
    assert "break 2" in source, label

    start = source.index("if run_as_r2 env" if source is launcher else
                         'if python3 "$R2_SOURCE/tools/preflight_ollama_model.py"',
                         source.index('echo "[preflight] Checking the local Ollama API' if source is launcher else
                                      'log "Waiting for local Llama 3.1 conversation and Qwen3-VL visual generation...'))
    block = source[start:source.index("\nfi\n", start) + len("\nfi\n")]
    setup = """
set -euo pipefail
R2_SOURCE=/fixture
R2_OLLAMA_BASE_URL=http://127.0.0.1:11434
R2_NVIDIA_GPU_NAMES="NVIDIA GeForce GTX 1050 Ti"
R2_NVIDIA_QUERY_OK=1
R2_GTX_1050_TI=1
R2_OLLAMA_NUM_GPU_DEFAULTED=1
R2_OLLAMA_NUM_CTX_DEFAULTED=1
export R2_OLLAMA_NUM_GPU=20
export R2_OLLAMA_NUM_CTX=8192
R2_OLLAMA_PREFLIGHT_ARGS=()
PREFLIGHT_GPU_ARGS=()
replies=("$@")
attempt=0
probe() {
    printf 'probe %s %s\n' "$R2_OLLAMA_NUM_GPU" "$R2_OLLAMA_NUM_CTX"
    local status=${replies[attempt]:-99}
    attempt=$((attempt + 1))
    return "$status"
}
run_as_r2() {
    local gpu="" ctx="" arg
    [[ "$1" == env ]] || return 98
    for arg in "$@"; do
        case "$arg" in
            R2_OLLAMA_NUM_GPU=*) gpu=${arg#*=} ;;
            R2_OLLAMA_NUM_CTX=*) ctx=${arg#*=} ;;
        esac
    done
    [[ -n "$gpu" && -n "$ctx" ]] || return 98
    R2_OLLAMA_NUM_GPU="$gpu" R2_OLLAMA_NUM_CTX="$ctx" probe
}
python3() { probe; }
log() { printf '%s\n' "$*"; }
fail() { printf '%s\n' "$*" >&2; exit 1; }
"""
    matrix = [f"probe {layers} {tokens}" for layers in (20, 12, 8, 4)
              for tokens in (8192, 4096, 2048)]
    for override, codes, expected, success in (
        ("", ["1"], matrix[:1], False),
        ("", ["75", "1"], matrix[:2], False),
        ("", ["75", "75", "0"], matrix[:3], True),
        ("", ["75"] * 11 + ["0"], matrix, True),
        ("", ["75"] * 12, matrix, False),
        ("R2_OLLAMA_NUM_CTX=6144; R2_OLLAMA_NUM_CTX_DEFAULTED=0\n",
         ["75", "75", "0"], ["probe 20 6144", "probe 12 6144", "probe 8 6144"], True),
        ("R2_OLLAMA_NUM_GPU=16; R2_OLLAMA_NUM_GPU_DEFAULTED=0\n",
         ["75"], ["probe 16 8192"], False),
        ("R2_GTX_1050_TI=0\n", ["75"], matrix[:1], False),
    ):
        result = subprocess.run(["bash", "-c", setup + override + block, "gpu-test", *codes],
                                stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=10)
        assert (result.returncode == 0) == success, (label, result)
        assert [line for line in result.stdout.splitlines() if line.startswith("probe ")] == expected, (
            label, result)

bootstrap = (ROOT / "tools/r2_install_root_bootstrap.sh").read_text(encoding="utf-8")
start = bootstrap.index("probe_placement() {", bootstrap.index('log "Preflight GPU/context policy:'))
block = bootstrap[start:bootstrap.index("# Preserve the last known executable", start)]
installer_setup = setup + """
R2_MODEL=llama3.1:8b
PREFLIGHT_GPU=20
PREFLIGHT_CTX=8192
PREFLIGHT_POLICY_DEFAULTED=1
root_run() { :; }
run_as_r2() {
    local gpu="" ctx="" arg
    for arg in "$@"; do
        case "$arg" in
            R2_OLLAMA_NUM_GPU=*) gpu=${arg#*=} ;;
            R2_OLLAMA_NUM_CTX=*) ctx=${arg#*=} ;;
        esac
    done
    R2_OLLAMA_NUM_GPU="$gpu" R2_OLLAMA_NUM_CTX="$ctx" probe
}
"""
for codes, expected, success in (
    (["1"], ["probe 20 8192"], False),
    (["75", "0"], matrix[:2], True),
    (["75", "1"], matrix[:2], False),
    (["75", "75", "75", "0"], matrix[:4], True),
    (["75"] * 11 + ["0"], matrix, True),
    (["75"] * 12, matrix, False),
):
    result = subprocess.run(["bash", "-c", installer_setup + block, "gpu-test", *codes],
                            stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=10)
    assert (result.returncode == 0) == success, result
    assert [line for line in result.stdout.splitlines() if line.startswith("probe ")] == expected, result

# Exercise the real detection/default block on a private synthetic PCI tree.
# Replacing only its sysfs prefix prevents interaction with host hardware.
for label, source in (("interactive launcher", launcher), ("overnight service", runner)):
    start = source.index("R2_NVIDIA_PCI_PRESENT=0")
    offload = source.index("R2_OLLAMA_PREFLIGHT_ARGS=()" if source is launcher else
                           "R2_OLLAMA_REQUIRE_GPU_OFFLOAD=0", start)
    end = source.index("\nfi\n", offload) + len("\nfi\n")
    detect = source[start:end]
    for pci, name, ctx, gpu, expected in (
        (("0x10de", "0x030000", "0x1c82"), "", "", "", "1 8192 20 1 1"),
        (None, "NVIDIA GeForce GTX 1050 Ti", "", "", "1 8192 20 1 1"),
        (("0x10de", "0x040300", "0x1c82"), "", "", "", "0 adaptive 0 0 1"),
        (("0x10de", "0x030000", "0x9999"), "", "", "", "0 adaptive 0 0 1"),
        (("0x10de", "0x030000", "0x1c82"), "", "6144", "16", "1 6144 16 0 0"),
        (("0x10de", "0x030000", "0x1c82"), "", "6144", "0", "1 6144 0 0 0"),
        (("0x1002", "0x030000", "0x1c82"), "", "", "", "0 adaptive 0 0 1"),
    ):
        with tempfile.TemporaryDirectory() as tmp:
            if pci:
                device = Path(tmp) / "0000:01:00.0"
                device.mkdir()
                for file, value in zip(("vendor", "class", "device"), pci):
                    (device / file).write_text(value + "\n")
            block = detect.replace("/sys/bus/pci/devices/", tmp + "/")
            env = {k: v for k, v in os.environ.items() if not k.startswith("R2_OLLAMA_")}
            env["FIXTURE_GPU_NAME"] = name
            if ctx:
                env["R2_OLLAMA_NUM_CTX"] = ctx
            if gpu:
                env["R2_OLLAMA_NUM_GPU"] = gpu
            setup_detection = """
set -euo pipefail
log() { printf '%s\\n' "$*"; }
nvidia-smi() { [[ -n "$FIXTURE_GPU_NAME" ]] && printf '%s\\n' "$FIXTURE_GPU_NAME"; }
"""
            check = r'''
printf 'result %s %s %s %s %s\n' "$R2_GTX_1050_TI" "${R2_OLLAMA_NUM_CTX:-adaptive}" "$R2_OLLAMA_NUM_GPU" "$R2_OLLAMA_NUM_CTX_DEFAULTED" "$R2_OLLAMA_NUM_GPU_DEFAULTED"
'''
            if source is launcher:
                check += "printf 'offload %s\\n' \"${#R2_OLLAMA_PREFLIGHT_ARGS[@]}\"\n"
            else:
                check += "printf 'offload %s\\n' \"$R2_OLLAMA_REQUIRE_GPU_OFFLOAD\"\n"
            result = subprocess.run(["bash", "-c", setup_detection + block + check],
                                    env=env, text=True, capture_output=True, timeout=10)
            assert result.returncode == 0, (label, result)
            assert result.stdout.splitlines()[-2] == "result " + expected, (label, result)
            pci_display = pci is not None and pci[0] == "0x10de" and pci[1].startswith("0x03")
            require_gpu = pci_display or expected.split()[2] != "0"
            assert result.stdout.splitlines()[-1] == f"offload {int(require_gpu)}", (label, result)

assert "export R2_OLLAMA_NUM_CTX_DEFAULTED" in runner
assert "export R2_OLLAMA_NUM_GPU_DEFAULTED" in runner
assert '"R2_OLLAMA_NUM_CTX=${R2_OLLAMA_NUM_CTX:-}"' in runner
assert "without overriding explicit operator settings" in launcher
assert "never alter an explicit context" in runner
assert 'R2_OLLAMA_NUM_CTX_DEFAULTED="${R2_OLLAMA_NUM_CTX_DEFAULTED:-0}"' in runner
assert 'R2_OLLAMA_NUM_GPU_DEFAULTED="${R2_OLLAMA_NUM_GPU_DEFAULTED:-0}"' in runner
assert "R2_OLLAMA_NUM_CTX_DEFAULTED=0" in launcher
assert "R2_OLLAMA_NUM_GPU_DEFAULTED=0" in launcher
assert 'R2_OLLAMA_NUM_CTX="${R2_OLLAMA_NUM_CTX:-}"' in launcher
assert 'requested >= 2048 && requested <= 16384' in core
assert 'safe_max = (int)requested;' in core
print("GTX 1050 Ti context defaults and recovery parity checks passed.")
