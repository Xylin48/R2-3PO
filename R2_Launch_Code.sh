#!/bin/bash

# Older shortcuts may still pass the former desktop activation flag.
if [[ "${1:-}" == "--activate-reviewed" ]]; then
    shift
fi
if [[ "$#" -gt 1 || ( "$#" -eq 1 && "$1" != "--legacy-memory-only" ) ]]; then
    echo "[R2 launcher] No action taken. Usage: $0 [--legacy-memory-only]" >&2
    exit 2
fi

R2_ROOT="/home/x/R2_Home"
# Keep the Game Boy CLI and the shell's state reader on the same configured root.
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
R2_SOURCE="$R2_ROOT/R2"
R2_EXEC="$R2_ROOT/r2"
R2_FX_DIR="${R2_FX_DIR:-$R2_ROOT/R2_sounds/FX}"
R2_OLLAMA_BASE_URL="${R2_OLLAMA_BASE_URL:-http://127.0.0.1:11434}"
if [[ "$R2_OLLAMA_BASE_URL" != "http://127.0.0.1:11434" ]]; then
    echo "ERROR: Interactive R2 must use its permitted local Ollama endpoint 127.0.0.1:11434."
    echo "Unset R2_OLLAMA_BASE_URL or set it to http://127.0.0.1:11434."
    exit 1
fi
export R2_OLLAMA_BASE_URL

# Use R2's Linux home for per-user libraries. Project paths use R2_ROOT.
if ! id r2 >/dev/null 2>&1; then echo "ERROR: Dedicated Linux account r2 does not exist."; exit 1; fi
R2_UID="$(id -u r2)"
R2_GID="$(id -g r2)"
R2_HOME_DIR="/home/r2"
if [[ ! "$R2_UID" =~ ^[0-9]+$ || ! "$R2_GID" =~ ^[0-9]+$ ]]; then
    echo "ERROR: Could not resolve the dedicated r2 account identity."
    exit 1
fi

# Give R2 runtime commands the device groups they need without permanently
# changing account membership. Preserve r2's existing groups, then add the
# host audio/video GIDs for speaker/microphone and camera access when present.
R2_RUNTIME_GROUPS="$(id -G r2 | tr ' ' ',')"
for DEVICE_GROUP in audio video; do
    if DEVICE_GID="$(getent group "$DEVICE_GROUP" 2>/dev/null | cut -d: -f3)" &&
       [[ "$DEVICE_GID" =~ ^[0-9]+$ ]]; then
        case ",$R2_RUNTIME_GROUPS," in
            *,"$DEVICE_GID",*) ;;
            *) R2_RUNTIME_GROUPS+=",${DEVICE_GID}" ;;
        esac
    fi
done

# Drop privileges before executing any project or runtime command.
R2_HANDOFF=(sudo -n setpriv --reuid="$R2_UID" --regid="$R2_GID" --groups="$R2_RUNTIME_GROUPS" --
    env HOME="$R2_HOME_DIR" USER=r2 LOGNAME=r2)
run_as_r2() {
    "${R2_HANDOFF[@]}" "$@"
}

R2_NETWORK_LOCK_ACTIVE=0
OBSERVER_XHOST_GRANTED=0
OBSERVER_PID=""
R2_DIAGNOSTICS_DIR=""
R2_BUILD_DIR=""
TEMP_EXEC=""

# Observer/display cleanup must run for every exit path, not only after R2
# returns normally. In particular, an early launch failure after opening the
# X-server permission must not leave a stale observer or grant behind.
r2_observer_cleanup() {
    if [[ -n "${OBSERVER_PID:-}" ]]; then
        kill "$OBSERVER_PID" 2>/dev/null || true
        wait "$OBSERVER_PID" 2>/dev/null || true
        OBSERVER_PID=""
    fi
    if [[ "${OBSERVER_XHOST_GRANTED:-0}" -eq 1 ]]; then
        xhost -SI:localuser:r2 >/dev/null 2>&1 || true
        OBSERVER_XHOST_GRANTED=0
    fi
}

r2_remove_network_jumps() {
    local binary="$1" chain="$2"
    while sudo -n "$binary" -w -C OUTPUT -m owner --uid-owner "$R2_UID" -j "$chain" >/dev/null 2>&1; do
        sudo -n "$binary" -w -D OUTPUT -m owner --uid-owner "$R2_UID" -j "$chain" || return 1
    done
}
r2_remove_network_family() {
    local binary="$1" chain="$2"
    command -v "$binary" >/dev/null 2>&1 || return 0
    r2_remove_network_jumps "$binary" "$chain" || true
    if sudo -n "$binary" -w -S "$chain" >/dev/null 2>&1; then
        sudo -n "$binary" -w -F "$chain" || return 1
        sudo -n "$binary" -w -X "$chain" || return 1
    fi
}
r2_remove_network_lock() {
    r2_remove_network_family iptables R2_3PO_UID_NETLOCK || return 1
    r2_remove_network_family ip6tables R2_3PO_UID_NETLOCK || return 1
}
r2_build_cleanup() {
    if [[ -n "$R2_BUILD_DIR" ]]; then
        [[ -z "$TEMP_EXEC" ]] || run_as_r2 rm -f -- "$TEMP_EXEC" || true
        if run_as_r2 rmdir -- "$R2_BUILD_DIR"; then
            R2_BUILD_DIR=""
            TEMP_EXEC=""
        else
            echo "WARNING: Could not remove temporary build directory: $R2_BUILD_DIR" >&2
        fi
    fi
}
r2_network_cleanup() {
    local exit_status=$?
    trap - EXIT
    r2_observer_cleanup
    r2_build_cleanup
    if [[ -n "$R2_DIAGNOSTICS_DIR" ]]; then
        rm -f -- "$R2_DIAGNOSTICS_DIR/Debug.txt"
        rmdir -- "$R2_DIAGNOSTICS_DIR"
    fi
    if [[ "$R2_NETWORK_LOCK_ACTIVE" -eq 1 ]]; then
        if r2_remove_network_lock; then
            echo "[Network] R2-only network lock removed."
        else
            echo "WARNING: Could not fully remove R2-only network rules; inspect iptables/ip6tables." >&2
        fi
    fi
    exit "$exit_status"
}
trap r2_network_cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

