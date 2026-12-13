#!/usr/bin/env bash
# Long-running, non-interactive R2 service entrypoint.
set -euo pipefail

R2_ROOT="${R2_ROOT:-/home/x/R2_Home}"
# Keep autonomous Game Boy tools and the shell status reader on one root.
# Preserve the historical console override using the same precedence as r2.c.
R2_GAMEBOY_EXECUTABLE="${R2_GAMEBOY_CONSOLE:-${R2_GAMEBOY_EXECUTABLE:-}}"
if [[ -z "${R2_GAMEBOY_ROOT:-}" ]]; then
    if [[ -n "${R2_GAMEBOY_DIR:-}" ]]; then
        R2_GAMEBOY_ROOT="$R2_GAMEBOY_DIR"
    elif [[ -n "$R2_GAMEBOY_EXECUTABLE" ]]; then
        # Resolve the actual script (including relative paths and symlinks),
        # matching GameBoyAdvance.py's Path(__file__).resolve().parent.
        if ! GAMEBOY_RESOLVED="$(realpath -m -- "$R2_GAMEBOY_EXECUTABLE")"; then
            echo "ERROR: Could not resolve configured Game Boy executable." >&2
            exit 1
        fi
        R2_GAMEBOY_ROOT="$(dirname -- "$GAMEBOY_RESOLVED")"
    else
        R2_GAMEBOY_ROOT="$R2_ROOT/Devices/GameBoyAdvance"
    fi
fi
# Root is authoritative; normalize it before any later working-directory change.
if ! R2_GAMEBOY_ROOT="$(realpath -m -- "$R2_GAMEBOY_ROOT")"; then
    echo "ERROR: Could not normalize Game Boy device root." >&2
    exit 1
fi
R2_GAMEBOY_DIR="$R2_GAMEBOY_ROOT"
R2_GAMEBOY_EXECUTABLE="${R2_GAMEBOY_EXECUTABLE:-$R2_GAMEBOY_ROOT/GameBoyAdvance}"
# The runtime may change working directories; keep the selected script absolute.
if ! R2_GAMEBOY_EXECUTABLE="$(realpath -m -- "$R2_GAMEBOY_EXECUTABLE")"; then
    echo "ERROR: Could not normalize Game Boy executable path." >&2
    exit 1
fi
R2_GAMEBOY_CONSOLE="$R2_GAMEBOY_EXECUTABLE"
R2_SOURCE="${R2_SOURCE:-$R2_ROOT/R2}"
R2_EXEC="${R2_EXEC:-$R2_ROOT/r2}"
R2_FX_DIR="${R2_FX_DIR:-$R2_ROOT/R2_sounds/FX}"
R2_OLLAMA_BASE_URL="${R2_OLLAMA_BASE_URL:-http://127.0.0.1:11435}"
export R2_OLLAMA_BASE_URL

# Keep the runtime account's home-relative defaults inside the canonical R2
# project tree; the Linux account's actual home is not a second data directory.
export HOME="$R2_ROOT"
export USER="r2"
export LOGNAME="r2"

log() { printf '[R2 service] %s\n' "$*"; }
fail() { log "ERROR: $*"; exit 1; }

if [[ "$R2_OLLAMA_BASE_URL" != "http://127.0.0.1:11435" ]]; then
    fail "overnight R2 must use its permitted isolated Ollama endpoint 127.0.0.1:11435."
fi