r2_apply_network_lock() {
    command -v iptables >/dev/null 2>&1 || { echo "ERROR: iptables is missing; refusing to launch without R2 network isolation."; return 1; }
    command -v ip6tables >/dev/null 2>&1 || { echo "ERROR: ip6tables is missing; refusing to launch without IPv6 isolation."; return 1; }
    sudo -n true >/dev/null 2>&1 || { echo "ERROR: non-interactive sudo is required to apply the R2-only network lock."; return 1; }
    r2_remove_network_jumps iptables R2_3PO_UID_NETLOCK || return 1
    r2_remove_network_jumps ip6tables R2_3PO_UID_NETLOCK || return 1
    sudo -n iptables -w -S R2_3PO_UID_NETLOCK >/dev/null 2>&1 || sudo -n iptables -w -N R2_3PO_UID_NETLOCK || return 1
    sudo -n ip6tables -w -S R2_3PO_UID_NETLOCK >/dev/null 2>&1 || sudo -n ip6tables -w -N R2_3PO_UID_NETLOCK || return 1
    sudo -n iptables -w -F R2_3PO_UID_NETLOCK || return 1
    sudo -n ip6tables -w -F R2_3PO_UID_NETLOCK || return 1
    # Permit only local Ollama TCP. No wireless interface is disabled and the
    # OUTPUT owner match leaves the desktop user's network traffic untouched.
    sudo -n iptables -w -A R2_3PO_UID_NETLOCK -o lo -d 127.0.0.1/32 -p tcp --dport 11434 -j ACCEPT || return 1
    sudo -n iptables -w -A R2_3PO_UID_NETLOCK -m conntrack --ctstate ESTABLISHED -o lo -s 127.0.0.1/32 -p tcp --sport 11434 -j ACCEPT || return 1
    sudo -n iptables -w -A R2_3PO_UID_NETLOCK -j REJECT || return 1
    sudo -n ip6tables -w -A R2_3PO_UID_NETLOCK -j REJECT || return 1
    sudo -n iptables -w -I OUTPUT 1 -m owner --uid-owner "$R2_UID" -j R2_3PO_UID_NETLOCK || return 1
    if ! sudo -n ip6tables -w -I OUTPUT 1 -m owner --uid-owner "$R2_UID" -j R2_3PO_UID_NETLOCK; then
        r2_remove_network_lock
        return 1
    fi
    R2_NETWORK_LOCK_ACTIVE=1
    echo "[Network] Linux user r2 may access only local Ollama at 127.0.0.1:11434."
}


# Detect NVIDIA hardware independently of nvidia-smi. If the PCI device is
# present, require Ollama to verify GPU placement even if the host query fails.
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

# Keep the default KV cache within a safer budget on the 4 GiB GTX 1050 Ti.
# Remember which values are defaults so failed preflight can retry conservatively
# without overriding explicit operator settings.
R2_OLLAMA_NUM_CTX_DEFAULTED=0
if [[ -z "${R2_OLLAMA_NUM_CTX:-}" && "$R2_GTX_1050_TI" == "1" ]]; then
    export R2_OLLAMA_NUM_CTX=8192
    R2_OLLAMA_NUM_CTX_DEFAULTED=1
    echo "[GPU] GTX 1050 Ti detected; limiting default Ollama context to 8192 tokens."
fi

# On this host the GTX 1050 Ti has 4 GiB VRAM. Request a partial layer
# offload by default instead of forcing the entire model into limited VRAM.
# An explicit environment value always wins; 0 leaves placement automatic.
R2_OLLAMA_NUM_GPU_DEFAULTED=0
if [[ -z "${R2_OLLAMA_NUM_GPU+x}" ]]; then
    if [[ "$R2_GTX_1050_TI" == "1" ]]; then
        export R2_OLLAMA_NUM_GPU=20
        R2_OLLAMA_NUM_GPU_DEFAULTED=1
        echo "[GPU] NVIDIA GeForce GTX 1050 Ti detected; requesting 20 model layers on GPU."
    else
        export R2_OLLAMA_NUM_GPU=0
        R2_OLLAMA_NUM_GPU_DEFAULTED=1
        echo "[GPU] GTX 1050 Ti not detected; leaving placement automatic."
    fi
else
    export R2_OLLAMA_NUM_GPU
    echo "[GPU] Using configured R2_OLLAMA_NUM_GPU=$R2_OLLAMA_NUM_GPU."
fi

# If this launch is requesting GPU layers on the target card, require Ollama's
# process report to confirm actual VRAM allocation rather than accepting a
# CPU-only generation as a successful GPU preflight.
R2_OLLAMA_PREFLIGHT_ARGS=()
if [[ "$R2_NVIDIA_PCI_PRESENT" == "1" || "$R2_OLLAMA_NUM_GPU" != "0" ]]; then
    R2_OLLAMA_PREFLIGHT_ARGS=(--require-gpu-offload)
fi

# Hold one interactive lifecycle reservation before checking the core or
# touching shared network/display state. The core independently locks R2_HOME.
# Use the installation-directory inode so there is no replaceable lock file.
if ! command -v flock >/dev/null 2>&1 ||
   ! exec {R2_LAUNCH_LOCK}<"$R2_ROOT" ||
   ! flock -n "$R2_LAUNCH_LOCK"; then
    echo "ERROR: Unable to reserve the interactive R2 launcher. Another launch may be active." >&2
    exit 1
fi

# The interactive launcher and the overnight service share persistent databases.
# Never start a second core against those same files.
if command -v systemctl >/dev/null 2>&1 &&
   systemctl is-active --quiet r2-3po.service 2>/dev/null; then
    echo "ERROR: R2's overnight service is already running."
    echo "Stop it with: sudo systemctl stop r2-3po.service"
    echo "This prevents two R2 cores from writing the same databases concurrently."
    exit 1
fi

# The service check alone does not catch a second interactive launcher.
if ! command -v pgrep >/dev/null 2>&1; then
    echo "ERROR: pgrep is required to check for an existing R2 core."
    exit 1
fi
if pgrep -x r2 >/dev/null 2>&1; then
    echo "ERROR: An R2 core is already running."
    echo "Stop the existing R2 session before launching another; both would write the same databases."
    exit 1
fi

# Check from the desktop account before restricting r2 to port 11434.
# Otherwise an independently started server on 11435 can escape detection
# while still sharing the GPU with the desktop Ollama service.
if { command -v systemctl >/dev/null 2>&1 &&
     systemctl is-active --quiet r2-ollama.service 2>/dev/null; } ||
   curl --noproxy 127.0.0.1 --silent --fail --max-time 2 \
       http://127.0.0.1:11435/api/tags >/dev/null 2>&1; then
    echo "ERROR: The separate R2 Ollama service or API on port 11435 is active."
    echo "Stop that server before interactive launch so both Ollama servers do not compete for the GPU."
    exit 1
fi

echo "[Network] Applying R2-only network isolation..."
if ! r2_apply_network_lock; then
    r2_remove_network_lock
    echo "ERROR: R2 network isolation could not be verified; R2 was NOT launched."
    exit 1
fi
echo

# Run the read-only deployment preflight before touching workspace state,
# compiling, installing packages, starting the observer, or launching R2.
R2_PREFLIGHT="$R2_SOURCE/tools/preflight_r2_hardware.sh"
echo "========================================"
echo "       R2-3PO DEPLOYMENT PREFLIGHT"
echo "========================================"
echo
if [[ ! -r "$R2_PREFLIGHT" ]]; then
    echo "ERROR: Read-only deployment preflight is missing:"
    echo "       $R2_PREFLIGHT"
    echo "Copy tools/preflight_r2_hardware.sh into the R2 source tree first."
    if [[ -t 0 ]]; then read -r -p "Press Enter to exit..."; fi
    exit 1
fi
if ! run_as_r2 env R2_ROOT="$R2_ROOT" R2_SOURCE="$R2_SOURCE" R2_EXEC="$R2_EXEC" \
     R2_FX_DIR="$R2_FX_DIR" bash "$R2_PREFLIGHT"; then
    echo
    echo "R2 launch cancelled: preflight reported one or more failures."
    echo "Correct the [FAIL] items above, then run the launcher again."
    if [[ -t 0 ]]; then read -r -p "Press Enter to exit..."; fi
    exit 1
fi
echo
echo "Preflight finished. Review any [WARN] items above."
if [[ -t 0 ]]; then
    read -r -p "Press Enter to continue launching R2, or Ctrl+C to cancel..." || exit 1
fi
echo

echo "========================================"
echo "        R2-3PO LAUNCH SEQUENCE"
echo "========================================"
echo

if [[ ! -d "$R2_ROOT" ]]; then
    echo "ERROR: R2 workspace root does not exist: $R2_ROOT"
    exit 1
fi

cd "$R2_ROOT" || {
    echo "ERROR: Could not enter R2 workspace."
    read -p "Press Enter to exit..."
    exit 1
}

# Match the overnight installer's required-store and relationship checks.
# The separate hardware report does not open SQLite.
echo "[preflight] Checking the SQLite stores for final activation..."
R2_DATABASE_AUDIT="$R2_SOURCE/tools/audit_r2_databases.py"
AUDIT_ARGS=(--root "$R2_SOURCE" --gameboy-root "$R2_GAMEBOY_ROOT" --allow-native-provision)
# Cognitive paths are explicit deployment configuration, even when the
# current build is disabled. Never silently omit retained configured stores.
if [[ -n "${R2_COGNITIVE_WORKSPACE:-}${R2_COGNITIVE_QUEUE:-}${R2_COGNITIVE_INDEX:-}" ]]; then
    AUDIT_ARGS+=(--cognitive-workspace "${R2_COGNITIVE_WORKSPACE:-}"
        --cognitive-queue "${R2_COGNITIVE_QUEUE:-}"
        --cognitive-index "${R2_COGNITIVE_INDEX:-}")
fi
if [[ "${1:-}" == "--legacy-memory-only" ]]; then
    if ! SNAPSHOT_DIR="$(run_as_r2 mktemp -d "$R2_ROOT/audit-snapshot-desktop.XXXXXX")"; then
        echo "ERROR: Could not create the database snapshot directory. R2 was not launched."
        exit 1
    fi
    echo "[preflight] Legacy database snapshot directory: $SNAPSHOT_DIR"
    AUDIT_ARGS+=(--snapshot-dir "$SNAPSHOT_DIR" --legacy-memory-only)