# Detect NVIDIA PCI hardware independently of the host utility query.
R2_NVIDIA_PCI_PRESENT=0
R2_GTX_1050_TI=0
for vendor_file in /sys/bus/pci/devices/*/vendor; do
    [[ -r "$vendor_file" ]] || continue
    R2_NVIDIA_VENDOR=""
    IFS= read -r R2_NVIDIA_VENDOR < "$vendor_file" || continue
    R2_NVIDIA_CLASS=""
    IFS= read -r R2_NVIDIA_CLASS < "${vendor_file%/vendor}/class" 2>/dev/null || continue
    if [[ "$R2_NVIDIA_VENDOR" == "0x10de" && "$R2_NVIDIA_CLASS" == 0x03* ]]; then
        R2_NVIDIA_PCI_PRESENT=1
        if [[ -r "${vendor_file%/vendor}/device" ]] &&
           IFS= read -r nvidia_device_id < "${vendor_file%/vendor}/device" &&
           [[ "$nvidia_device_id" == "0x1c82" ]]; then
            R2_GTX_1050_TI=1
        fi
    fi
done
R2_NVIDIA_QUERY_OK=0
R2_NVIDIA_GPU_NAMES=""
if command -v nvidia-smi >/dev/null 2>&1; then
    if R2_NVIDIA_GPU_NAMES="$(nvidia-smi --query-gpu=name --format=csv,noheader 2>/dev/null)" &&
       [[ -n "$R2_NVIDIA_GPU_NAMES" ]]; then
        R2_NVIDIA_QUERY_OK=1
    fi
fi
if [[ "$R2_NVIDIA_QUERY_OK" == "1" ]] &&
   printf '%s\n' "$R2_NVIDIA_GPU_NAMES" | grep -qi 'GTX 1050 Ti'; then
    R2_GTX_1050_TI=1
fi
if [[ "$R2_NVIDIA_PCI_PRESENT" == "1" && "$R2_NVIDIA_QUERY_OK" != "1" ]]; then
    echo "[GPU] NVIDIA PCI hardware detected. Ollama preflight will verify GPU placement." >&2
fi

# Match the interactive launcher's smaller default KV cache on the 4 GiB
# GTX 1050 Ti. Remember whether these values are defaults so a failed preflight
# may fall back conservatively without overriding explicit operator settings.
R2_OLLAMA_NUM_CTX_DEFAULTED="${R2_OLLAMA_NUM_CTX_DEFAULTED:-0}"
if [[ -z "${R2_OLLAMA_NUM_CTX:-}" && "$R2_GTX_1050_TI" == "1" ]]; then
    export R2_OLLAMA_NUM_CTX=8192
    R2_OLLAMA_NUM_CTX_DEFAULTED=1
fi
# Preserve default-vs-explicit provenance across the systemd-inhibit self-exec.
export R2_OLLAMA_NUM_CTX_DEFAULTED
log "Ollama context policy: R2_OLLAMA_NUM_CTX=${R2_OLLAMA_NUM_CTX:-adaptive}"

# Match the interactive launcher: prefer partial offload on the target 4 GiB
# GTX 1050 Ti, but keep automatic placement when that card is not installed.
# An explicit service environment override always takes precedence.
R2_OLLAMA_NUM_GPU_DEFAULTED="${R2_OLLAMA_NUM_GPU_DEFAULTED:-0}"
if [[ -z "${R2_OLLAMA_NUM_GPU+x}" ]]; then
    if [[ "$R2_GTX_1050_TI" == "1" ]]; then
        export R2_OLLAMA_NUM_GPU=20
    else
        export R2_OLLAMA_NUM_GPU=0
    fi
    R2_OLLAMA_NUM_GPU_DEFAULTED=1
fi
export R2_OLLAMA_NUM_GPU_DEFAULTED
log "Ollama GPU layer policy: R2_OLLAMA_NUM_GPU=$R2_OLLAMA_NUM_GPU"

# On the target GTX 1050 Ti, a successful CPU-only response is not sufficient
# to declare the requested mixed CPU/GPU policy ready.
R2_OLLAMA_REQUIRE_GPU_OFFLOAD=0
if [[ "$R2_NVIDIA_PCI_PRESENT" == "1" || "$R2_OLLAMA_NUM_GPU" != "0" ]]; then
    R2_OLLAMA_REQUIRE_GPU_OFFLOAD=1
fi
PREFLIGHT_GPU_ARGS=()
if [[ "$R2_OLLAMA_REQUIRE_GPU_OFFLOAD" == "1" ]]; then
    PREFLIGHT_GPU_ARGS=(--require-gpu-offload)
fi

# Acquire the sleep inhibitor before waiting for Ollama or doing any preflight.
# Re-enter this script under the inhibitor with real time; faketime is applied
# only to the final R2 process, never to systemd-inhibit or its checks.
if [[ "${R2_INHIBIT_ACTIVE:-0}" != "1" ]]; then
    if command -v systemd-inhibit >/dev/null 2>&1 &&
       systemd-inhibit --what=sleep --mode=block --who=R2-3PO \
           --why="Check R2-3PO sleep inhibitor support" /usr/bin/true >/dev/null 2>&1; then
        exec systemd-inhibit --what=sleep --mode=block --who=R2-3PO \
            --why="Keep R2-3PO running for its overnight session" \
            /usr/bin/env R2_INHIBIT_ACTIVE=1 "$0" "$@"
    else
        export R2_INHIBIT_UNAVAILABLE=1
    fi
fi

[[ "$(id -un)" == "r2" ]] || fail "must run as the dedicated Linux account 'r2' (systemd unit configures this)."
[[ -x "$R2_EXEC" ]] || fail "executable missing or not executable: $R2_EXEC; run tools/install_r2_overnight.sh first."
[[ -d "$R2_SOURCE" && -r "$R2_SOURCE" && -x "$R2_SOURCE" ]] || fail "source/runtime directory is not readable: $R2_SOURCE"
[[ -w "$R2_ROOT" ]] || fail "R2 runtime root is not writable by r2: $R2_ROOT"
[[ -w "$R2_SOURCE" ]] || fail "R2 source/database directory is not writable by r2: $R2_SOURCE (SQLite and persistent memory need write access)"
[[ -d "$R2_ROOT/R2_Diary" && -w "$R2_ROOT/R2_Diary" ]] || fail "R2 diary directory is missing or not writable by r2: $R2_ROOT/R2_Diary"
for database in "$R2_SOURCE/r2_memory.db" "$R2_SOURCE/r2_reality.db" "$R2_SOURCE/r2_fridge.db" "$R2_SOURCE/r2_rewards.db" "$R2_SOURCE/r2_addictions.db"; do
    [[ ! -L "$database" ]] || fail "refusing symlinked R2 database: $database"
    if [[ -e "$database" ]]; then
        [[ -f "$database" && -r "$database" && -w "$database" ]] || fail "existing database is not a readable/writable regular file for r2: $database"
    fi
done
command -v curl >/dev/null 2>&1 || fail "curl is required to check the local Ollama service."
command -v python3 >/dev/null 2>&1 || fail "python3 is required for the local Ollama model preflight."
command -v date >/dev/null 2>&1 || fail "date is required for R2's private clock."

# Missing sensory/media helpers should be visible in the journal instead of
# silently making a subsystem appear operational when its runtime is absent.
for helper in ffmpeg ffprobe pactl xdotool; do
    if ! command -v "$helper" >/dev/null 2>&1; then
        log "WARNING: $helper is unavailable; related Eyes/Ears/VLC/controller features may be degraded."
    fi
done
if ! command -v mpg123 >/dev/null 2>&1 &&
   ! command -v ffplay >/dev/null 2>&1 &&
   ! command -v mpv >/dev/null 2>&1; then
    log "WARNING: no local MP3 player (mpg123, ffplay, or mpv) is installed; beep/whistle playback cannot work."
fi
if ! command -v vlc >/dev/null 2>&1 ||
   ! python3 -c 'import vlc' >/dev/null 2>&1; then
    log "WARNING: VLC or python3-vlc is unavailable; the CRT VCR GUI cannot render tapes."
fi
if ! python3 -c 'import tkinter' >/dev/null 2>&1; then
    log "WARNING: Tkinter is unavailable; the TV and Observer desktop windows cannot open."
fi

FAKETIME_LIB="${R2_FAKETIME_LIB:-}"
if [[ -z "$FAKETIME_LIB" ]]; then
    for candidate in \
        /usr/lib/x86_64-linux-gnu/faketime/libfaketime.so.1 \
        /usr/lib/x86_64-linux-gnu/libfaketime.so.1 \
        /usr/lib/faketime/libfaketime.so.1 \
        /usr/local/lib/faketime/libfaketime.so.1 \
        /usr/local/lib/libfaketime.so.1; do
        if [[ -r "$candidate" ]]; then FAKETIME_LIB="$candidate"; break; fi
    done
fi
[[ -n "$FAKETIME_LIB" && -r "$FAKETIME_LIB" ]] || fail "libfaketime.so.1 not found. Install libfaketime outside R2's virtual-time environment; do not update package indexes from this launcher."

# Wait for the local model and verify one actual generation before entering the core.
# This is localhost-only; no model downloads or external network requests occur.
[[ -r "$R2_SOURCE/tools/preflight_ollama_model.py" ]] ||
    fail "shared Ollama inference preflight is missing: $R2_SOURCE/tools/preflight_ollama_model.py"
log "Waiting for local Llama 3.1 conversation and Qwen3-VL visual generation..."
if python3 "$R2_SOURCE/tools/preflight_ollama_model.py" --wait-seconds 60 --timeout 180 "${PREFLIGHT_GPU_ARGS[@]}"; then
    :
else
    R2_OLLAMA_PREFLIGHT_STATUS=$?
    # Keep overnight recovery aligned with the interactive launcher. Retry only
    # when GPU placement was selected by R2, and never alter an explicit context.
    if [[ "$R2_OLLAMA_PREFLIGHT_STATUS" == "75" &&
          "$R2_OLLAMA_NUM_GPU_DEFAULTED" == "1" &&
          "$R2_GTX_1050_TI" == "1" ]]; then
        R2_OLLAMA_PREFLIGHT_OK=0
        if [[ "$R2_OLLAMA_NUM_CTX_DEFAULTED" == "1" ]]; then
            R2_OLLAMA_NUM_GPU_INITIAL="$R2_OLLAMA_NUM_GPU"
            GPU_LAYER_CANDIDATES=("$R2_OLLAMA_NUM_GPU_INITIAL" 12 8 4)
        else
            GPU_LAYER_CANDIDATES=(12 8 4)
        fi
        for GPU_LAYERS in "${GPU_LAYER_CANDIDATES[@]}"; do
            export R2_OLLAMA_NUM_GPU="$GPU_LAYERS"
            if [[ "$R2_OLLAMA_NUM_CTX_DEFAULTED" == "1" ]]; then
                if [[ "$GPU_LAYERS" == "$R2_OLLAMA_NUM_GPU_INITIAL" ]]; then
                    CONTEXT_CANDIDATES=(4096 2048)
                else
                    CONTEXT_CANDIDATES=(8192 4096 2048)
                fi
                for CONTEXT_TOKENS in "${CONTEXT_CANDIDATES[@]}"; do
                    export R2_OLLAMA_NUM_CTX="$CONTEXT_TOKENS"
                    log "Retrying Ollama preflight with ${GPU_LAYERS} GPU layers and ${CONTEXT_TOKENS} context tokens."
                    if python3 "$R2_SOURCE/tools/preflight_ollama_model.py" --wait-seconds 30 --timeout 180 "${PREFLIGHT_GPU_ARGS[@]}"; then
                        R2_OLLAMA_PREFLIGHT_OK=1
                        break 2
                    elif [[ "$?" != "75" ]]; then
                        break 2
                    fi
                done
            else
                log "Retrying Ollama preflight with ${GPU_LAYERS} GPU layers and explicitly configured context ${R2_OLLAMA_NUM_CTX}."
                if python3 "$R2_SOURCE/tools/preflight_ollama_model.py" --wait-seconds 30 --timeout 180 "${PREFLIGHT_GPU_ARGS[@]}"; then
                    R2_OLLAMA_PREFLIGHT_OK=1
                    break
                elif [[ "$?" != "75" ]]; then
                    break
                fi
            fi
        done
        [[ "$R2_OLLAMA_PREFLIGHT_OK" == "1" ]] ||
            fail "Ollama did not pass preflight. See the last reported failure above; systemd will retry automatically."
    else
        fail "Ollama did not complete a real Llama 3.1 conversation and Qwen3-VL vision preflight under the active model policy. Check the local model/server; systemd will retry automatically."
    fi
fi

# Use the same fixed timestamp offset as the interactive launcher. Do not
# rebase the private clock to 1999 on each start: it must roll into 2000+ and
# remain continuous across service restarts.
REAL_EPOCH="$(date '+%s')"
[[ "$REAL_EPOCH" =~ ^-?[0-9]+$ ]] || fail "could not read the host system epoch."
REAL_NOW="$(date -d "@$REAL_EPOCH" '+%Y-%m-%d %H:%M:%S')" || fail "could not format the host system time."
FAKETIME_OFFSET=-852076800
R2_EPOCH=$((REAL_EPOCH + FAKETIME_OFFSET))
R2_START="$(date -d "@$R2_EPOCH" '+%Y-%m-%d %H:%M:%S')" || fail "could not calculate R2's private clock."

log "Host time: $REAL_NOW; R2 private time: $R2_START (fixed offset ${FAKETIME_OFFSET}s; host clock unchanged)."
log "Sound assets: $R2_FX_DIR"
SOUND_AUDIT="$R2_SOURCE/tools/audit_r2_sound_assets.py"
if [[ -f "$SOUND_AUDIT" ]]; then
    python3 "$SOUND_AUDIT" --root "$R2_FX_DIR" || log "WARNING: sound inventory failed; R2 core will still start without guaranteed beep/whistle playback."
else
    log "WARNING: sound asset audit script is missing: $SOUND_AUDIT"
fi

# Keep the host clock and service-manager tools on real time. Apply faketime only
# to R2 itself; otherwise systemd-inhibit would inherit the private clock.
R2_ENV=(/usr/bin/env
    "HOME=$R2_ROOT"
    "USER=r2"
    "LOGNAME=r2"
    "LD_PRELOAD=$FAKETIME_LIB"
    "FAKETIME=$FAKETIME_OFFSET"
    "FAKETIME_DONT_RESET=1"
    "FAKETIME_DONT_FAKE_MONOTONIC=1"
    "R2_SERVICE_MODE=1"
    "R2_OLLAMA_TIMEOUT_SECONDS=${R2_OLLAMA_TIMEOUT_SECONDS:-}"
    "R2_OLLAMA_NUM_GPU=$R2_OLLAMA_NUM_GPU"
    "R2_OLLAMA_NUM_CTX=${R2_OLLAMA_NUM_CTX:-}"
    "R2_FX_DIR=$R2_FX_DIR"
    "R2_OLLAMA_BASE_URL=$R2_OLLAMA_BASE_URL"
    "R2_GAMEBOY_CONSOLE=$R2_GAMEBOY_CONSOLE"
    "R2_GAMEBOY_EXECUTABLE=$R2_GAMEBOY_EXECUTABLE"
    "R2_GAMEBOY_ROOT=$R2_GAMEBOY_ROOT"
    "R2_GAMEBOY_DIR=$R2_GAMEBOY_DIR"
    "R2_VISION_MODEL=qwen3-vl:4b-instruct-q4_K_M"
    "$R2_EXEC")

# The inhibitor, when available, already wraps this entire runner and its child.
# The service still shuts down normally on systemctl stop or SIGTERM.
if [[ "${R2_INHIBIT_UNAVAILABLE:-0}" == "1" ]]; then
    log "WARNING: system sleep inhibition is unavailable; host suspend may pause the overnight session."
fi
exec "${R2_ENV[@]}"