fi
if ! run_as_r2 python3 "$R2_DATABASE_AUDIT" "${AUDIT_ARGS[@]}"; then
    echo "ERROR: Database audit failed. R2 was not launched."
    exit 1
fi

# Create only the established workspace directories if they are missing.
# Reality.c uses these same paths; never create parallel lowercase pockets/fridge trees.
echo "[0/4] Checking R2 workspace directories..."
R2_DIRS=(
    "$R2_ROOT/R2"
    "$R2_ROOT/R2_Diary"
    "$R2_ROOT/R2_Log"
    "$R2_ROOT/room"
    "$R2_ROOT/room/shelf"
    "$R2_ROOT/room/box"
    "$R2_ROOT/room/piggybank"
    "$R2_ROOT/Pockets"
    "$R2_ROOT/Pockets/Wallet"
    "$R2_ROOT/fridge"
)
for DIR in "${R2_DIRS[@]}"; do
    # Runtime-owned directories must be created as r2. Creating a missing
    # directory as the desktop login user would leave it mode 0755 and
    # unwritable by R2, causing SQLite/diary/world-state writes to fail later.
    if ! run_as_r2 mkdir -p "$DIR"; then
        echo "ERROR: Could not create workspace directory as r2: $DIR"
        echo "Check that r2 can traverse and write the workspace root."
        read -p "Press Enter to exit..."
        exit 1
    fi
done
echo "Workspace directories are ready."
echo

# Fail early unless the local multimodal model completes a real generation.
# The shared check is localhost-only and does not download models or contact the internet.
echo "[preflight] Checking the local Ollama API and required model..."
if [[ ! -r "$R2_SOURCE/tools/preflight_ollama_model.py" ]]; then
    echo "ERROR: shared Ollama inference preflight is missing."
    echo "R2 was NOT launched."
    read -p "Press Enter to exit..."
    exit 1
fi
if run_as_r2 env \
    R2_OLLAMA_BASE_URL="$R2_OLLAMA_BASE_URL" \
    R2_OLLAMA_NUM_CTX="${R2_OLLAMA_NUM_CTX:-}" \
    R2_OLLAMA_NUM_GPU="$R2_OLLAMA_NUM_GPU" \
    R2_OLLAMA_TIMEOUT_SECONDS="${R2_OLLAMA_TIMEOUT_SECONDS:-}" \
    python3 "$R2_SOURCE/tools/preflight_ollama_model.py" --timeout 180 "${R2_OLLAMA_PREFLIGHT_ARGS[@]}"; then
    :
else
    R2_OLLAMA_PREFLIGHT_STATUS=$?
    if [[ "$R2_OLLAMA_PREFLIGHT_STATUS" == "75" &&
          "$R2_OLLAMA_NUM_GPU_DEFAULTED" == "1" &&
          "$R2_GTX_1050_TI" == "1" ]]; then
        R2_OLLAMA_PREFLIGHT_OK=0
        # Try reducing KV-cache context at the original layer count before
        # reducing layer offload. If context was explicitly configured, keep
        # it operator-controlled and retry only the layer count.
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
                    echo "[GPU] Retrying foreground preflight with ${GPU_LAYERS} GPU layers and ${CONTEXT_TOKENS} context tokens."
                    if run_as_r2 env \
                        R2_OLLAMA_BASE_URL="$R2_OLLAMA_BASE_URL" \
                        R2_OLLAMA_NUM_CTX="$R2_OLLAMA_NUM_CTX" \
                        R2_OLLAMA_NUM_GPU="$R2_OLLAMA_NUM_GPU" \
                        R2_OLLAMA_TIMEOUT_SECONDS="${R2_OLLAMA_TIMEOUT_SECONDS:-}" \
                        python3 "$R2_SOURCE/tools/preflight_ollama_model.py" --timeout 180 "${R2_OLLAMA_PREFLIGHT_ARGS[@]}"; then
                        R2_OLLAMA_PREFLIGHT_OK=1
                        break 2
                    elif [[ "$?" != "75" ]]; then
                        break 2
                    fi
                done
            else
                echo "[GPU] Retrying foreground preflight with ${GPU_LAYERS} GPU layers and explicitly configured context ${R2_OLLAMA_NUM_CTX}."
                if run_as_r2 env \
                    R2_OLLAMA_BASE_URL="$R2_OLLAMA_BASE_URL" \
                    R2_OLLAMA_NUM_CTX="$R2_OLLAMA_NUM_CTX" \
                    R2_OLLAMA_NUM_GPU="$R2_OLLAMA_NUM_GPU" \
                    R2_OLLAMA_TIMEOUT_SECONDS="${R2_OLLAMA_TIMEOUT_SECONDS:-}" \
                    python3 "$R2_SOURCE/tools/preflight_ollama_model.py" --timeout 180 "${R2_OLLAMA_PREFLIGHT_ARGS[@]}"; then
                    R2_OLLAMA_PREFLIGHT_OK=1
                    break
                elif [[ "$?" != "75" ]]; then
                    break
                fi
            fi
        done
        if [[ "$R2_OLLAMA_PREFLIGHT_OK" != "1" ]]; then
            echo "ERROR: The model did not pass preflight. See the last reported failure above."
            echo "R2 was NOT launched; check the local model/server logs."
            read -p "Press Enter to exit..."
            exit 1
        fi
    else
        echo
        echo "R2 was NOT launched."
        echo "The real model preflight failed. See its reported cause above."
        echo "Start the local Ollama service and ensure 'ollama list' includes both required models."
        echo "Missing models can be installed later: ollama pull llama3.1:8b; ollama pull qwen3-vl:4b-instruct-q4_K_M"
        echo "Then launch R2 again."
        read -p "Press Enter to exit..."
        exit 1
    fi
fi
echo

# Voice transcription is optional for typed chat, but must be configured for spoken input.
if [[ -z "${R2_WHISPER_MODEL:-}" ]]; then
    echo "[speech] Local Whisper is not configured; typed chat and vision can still run."
    echo "[speech] To enable voice-to-chat, see: $R2_SOURCE/docs/local-speech-input.md"
elif ! run_as_r2 test -r "$R2_WHISPER_MODEL"; then
    echo "[speech] WARNING: R2 cannot read R2_WHISPER_MODEL=$R2_WHISPER_MODEL"
    echo "[speech] Voice-to-chat will be unavailable until the model path and permissions are corrected."
else
    echo "[speech] Local Whisper model is readable by r2; verify whisper-cli is installed or set R2_WHISPER_CLI."
fi
echo

# TV.py and install_tv.sh should be copied into R2/ with the other downloaded
# source files. Install if missing, or refresh the installed GUI if the source
# has changed. The installer creates room/TV/ and VCR_Tapes/ at their canonical paths.
TV_SOURCE="$R2_SOURCE/TV.py"
TV_INSTALLER="$R2_SOURCE/install_tv.sh"
TV_DIR="$R2_ROOT/room/TV"
if [[ -f "$TV_SOURCE" && -f "$TV_INSTALLER" ]]; then
    TV_INSTALLER_HASH="$(sha256sum < "$TV_INSTALLER" | cut -d ' ' -f1)"
    INSTALLED_TV_HASH=""
    if [[ -r "$TV_DIR/.installer-sha256" ]]; then
        INSTALLED_TV_HASH="$(< "$TV_DIR/.installer-sha256")"
    fi
    if [[ ! -x "$TV_DIR/run_tv.sh" || ! -f "$TV_DIR/TV.desktop" ||
          ! -f "$TV_DIR/TV.py" || -z "$TV_INSTALLER_HASH" ||
          "$TV_INSTALLER_HASH" != "$INSTALLED_TV_HASH" ]] ||
          ! cmp -s "$TV_SOURCE" "$TV_DIR/TV.py"; then
        echo "Installing/updating R2's TV device..."
        if ! run_as_r2 env \
            R2_ROOT="$R2_ROOT" R2_SOURCE="$R2_SOURCE" \
            R2_HOME="$R2_ROOT" R2_TV_DIR="$TV_DIR" \
            bash "$TV_INSTALLER"; then
            echo "WARNING: TV installer failed. R2 will continue startup; TV needs attention."
        fi
    else
        echo "TV device is already installed and up to date."
    fi
else
    echo "TV install skipped: copy TV.py and install_tv.sh into $R2_SOURCE to enable automatic installation."
fi
echo

echo "[1/4] Checking R2 source modules..."
echo

REQUIRED_FILES=(
    "$R2_SOURCE/r2.c"
    "$R2_SOURCE/r2.h"
    "$R2_SOURCE/r2_input.h"
    "$R2_SOURCE/r2_context_budget.h"
    "$R2_SOURCE/r2_evidence.h"
    "$R2_SOURCE/r2_evidence_sqlite.h"
    "$R2_SOURCE/r2_evidence_identity.h"
    "$R2_SOURCE/r2_evidence_identity_sqlite.h"

    "$R2_SOURCE/r2_diary.c"
    "$R2_SOURCE/r2_diary.h"

    "$R2_SOURCE/Log.c"
    "$R2_SOURCE/Log.h"

    "$R2_SOURCE/Reality.c"
    "$R2_SOURCE/Reality.h"

    "$R2_SOURCE/Addiction.c"
    "$R2_SOURCE/Addiction.h"

    "$R2_SOURCE/Reward.c"
    "$R2_SOURCE/Reward.h"

    "$R2_SOURCE/Visual.c"
    "$R2_SOURCE/Visual.h"

    "$R2_SOURCE/Ears.c"
    "$R2_SOURCE/AudioDiscovery.c"
    "$R2_SOURCE/AudioCapture.c"
    "$R2_SOURCE/AudioFile.c"
    "$R2_SOURCE/Ears.h"
    "$R2_SOURCE/AudioDiscovery.h"
    "$R2_SOURCE/AudioCapture.h"
    "$R2_SOURCE/AudioFile.h"

    "$R2_SOURCE/Eyes.c"
    "$R2_SOURCE/Eyes.h"
    "$R2_SOURCE/V-Webcam.py"

    "$R2_SOURCE/R2Sounds.c"
    "$R2_SOURCE/R2Sounds.h"

    "$R2_SOURCE/R2Reply.c"
    "$R2_SOURCE/R2Reply.h"
    "$R2_SOURCE/Imagination.c"
    "$R2_SOURCE/Imagination.h"
    "$R2_SOURCE/SensoryJournal.c"
    "$R2_SOURCE/SensoryJournal.h"

    "$R2_SOURCE/AlternateSelf.c"
    "$R2_SOURCE/AlternateSelf.h"

    "$R2_SOURCE/Observer.py"

    "$R2_SOURCE/shell.c"
    "$R2_SOURCE/shell.h"
    "$R2_SOURCE/holidays/XmasShell.c"
    "$R2_SOURCE/holidays/XmasShell.h"
    "$R2_SOURCE/holidays/SpookyShell.c"
    "$R2_SOURCE/holidays/SpookyShell.h"
)

R2_COGNITIVE_CFLAGS=()
R2_COGNITIVE_LIBS=()
R2_COGNITIVE_ENV=()
if [[ "${R2_ENABLE_COGNITIVE_INTEGRATION:-0}" == 1 ]]; then
    if [[ "${R2_COGNITIVE_WORKSPACE:-}" != /* || "${R2_COGNITIVE_QUEUE:-}" != /* ||
          "${R2_COGNITIVE_INDEX:-}" != /* ]]; then
        echo "ERROR: Cognitive integration requires three explicit absolute database paths."
        exit 1
    fi
    REQUIRED_FILES+=("$R2_SOURCE/r2_ci_scheduler_runtime.h")
    R2_COGNITIVE_CFLAGS=(-DR2_ENABLE_COGNITIVE_INTEGRATION)
    R2_COGNITIVE_LIBS=(-lcrypto)
    R2_COGNITIVE_ENV=(
        "R2_COGNITIVE_WORKSPACE=$R2_COGNITIVE_WORKSPACE"
        "R2_COGNITIVE_QUEUE=$R2_COGNITIVE_QUEUE"
        "R2_COGNITIVE_INDEX=$R2_COGNITIVE_INDEX"
        "R2_COGNITIVE_ENROLL=${R2_COGNITIVE_ENROLL:-0}"
        "R2_COGNITIVE_REASONING=${R2_COGNITIVE_REASONING:-0}"
    )
fi

for FILE in "${REQUIRED_FILES[@]}"; do
    if [ ! -f "$FILE" ]; then
        echo "ERROR: Missing R2 source file:"
        echo "       $FILE"
        echo
        echo "R2 was NOT launched."
        read -p "Press Enter to exit..."
        exit 1
    fi
done

echo "All R2 source modules found."
echo

# Sound assets are read by the separate r2 Linux account. Check access as that
# account now, so a /home permission mismatch is reported before conversation
# markers silently fail. An absent collection is non-fatal to R2 itself.
R2_FX_DIR="${R2_FX_DIR:-/home/x/R2_Home/R2_sounds/FX}"
SOUND_AUDIT="$R2_SOURCE/tools/audit_r2_sound_assets.py"
if [ -f "$SOUND_AUDIT" ]; then
    if ! run_as_r2 \
            python3 "$SOUND_AUDIT" --root "$R2_FX_DIR"; then
        echo "WARNING: r2 could not complete the sound asset inventory."
        echo "R2 will still start; beep/whistle markers may have no matching audio."
    fi
elif run_as_r2 bash -c 'test -d "$1" && test -r "$1" && find "$1" -maxdepth 1 -type f -iname "*.mp3" -print -quit | grep -q .' _ "$R2_FX_DIR"; then
    echo "State-aware sound assets are readable by r2: $R2_FX_DIR"
else
    echo "WARNING: r2 cannot find readable MP3 effects in: $R2_FX_DIR"
    echo "R2 will still start; beep/whistle markers may have no matching audio."
fi
echo

echo "[2/4] Configuring R2 private clock..."
echo

FAKETIME_LIB=""

FAKETIME_PATHS=(
    "/usr/lib/x86_64-linux-gnu/faketime/libfaketime.so.1"
    "/usr/lib/x86_64-linux-gnu/libfaketime.so.1"
    "/usr/lib/faketime/libfaketime.so.1"
    "/usr/local/lib/faketime/libfaketime.so.1"
    "/usr/local/lib/libfaketime.so.1"
)

# ------------------------------------------------------------
# FIND LIBFAKETIME
# ------------------------------------------------------------

for PATH_CHECK in "${FAKETIME_PATHS[@]}"; do
    if [ -f "$PATH_CHECK" ]; then
        FAKETIME_LIB="$PATH_CHECK"
        break
    fi
done

# ------------------------------------------------------------
# AUTOMATICALLY INSTALL LIBFAKETIME IF MISSING
#
# IMPORTANT:
# We intentionally DO NOT run "apt-get update".
#
# R2's virtual clock is deliberately set in the past.
# Package-management operations must therefore happen outside
# R2's virtual-time environment.
#
# apt uses whatever package metadata is already installed on
# the host system.
# ------------------------------------------------------------

if [ -z "$FAKETIME_LIB" ]; then
    echo "libfaketime was not found."
    echo
    echo "Installing libfaketime from the existing package cache..."
    echo

    if ! command -v apt-get >/dev/null 2>&1; then
        echo "ERROR: apt-get is not available."
        echo "Cannot automatically install libfaketime."
        echo
        echo "R2 was NOT launched."
        read -p "Press Enter to exit..."
        exit 1
    fi

    sudo apt-get install -y libfaketime

    status=$?

    if [ $status -ne 0 ]; then
        echo
        echo "========================================"
        echo "ERROR: libfaketime installation failed."
        echo "========================================"
        echo
        echo "The existing package information may not"
        echo "contain libfaketime."
        echo
        echo "R2 was NOT launched."
        read -p "Press Enter to exit..."
        exit $status
    fi

    # Search again after installation.
    FAKETIME_LIB=""

    for PATH_CHECK in "${FAKETIME_PATHS[@]}"; do
        if [ -f "$PATH_CHECK" ]; then
            FAKETIME_LIB="$PATH_CHECK"
            break
        fi
    done
fi

# ------------------------------------------------------------
# VERIFY INSTALLATION
# ------------------------------------------------------------

if [ -z "$FAKETIME_LIB" ]; then
    echo
    echo "========================================"
    echo "ERROR: libfaketime could not be located."
    echo "========================================"
    echo
    echo "The package installation completed, but"
    echo "libfaketime.so.1 could not be found."
    echo
    echo "R2 was NOT launched."
    read -p "Press Enter to exit..."
    exit 1
fi

echo "libfaketime ready:"
echo "    $FAKETIME_LIB"
echo

# ------------------------------------------------------------
# R2 PRIVATE CONTINUOUS CLOCK
#
# Keep one fixed timestamp offset. Recomputing an offset from "current date
# with year 1999" on every launch silently rewinds the clock at year rollover.
# This offset maps the 2026-10-13 baseline to 1999-10-13 and then lets the
# virtual clock advance naturally into 2000, 2001, and beyond, including across
# process restarts. Only R2 receives the offset; the host clock is untouched.
# ------------------------------------------------------------

REAL_EPOCH="$(date '+%s')"
if [[ ! "$REAL_EPOCH" =~ ^-?[0-9]+$ ]]; then
    echo "ERROR: Could not read the real system epoch."
    echo "R2 was NOT launched."
    exit 1
fi
REAL_NOW="$(date -d "@$REAL_EPOCH" '+%Y-%m-%d %H:%M:%S')"
FAKETIME_OFFSET=-852076800
R2_EPOCH=$((REAL_EPOCH + FAKETIME_OFFSET))
if ! R2_START="$(date -d "@$R2_EPOCH" '+%Y-%m-%d %H:%M:%S' 2>/dev/null)" || [[ -z "$R2_START" ]]; then
    echo "ERROR: Could not calculate R2 virtual time from the fixed clock offset."
    echo "R2 was NOT launched."
    exit 1
fi

echo "Real system time:"
echo "    $REAL_NOW"
echo

echo "R2 virtual time:"
echo "    $R2_START"
echo

echo "R2 clock offset:"
echo "    ${FAKETIME_OFFSET} seconds"
echo

echo "R2 clock mode:"
echo "    PRIVATE / CONTINUOUS (fixed offset; no relaunch reset)"
echo
echo "The Linux system clock will NOT be changed."
echo "R2's clock will roll naturally through year boundaries and remain continuous on relaunch."
echo

echo "[3/4] Recompiling R2..."
echo

# Reserve an exclusive directory as the runtime user on the same filesystem
# as the live executable. No predictable PID path or check/create race.
if ! R2_BUILD_DIR="$(run_as_r2 mktemp -d -- "$R2_ROOT/.r2-build.XXXXXXXX")"; then
    echo "ERROR: Could not reserve a private build directory."
    echo "R2 was NOT launched."
    exit 1
fi
TEMP_EXEC="$R2_BUILD_DIR/r2"

run_as_r2 gcc -std=c11 -Wall -Wextra -Werror -O2 "${R2_COGNITIVE_CFLAGS[@]}" \
    "$R2_SOURCE/r2.c" \
    "$R2_SOURCE/shell.c" \
    "$R2_SOURCE/holidays/XmasShell.c" \
    "$R2_SOURCE/holidays/SpookyShell.c" \
    "$R2_SOURCE/r2_diary.c" \
    "$R2_SOURCE/Log.c" \
    "$R2_SOURCE/Reality.c" \
    "$R2_SOURCE/Addiction.c" \
    "$R2_SOURCE/Reward.c" \
    "$R2_SOURCE/AlternateSelf.c" \
    "$R2_SOURCE/Imagination.c" \
    "$R2_SOURCE/SensoryJournal.c" \
    "$R2_SOURCE/Visual.c" \
    "$R2_SOURCE/Ears.c" \
    "$R2_SOURCE/AudioDiscovery.c" \
    "$R2_SOURCE/AudioCapture.c" \
    "$R2_SOURCE/AudioFile.c" \
    "$R2_SOURCE/Eyes.c" \
    "$R2_SOURCE/R2Sounds.c" \
    "$R2_SOURCE/R2Reply.c" \
    -o "$TEMP_EXEC" \
    -lcurl \
    -lsqlite3 \
    -lpthread \
    -ljson-c \
    -lpulse-simple \
    -lpulse \
    -lm "${R2_COGNITIVE_LIBS[@]}"

status=$?

if [ $status -ne 0 ]; then
    r2_build_cleanup
    echo
    echo "========================================"
    echo "ERROR: R2 compilation failed."
    echo "The previous executable was preserved; R2 was NOT launched."
    echo "========================================"
    echo
    read -p "Press Enter to exit..."
    exit $status
fi

if ! run_as_r2 test -f "$TEMP_EXEC" || ! run_as_r2 test ! -L "$TEMP_EXEC" ||
   ! run_as_r2 chmod 0755 "$TEMP_EXEC" || ! run_as_r2 mv -fT -- "$TEMP_EXEC" "$R2_EXEC"; then
    r2_build_cleanup
    echo "ERROR: Could not atomically install the newly compiled R2 executable."
    echo "The previous executable was preserved if replacement had not completed; R2 was NOT launched."
    exit 1
fi

echo
r2_build_cleanup
echo "Compilation successful."
echo "Executable updated:"
echo "    $R2_EXEC"
echo
echo "Conversation model: llama3.1:8b"
echo "Visual perception model: qwen3-vl:4b-instruct-q4_K_M"
echo "Required local models: llama3.1:8b and qwen3-vl:4b-instruct-q4_K_M"
echo
echo "Modules compiled:"
echo "    r2.c"
echo "    shell.c"
echo "    holidays/XmasShell.c"
echo "    holidays/SpookyShell.c"
echo "    r2_diary.c"
echo "    Log.c"
echo "    Reality.c"
echo "    Addiction.c"
echo "    Reward.c"
echo "    AlternateSelf.c"
echo "    Visual.c"
echo "    Ears.c"
echo "    AudioDiscovery.c"
echo "    AudioCapture.c"
echo "    AudioFile.c"
echo "    Eyes.c"
echo "    R2Sounds.c"
echo "    R2Reply.c"
echo "    Imagination.c"
echo "    SensoryJournal.c"
echo

echo "[4/4] Transitioning to Linux user: r2..."
echo

echo "Launching the read-only observer window..."
echo

# The observer must run as r2 to read the private Life Log database, but
# the desktop X server normally rejects that separate Linux user. Grant only
# r2 access to this local X server, then revoke it when R2 exits.
if [ -n "${DISPLAY:-}" ] && command -v xhost >/dev/null 2>&1 && xhost +SI:localuser:r2 >/dev/null 2>&1; then
    OBSERVER_XHOST_GRANTED=1
    # Don't pass the desktop user's cookie or R2's virtual-clock environment.
    "${R2_HANDOFF[@]}" env -u XAUTHORITY DISPLAY="${DISPLAY}" \
        python3 "$R2_SOURCE/Observer.py" {R2_LAUNCH_LOCK}<&- &
    OBSERVER_PID=$!
else
    echo "WARNING: Could not authorize r2 for the desktop display; skipping Observer window."
    echo "R2 will still launch normally."
fi

echo "Launching R2..."
printf 'R2 diagnostics are saved in %s.\n' "$R2_ROOT/R2_Log/Debug.txt"
echo

# The terminal runs as the desktop user. Mirror the live stream into a
# private temporary file so the saved log can remain accessible only to r2.
R2_DIAGNOSTICS_TERMINAL=()
if command -v ptyxis >/dev/null 2>&1; then
    R2_DIAGNOSTICS_TERMINAL=(ptyxis --new-window --title="R2 Diagnostics" --)
elif command -v x-terminal-emulator >/dev/null 2>&1; then
    R2_DIAGNOSTICS_TERMINAL=(x-terminal-emulator -e)
fi
R2_MIRROR_DIAGNOSTICS=0
exec {R2_CORE_STDERR}>&2
if [[ "${R2_LIVE_DIAGNOSTICS:-0}" == 1 ]]; then
    if [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" && ${#R2_DIAGNOSTICS_TERMINAL[@]} -gt 0 ]] &&
       R2_DIAGNOSTICS_DIR="$(mktemp -d -- /tmp/r2-diagnostics.XXXXXX)" &&
       : >"$R2_DIAGNOSTICS_DIR/Debug.txt"; then
        exec {R2_CORE_STDERR}>&-
        exec {R2_CORE_STDERR}>>"$R2_DIAGNOSTICS_DIR/Debug.txt"
        R2_MIRROR_DIAGNOSTICS=1
        "${R2_DIAGNOSTICS_TERMINAL[@]}" tail --pid="$$" -n +1 -f -- \
            "$R2_DIAGNOSTICS_DIR/Debug.txt" {R2_LAUNCH_LOCK}<&- </dev/null >/dev/null 2>&1 &
    else
        echo "WARNING: Could not open the live diagnostics window. See the saved Debug.txt." >&2
    fi
fi

# Apply the private clock only to the core and its children.
run_as_r2 env "${R2_COGNITIVE_ENV[@]}" \
    DISPLAY="${DISPLAY:-}" \
    R2_SOURCE="$R2_SOURCE" \
    XAUTHORITY="${XAUTHORITY:-}" \
    LD_PRELOAD="$FAKETIME_LIB" \
    FAKETIME="${FAKETIME_OFFSET}" \
    FAKETIME_DONT_RESET=1 \
    FAKETIME_DONT_FAKE_MONOTONIC=1 \
    R2_OLLAMA_BASE_URL="$R2_OLLAMA_BASE_URL" \
    R2_OLLAMA_NUM_CTX="${R2_OLLAMA_NUM_CTX:-}" \
    R2_OLLAMA_TIMEOUT_SECONDS="${R2_OLLAMA_TIMEOUT_SECONDS:-}" \
    R2_OLLAMA_NUM_GPU="${R2_OLLAMA_NUM_GPU}" \
    R2_OLLAMA_TRACE_PROMPTS="${R2_OLLAMA_TRACE_PROMPTS:-}" \
    R2_WHISPER_MODEL="${R2_WHISPER_MODEL:-}" \
    R2_WHISPER_CLI="${R2_WHISPER_CLI:-}" \
    R2_GAMEBOY_CONSOLE="$R2_GAMEBOY_CONSOLE" \
    R2_GAMEBOY_EXECUTABLE="$R2_GAMEBOY_EXECUTABLE" \
    R2_GAMEBOY_ROOT="$R2_GAMEBOY_ROOT" \
    R2_GAMEBOY_DIR="$R2_GAMEBOY_DIR" \
    R2_CAMERA_DEVICE="${R2_CAMERA_DEVICE:-/dev/video0}" \
    R2_VISION_MODEL="qwen3-vl:4b-instruct-q4_K_M" \
    R2_FX_DIR="$R2_FX_DIR" \
    bash -c '
        if [[ "$3" == 1 ]]; then
            : >>"$2" || exit 1
            exec "$1" 2> >(tee -a -- "$2" >&2)
        fi
        exec "$1" 2>>"$2"
    ' _ "$R2_EXEC" "$R2_ROOT/R2_Log/Debug.txt" "$R2_MIRROR_DIAGNOSTICS" 2>&"$R2_CORE_STDERR"

status=$?
exec {R2_CORE_STDERR}>&-

# Also clean up immediately after a normal R2 exit; the EXIT trap is an
# idempotent fallback for all early exits and signals.
r2_observer_cleanup

echo
echo "========================================"
echo "R2 exited with status: $status"
echo "========================================"
echo

read -p "Press Enter to close..."
exit $status
