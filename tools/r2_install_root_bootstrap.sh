#!/usr/bin/env bash
# TRUSTED ROOT BOOTSTRAP. Install this file once as root-owned
# /usr/local/sbin/r2-3po-install, then invoke it through the unprivileged wrapper.
# It never executes source-tree scripts or installs unit contents as root.
set -euo pipefail

# Do not let an inherited PATH select attacker-controlled utilities for root
# filesystem/service operations. Keep the same known system path for child tools.
PATH="/usr/sbin:/usr/bin:/sbin:/bin"
export PATH
umask 077

# Any invocation that can start the real core is a final deployment action.
if [[ "${1:-}" != "--activate-reviewed" || "$#" -gt 2 ||
      ( "$#" -eq 2 && "${2:-}" != "--legacy-memory-only" ) ]]; then
    echo "[R2 installer] No action taken. Final activation requires --activate-reviewed after release signoff." >&2
    exit 2
fi

[[ "$EUID" -eq 0 ]] || {
    echo "[R2 installer] ERROR: this trusted bootstrap must be invoked as root via sudo." >&2
    exit 1
}

# Even this file exists in the mutable checkout before its one-time installation.
# Refuse to run that copy with privilege; only the protected installed path is valid.
BOOTSTRAP_PATH="/usr/local/sbin/r2-3po-install"
if [[ "$0" != "$BOOTSTRAP_PATH" || -L "$BOOTSTRAP_PATH" ||
      ! -f "$BOOTSTRAP_PATH" || "$(stat -c '%u' "$BOOTSTRAP_PATH")" != "0" ]]; then
    echo "[R2 installer] ERROR: refusing privileged execution outside the root-owned bootstrap path." >&2
    exit 1
fi
BOOTSTRAP_MODE="$(stat -c '%a' "$BOOTSTRAP_PATH")"
if (( (8#$BOOTSTRAP_MODE & 022) != 0 )); then
    echo "[R2 installer] ERROR: installed bootstrap must not be group/world-writable." >&2
    exit 1
fi

R2_ROOT="/home/x/R2_Home"
R2_SOURCE="$R2_ROOT/R2"
R2_EXEC="$R2_ROOT/r2"
RUNNER_SOURCE="$R2_SOURCE/tools/r2_service_runner.sh"
OLLAMA_RUNNER_SOURCE="$R2_SOURCE/tools/r2_ollama_runner.sh"
MODEL_COPY_SCRIPT="$R2_SOURCE/tools/copy_ollama_model.py"
R2_MODEL="llama3.1:8b"
R2_VISION_MODEL="qwen3-vl:4b-instruct-q4_K_M"
R2_OLLAMA_BASE_URL="http://127.0.0.1:11435"
SYSTEM_UNIT_DIR="/etc/systemd/system"
UNIT_DEST="$SYSTEM_UNIT_DIR/r2-3po.service"
OLLAMA_UNIT_DEST="$SYSTEM_UNIT_DIR/r2-ollama.service"
WANTS_DIR="$SYSTEM_UNIT_DIR/multi-user.target.wants"
R2_BUILD_DIR=""
TEMP_EXEC=""

log() { printf '[R2 installer] %s\n' "$*"; }
fail() { log "ERROR: $*"; exit 1; }
if [[ "$EUID" -eq 0 ]]; then ROOT_CMD=(); else ROOT_CMD=(sudo); fi
root_run() { "${ROOT_CMD[@]}" "$@"; }
run_as_r2() {
    if [[ "$EUID" -eq 0 ]]; then
        runuser -u r2 -- env HOME="$R2_ROOT" USER=r2 LOGNAME=r2 "$@"
    else
        sudo -u r2 -- env HOME="$R2_ROOT" USER=r2 LOGNAME=r2 "$@"
    fi
}

BACKUP_EXEC=""
PRIOR_EXEC_PRESENT=0
INSTALL_SUCCEEDED=0
NEW_EXEC_INSTALLED=0
CORE_START_ATTEMPTED=0
CORE_READY_INVOCATION=""
OLLAMA_STATE_CAPTURED=0
OLLAMA_WAS_ACTIVE=0
OLLAMA_STOP_ATTEMPTED=0
OLLAMA_NEW_START_ATTEMPTED=0
OLLAMA_ENABLED_STATE=""
CORE_ENABLED_STATE=""
UNIT_STAGING_DIR=""
UNIT_ROLLBACK_DIR=""
UNIT_REPLACE_DIR=""
UNIT_CHANGE_ATTEMPTED=0
BOOT_LINK_CHANGE_ATTEMPTED=0
WANTS_CREATED=0

cleanup_unit_staging() {
    if [[ -n "${UNIT_STAGING_DIR:-}" && -d "$UNIT_STAGING_DIR" ]]; then
        rm -rf -- "$UNIT_STAGING_DIR" ||
            log "WARNING: could not remove temporary unit staging directory: $UNIT_STAGING_DIR"
    fi
}

# Only the two embedded unit files and the two WantedBy links are owned by
# this installer. Never use disable as rollback: it removes other existing
# aliases/links, and enable cannot reconstruct a runtime-only installation.
unit_artifact_paths() {
    printf '%s\n' "$OLLAMA_UNIT_DEST" "$UNIT_DEST" \
        "$WANTS_DIR/r2-ollama.service" "$WANTS_DIR/r2-3po.service"
}

# Only trusted real directories may contain the privileged entries.
trusted_unit_directory() {
    local path="$1" owner mode
    [[ -d "$path" && ! -L "$path" ]] || return 1
    owner="$(stat -c '%u' -- "$path")" && mode="$(stat -c '%a' -- "$path")" || return 1
    [[ "$owner" == "$EUID" && "$mode" =~ ^[0-7]+$ ]] || return 1
    (( (8#$mode & 022) == 0 ))
}

validate_unit_parents() {
    trusted_unit_directory "$SYSTEM_UNIT_DIR" || return 1
    if [[ -e "$WANTS_DIR" || -L "$WANTS_DIR" ]]; then
        trusted_unit_directory "$WANTS_DIR" || return 1
    fi
}

unit_artifact_matches() {
    local saved="$1" actual="$2" a b
    if [[ -L "$saved" ]]; then
        [[ -L "$actual" ]] || return 1
        a="$(readlink -n -- "$saved" && printf .)" && b="$(readlink -n -- "$actual" && printf .)" || return 1
        [[ "$a" == "$b" ]] || return 1
    else
        [[ -f "$saved" && ! -L "$saved" && -f "$actual" && ! -L "$actual" ]] || return 1
        cmp -s -- "$saved" "$actual" || return 1
    fi
    a="$(stat -c '%u:%g:%a:%y' -- "$saved")" &&
    b="$(stat -c '%u:%g:%a:%y' -- "$actual")" &&
    [[ "$a" == "$b" ]]
}

capture_unit_configuration() {
    validate_unit_parents || return 1
    UNIT_ROLLBACK_DIR="$(mktemp -d /run/r2-3po-unit-rollback.XXXXXXXX)" || return 1
    chmod 0700 "$UNIT_ROLLBACK_DIR" || return 1
    local path links i=0
    while IFS= read -r path; do
        if [[ -L "$path" || -f "$path" ]]; then
            # Keep exact directory entries; do not sever shared hardlink identity.
            links="$(stat -c '%h' -- "$path")" || return 1
            [[ "$links" == 1 ]] || return 1
            cp -a -- "$path" "$UNIT_ROLLBACK_DIR/$i" &&
            unit_artifact_matches "$UNIT_ROLLBACK_DIR/$i" "$path" &&
            printf 'present\n' > "$UNIT_ROLLBACK_DIR/$i.state" || return 1
        elif [[ -e "$path" ]]; then
            log "ERROR: unexpected existing unit artifact: $path"
            return 1
        else
            printf 'absent\n' > "$UNIT_ROLLBACK_DIR/$i.state" || return 1
        fi
        i=$((i + 1))
    done < <(unit_artifact_paths)
    return 0
}

cleanup_unit_replacement() {
    [[ -n "$UNIT_REPLACE_DIR" ]] || return 0
    rm -f -- "$UNIT_REPLACE_DIR/artifact" &&
    rmdir -- "$UNIT_REPLACE_DIR" || return 1
    UNIT_REPLACE_DIR=""
}

# Both install and restoration replace the directory entry, not its target.
# Stage on the destination filesystem to make the rename atomic. The
# source is always the root-owned staging or rollback directory.
replace_unit_artifact() {
    local src="$1" dest="$2"
    cleanup_unit_replacement || return 1
    UNIT_REPLACE_DIR="$(mktemp -d -- "${dest%/*}/.r2-unit.XXXXXXXX")" || return 1
    if ! cp -a -- "$src" "$UNIT_REPLACE_DIR/artifact" ||
       ! mv -fT -- "$UNIT_REPLACE_DIR/artifact" "$dest"; then
        cleanup_unit_replacement || true
        return 1
    fi
    cleanup_unit_replacement
}

publish_unit_configuration() {
    # Set the mutation flag before the first replacement, including failure
    # or interruption between the two files.
    validate_unit_parents || return 1
    UNIT_CHANGE_ATTEMPTED=1
    replace_unit_artifact "$UNIT_STAGING_DIR/r2-ollama.service" "$OLLAMA_UNIT_DEST" &&
    replace_unit_artifact "$UNIT_STAGING_DIR/r2-3po.service" "$UNIT_DEST" &&
    root_run systemctl daemon-reload
}

# Keep an existing equivalent link as-is. Refuse a conflicting path just
# as ordinary non-forced enablement would; do not take over unrelated links.
publish_one_boot_link() {
    local unit="$1" path="$2" target resolved
    if [[ -L "$path" ]]; then
        target="$(readlink -fn -- "$unit" && printf .)" || return 1
        resolved="$(readlink -fn -- "$path" && printf .)" || return 1
        [[ "$target" == "$resolved" ]] || return 1
        return 0
    fi
    # Atomic creation without replacing an existing directory entry.
    [[ ! -e "$path" ]] || return 1
    ln -sT -- "$unit" "$path"
}

# The two embedded units have exactly one [Install] directive:
# WantedBy=multi-user.target. Create only those persistent links, after
# readiness, rather than letting enable/disable manipulate arbitrary prior
# runtime and custom link arrangements.
publish_boot_links() {
    validate_unit_parents || return 1
    BOOT_LINK_CHANGE_ATTEMPTED=1
    if [[ ! -d "$WANTS_DIR" ]]; then
        WANTS_CREATED=1
        mkdir -m 0755 -- "$WANTS_DIR" || return 1
    fi
    publish_one_boot_link "$OLLAMA_UNIT_DEST" "$WANTS_DIR/r2-ollama.service" &&
    publish_one_boot_link "$UNIT_DEST" "$WANTS_DIR/r2-3po.service" &&
    root_run systemctl daemon-reload &&
    [[ "$(root_run systemctl is-enabled r2-ollama.service 2>/dev/null || true)" == enabled ]] &&
    [[ "$(root_run systemctl is-enabled r2-3po.service 2>/dev/null || true)" == enabled ]]
}

unit_enablement() {
    local unit="$1" state load
    state="$(root_run systemctl is-enabled "$unit" 2>/dev/null || true)"
    if [[ -z "$state" ]]; then
        load="$(root_run systemctl show -p LoadState --value "$unit" 2>/dev/null)" || return 1
        [[ "$load" == not-found ]] || return 1
        state=not-found
    fi
    printf '%s\n' "$state"
}

# is-active --quiet can also succeed for a reloading unit. The previous
# model server must have a stable active/inactive disposition.
unit_active() {
    local state
    state="$(root_run systemctl is-active "$1" 2>/dev/null)" &&
    [[ "$state" == active ]]
}

unit_stopped() {
    local state status=0 enablement
    state="$(root_run systemctl is-active "$1" 2>/dev/null)" || status=$?
    case "$state:$status" in
        inactive:3|failed:3) return 0 ;;
        inactive:4|unknown:4|unknown:3)
            [[ "${2:-}" == not-found ]] || return 1
            enablement="$(unit_enablement "$1")" && [[ "$enablement" == not-found ]]
            ;;
        *) return 1 ;;
    esac
}

stop_failed_activation() {
    [[ "$CORE_START_ATTEMPTED" == "1" ]] || return 0
    if ! root_run systemctl stop r2-3po.service || ! unit_stopped r2-3po.service; then
        log "ERROR: could not verify R2 stopped; leaving the executable and unit configuration in place."
        return 1
    fi
    CORE_START_ATTEMPTED=0
}

restore_unit_configuration() {
    [[ "$UNIT_CHANGE_ATTEMPTED" == "1" ]] || return 0
    [[ -n "$UNIT_ROLLBACK_DIR" && -d "$UNIT_ROLLBACK_DIR" ]] || return 1
    validate_unit_parents || return 1
    if [[ "$OLLAMA_NEW_START_ATTEMPTED" == "1" ]]; then
        root_run systemctl stop r2-ollama.service >/dev/null 2>&1 &&
        unit_stopped r2-ollama.service || return 1
    fi
    local path prior expected actual i=0 failed=0
    while IFS= read -r path; do
        prior=""
        if ! IFS= read -r prior < "$UNIT_ROLLBACK_DIR/$i.state"; then
            failed=1
        elif (( i < 2 )); then
            if [[ "$prior" == present ]]; then
                if ! unit_artifact_matches "$UNIT_ROLLBACK_DIR/$i" "$path"; then
                    replace_unit_artifact "$UNIT_ROLLBACK_DIR/$i" "$path" &&
                    unit_artifact_matches "$UNIT_ROLLBACK_DIR/$i" "$path" || failed=1
                fi
            elif [[ "$prior" == absent ]]; then
                rm -f -- "$path" || failed=1
                [[ ! -e "$path" && ! -L "$path" ]] || failed=1
            else
                failed=1
            fi
        elif [[ "$prior" == present ]]; then
            # Existing boot links were never replaced, even when conflicting.
            unit_artifact_matches "$UNIT_ROLLBACK_DIR/$i" "$path" || failed=1
        elif [[ "$prior" == absent ]]; then
            if [[ -e "$path" || -L "$path" ]]; then
                expected="$OLLAMA_UNIT_DEST"
                (( i == 2 )) || expected="$UNIT_DEST"
                if [[ "$BOOT_LINK_CHANGE_ATTEMPTED" == "1" && -L "$path" ]] &&
                   actual="$(readlink -n -- "$path" && printf .)" && [[ "$actual" == "$expected." ]]; then
                    rm -f -- "$path" || failed=1
                else
                    failed=1
                fi
            fi
            [[ ! -e "$path" && ! -L "$path" ]] || failed=1
        else
            failed=1
        fi
        i=$((i + 1))
    done < <(unit_artifact_paths)
    if [[ "$WANTS_CREATED" == "1" && -d "$WANTS_DIR" ]]; then
        rmdir -- "$WANTS_DIR" || failed=1
    fi
    (( failed == 0 )) || return 1
    root_run systemctl daemon-reload || return 1
    local ollama_state core_state
    ollama_state="$(unit_enablement r2-ollama.service)" &&
    core_state="$(unit_enablement r2-3po.service)" &&
    [[ "$ollama_state" == "$OLLAMA_ENABLED_STATE" &&
       "$core_state" == "$CORE_ENABLED_STATE" ]] || return 1
    UNIT_CHANGE_ATTEMPTED=0
}

restore_ollama_activity() {
    [[ "$OLLAMA_STATE_CAPTURED" == "1" && "$OLLAMA_STOP_ATTEMPTED" == "1" ]] || return 0
    if [[ "$OLLAMA_WAS_ACTIVE" == "1" ]]; then
        if ! unit_active r2-ollama.service; then
            unit_stopped r2-ollama.service "$OLLAMA_ENABLED_STATE" || return 1
            root_run systemctl start r2-ollama.service >/dev/null 2>&1 || return 1
        fi
        unit_active r2-ollama.service
    else
        # Never start an originally inactive server to restore enablement.
        unit_stopped r2-ollama.service "$OLLAMA_ENABLED_STATE"
    fi
}

cleanup_on_exit() {
    local status=$?
    trap - EXIT
    trap '' INT TERM
    # There is one rollback owner for early errors, signals and activation failure.
    if [[ "$INSTALL_SUCCEEDED" != "1" && "$NEW_EXEC_INSTALLED" == "1" ]]; then
        rollback_previous_executable || log "ERROR: automatic executable rollback was incomplete."
    fi
    if [[ -n "${TEMP_EXEC:-}" ]]; then
        run_as_r2 rm -f -- "$TEMP_EXEC" || true
    fi
    if [[ -n "${R2_BUILD_DIR:-}" ]]; then
        run_as_r2 rmdir -- "$R2_BUILD_DIR" ||
            log "WARNING: could not remove temporary build directory: $R2_BUILD_DIR"
    fi

    # Restore the original configuration only after the failed core has
    # stopped and its executable has been restored/removed. No old service
    # is launched against replacement units or an un-restored executable.
    local rollback_ok=1
    if [[ "$INSTALL_SUCCEEDED" != "1" ]]; then
        if [[ "$CORE_START_ATTEMPTED" != "0" || "$NEW_EXEC_INSTALLED" != "0" ]]; then
            rollback_ok=0
        elif ! restore_unit_configuration; then
            log "ERROR: could not restore the original unit files or boot links."
            rollback_ok=0
        elif ! restore_ollama_activity; then
            log "ERROR: could not restore the private Ollama service's prior active state."
            rollback_ok=0
        fi
    fi
    cleanup_unit_replacement || log "WARNING: could not remove temporary unit replacement directory."
    cleanup_unit_staging
    if [[ -n "$UNIT_ROLLBACK_DIR" ]]; then
        if [[ "$rollback_ok" == "1" ]]; then
            rm -rf -- "$UNIT_ROLLBACK_DIR" ||
                log "WARNING: could not remove the private unit backup: $UNIT_ROLLBACK_DIR"
        else
            log "ERROR: unit rollback incomplete; original configuration retained at $UNIT_ROLLBACK_DIR."
        fi
    fi
    exit "$status"
}
trap cleanup_on_exit EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

wait_for_core_ready() {
    # The service runner allows two 180-second model requests per policy,
    # plus model discovery, across the initial policy and up to eleven retries.
    # Allow 90 minutes for that worst-case path and core initialization, but
    # stop immediately if the invocation fails or is replaced.
    local deadline=$((SECONDS + 90 * 60))
    local invocation current
    invocation="$(root_run systemctl show -p InvocationID --value r2-3po.service)" || return 1
    [[ "$invocation" =~ ^[[:xdigit:]]{32}$ && "$invocation" != "00000000000000000000000000000000" ]] || return 1
    while (( SECONDS < deadline )); do
        root_run systemctl is-active --quiet r2-3po.service || return 1
        current="$(root_run systemctl show -p InvocationID --value r2-3po.service)" || return 1
        [[ "$current" == "$invocation" ]] || return 1
        if root_run journalctl -u r2-3po.service "_SYSTEMD_INVOCATION_ID=$invocation" \
                -o cat --no-pager 2>/dev/null |
           grep -Fx "[R2 READY] Core initialized; entering shell." >/dev/null; then
            # The service could have stopped while the journal was being read.
            root_run systemctl is-active --quiet r2-3po.service || return 1
            current="$(root_run systemctl show -p InvocationID --value r2-3po.service)" || return 1
            [[ "$current" == "$invocation" ]] || return 1
            CORE_READY_INVOCATION="$invocation"
            return 0
        fi
        sleep 2
    done
    log "R2 core readiness was not observed before the 90-minute startup deadline."
    return 1
}

rollback_previous_executable() {
    stop_failed_activation || return 1
    if [[ "$PRIOR_EXEC_PRESENT" == "0" ]]; then
        run_as_r2 rm -f -- "$R2_EXEC" || return 1
        NEW_EXEC_INSTALLED=0
        log "Removed failed first-install executable; no previous executable existed."
        return 0
    fi
    if [[ -z "$BACKUP_EXEC" || ! -f "$BACKUP_EXEC" || -L "$BACKUP_EXEC" ]]; then
        log "ERROR: prior executable existed but its rollback copy is unavailable; leaving the candidate stopped."
        return 1
    fi
    local restore_exec=""
    if ! restore_exec="$(run_as_r2 mktemp "$R2_ROOT/r2.restore.XXXXXX")"; then
        log "ERROR: could not reserve a private rollback file."
        return 1
    fi
    if ! run_as_r2 cp "$BACKUP_EXEC" "$restore_exec" ||
       ! run_as_r2 chmod 0755 "$restore_exec" ||
       ! run_as_r2 mv -fT -- "$restore_exec" "$R2_EXEC"; then
        run_as_r2 rm -f "$restore_exec" || true
        log "ERROR: could not atomically restore the previous executable from $BACKUP_EXEC"
        return 1
    fi
    NEW_EXEC_INSTALLED=0
    log "Restored previous executable from $BACKUP_EXEC"
    log "R2 remains stopped for manual recovery; the previous executable will not be launched."
}

[[ -d "$R2_SOURCE" ]] || fail "expected source tree at $R2_SOURCE. Copy/clone this repository there first, then rerun."
[[ -f "$R2_SOURCE/Makefile" && -f "$RUNNER_SOURCE" && -f "$OLLAMA_RUNNER_SOURCE" && -f "$MODEL_COPY_SCRIPT" ]] || fail "repository files are incomplete; expected Makefile, both runners, and the model-copy tool."
id r2 >/dev/null 2>&1 || fail "Linux account 'r2' does not exist. Create the dedicated runtime account first."
command -v make >/dev/null 2>&1 || fail "make is missing."
command -v gcc >/dev/null 2>&1 || fail "gcc is missing."
command -v systemctl >/dev/null 2>&1 || fail "systemd/systemctl is required."
command -v curl >/dev/null 2>&1 || fail "curl is required."
command -v ollama >/dev/null 2>&1 || fail "ollama is required to run R2-owned inference."
command -v python3 >/dev/null 2>&1 || fail "python3 is required."

FAKETIME_FOUND=0
for candidate in \
    /usr/lib/x86_64-linux-gnu/faketime/libfaketime.so.1 \
    /usr/lib/x86_64-linux-gnu/libfaketime.so.1 \
    /usr/lib/faketime/libfaketime.so.1 \
    /usr/local/lib/faketime/libfaketime.so.1 \
    /usr/local/lib/libfaketime.so.1; do
    if [[ -r "$candidate" ]]; then FAKETIME_FOUND=1; break; fi
done
[[ "$FAKETIME_FOUND" -eq 1 ]] || fail "libfaketime.so.1 is missing. Install the libfaketime package before activation; do not update package indexes from this launcher."

# Capture prior definitions before stopping either service. Explicit masks,
# transient/generated units and aliases are administrator-owned configurations,
# not ordinary installed R2 units that this installer may take over.
OLLAMA_ENABLED_STATE="$(unit_enablement r2-ollama.service)" || fail "could not establish private Ollama enablement."
CORE_ENABLED_STATE="$(unit_enablement r2-3po.service)" || fail "could not establish R2 enablement."
for state in "$OLLAMA_ENABLED_STATE" "$CORE_ENABLED_STATE"; do
    case "$state" in
        enabled|enabled-runtime|linked|linked-runtime|disabled|static|indirect|not-found) ;;
        *) fail "unsupported or unknown prior service enablement ($state); original configuration left untouched." ;;
    esac
done
unit_stopped r2-3po.service "$CORE_ENABLED_STATE" ||
    fail "R2 service is active, transitioning, or its stopped state cannot be established."
if pgrep -x r2 >/dev/null 2>&1; then
    fail "an R2 process is already running. Shut it down before rebuilding so its executable and databases are not disturbed."
else
    [[ "$?" == 1 ]] || fail "could not verify that no R2 process is running."
fi
if unit_active r2-ollama.service; then
    OLLAMA_WAS_ACTIVE=1
else
    unit_stopped r2-ollama.service "$OLLAMA_ENABLED_STATE" ||
        fail "could not establish private Ollama's prior active state."
fi
trusted_unit_directory /etc && trusted_unit_directory /etc/systemd &&
    capture_unit_configuration || fail "could not capture the original service configuration."
OLLAMA_STATE_CAPTURED=1

# The existing design stores five SQLite databases inside R2/ alongside source code.
# The root and source directory must already be writable; create missing data-only
# folders as r2 so first-run setup does not leave them owned by the desktop account.
for path in "$R2_ROOT" "$R2_SOURCE"; do
    [[ -d "$path" ]] || fail "required persistent-data directory is missing: $path"
    run_as_r2 test -x "$path" || fail "Linux user r2 cannot traverse $path; fix directory permissions before activation."
    run_as_r2 test -r "$path" || fail "Linux user r2 cannot read $path; fix permissions before activation."
    run_as_r2 test -w "$path" || fail "Linux user r2 cannot write $path; SQLite, memories, and diary need persistent write access."
done
run_as_r2 mkdir -p \
    "$R2_ROOT/R2_Diary" \
    "$R2_ROOT/room/shelf" \
    "$R2_ROOT/room/box" \
    "$R2_ROOT/room/piggybank" \
    "$R2_ROOT/Pockets/Wallet" \
    "$R2_ROOT/fridge" \
    "$R2_ROOT/.ollama/models" || fail "could not create the runtime data directories as r2."
for path in "$R2_ROOT/R2_Diary" "$R2_ROOT/room" "$R2_ROOT/Pockets" "$R2_ROOT/fridge" "$R2_ROOT/.ollama" "$R2_ROOT/.ollama/models"; do
    run_as_r2 test -x "$path" && run_as_r2 test -r "$path" && run_as_r2 test -w "$path" ||
        fail "Linux user r2 needs read/write/traverse access to $path before activation."
done
for database in "$R2_SOURCE/r2_memory.db" "$R2_SOURCE/r2_reality.db" "$R2_SOURCE/r2_fridge.db" "$R2_SOURCE/r2_rewards.db" "$R2_SOURCE/r2_addictions.db"; do
    [[ ! -L "$database" ]] || fail "refusing symlinked R2 database: $database"
    if [[ -e "$database" ]]; then
        run_as_r2 test -f "$database" && run_as_r2 test -r "$database" && run_as_r2 test -w "$database" ||
            fail "existing database is not a readable/writable regular file for r2: $database"
    fi
done

# With R2 stopped, snapshot each existing store before activating the core.
# The normal path expects all five; the explicit legacy path verifies its source.
AUDIT_SCRIPT="$R2_SOURCE/tools/audit_r2_databases.py"
[[ -f "$AUDIT_SCRIPT" ]] || fail "database audit tool is missing: $AUDIT_SCRIPT"
SNAPSHOT_DIR="$R2_ROOT/audit-snapshot-$(date '+%Y%m%d-%H%M%S')"
log "Creating a private SQLite snapshot and checking database integrity..."
AUDIT_ARGS=(--root "$R2_SOURCE" --snapshot-dir "$SNAPSHOT_DIR"
    --gameboy-root "$R2_ROOT/Devices/GameBoyAdvance" --allow-native-provision)
# Cognitive paths are explicit deployment configuration, even when the
# current build is disabled. Never silently omit retained configured stores.
if [[ -n "${R2_COGNITIVE_WORKSPACE:-}${R2_COGNITIVE_QUEUE:-}${R2_COGNITIVE_INDEX:-}" ]]; then
    AUDIT_ARGS+=(--cognitive-workspace "${R2_COGNITIVE_WORKSPACE:-}"
        --cognitive-queue "${R2_COGNITIVE_QUEUE:-}"
        --cognitive-index "${R2_COGNITIVE_INDEX:-}")
fi
if [[ "${2:-}" == "--legacy-memory-only" ]]; then
    AUDIT_ARGS+=(--legacy-memory-only)
fi
run_as_r2 python3 "$AUDIT_SCRIPT" "${AUDIT_ARGS[@]}" ||
    fail "database snapshot/integrity audit failed. R2 was not activated; inspect the report and preserve the snapshot/source databases."
log "Database snapshot and integrity audit passed: $SNAPSHOT_DIR"

# Keep the desktop user's Ollama service untouched. Copy the already
# installed models into the dedicated r2-owned model store.
OLLAMA_STOP_ATTEMPTED=1
if ! root_run systemctl stop r2-ollama.service >/dev/null 2>&1; then
    [[ "$OLLAMA_ENABLED_STATE" == not-found ]] ||
        fail "private Ollama stop request failed; original configuration has not been replaced."
fi
unit_stopped r2-ollama.service "$OLLAMA_ENABLED_STATE" ||
    fail "could not verify that the private Ollama service stopped; refusing to mutate its model store."
if root_run pgrep -u r2 -x ollama >/dev/null 2>&1; then
    fail "an r2-owned Ollama process remains after the stop request; refusing to mutate its live model store."
else
    OLLAMA_PGREP_STATUS=$?
    [[ "$OLLAMA_PGREP_STATUS" -eq 1 ]] ||
        fail "could not verify that no r2-owned Ollama process remains; refusing to mutate its model store."
fi
# The model store belongs to r2. Run the copier without privilege: the source
# script and destination are both in r2-writable locations, so root must never
# execute this mutable Python file. Source model blobs are expected to be readable
# to the desktop account/runtime user; fail closed if host permissions deny that.
for model in "$R2_MODEL" "$R2_VISION_MODEL"; do
    log "Copying the already-installed $model into R2's private model store..."
    run_as_r2 python3 "$MODEL_COPY_SCRIPT" --model "$model" \
        --destination-root "$R2_ROOT/.ollama/models" --owner r2 ||
        fail "could not prepare R2's private model store. Ensure $model is installed in the existing local Ollama store."
done

# Reserve an exclusive runtime-owned directory beside the live executable.
# Make's clean target can only remove the candidate inside this directory.
R2_BUILD_DIR="$(run_as_r2 mktemp -d -- "$R2_ROOT/.r2-build.XXXXXXXX")" ||
    fail "could not reserve a private build directory."
TEMP_EXEC="$R2_BUILD_DIR/r2"
log "Compiling the complete C runtime..."
# The Makefile and all C sources live in the runtime-writable tree. Compile
# as r2 so a modified Makefile/source can never execute build commands as root.
run_as_r2 make -C "$R2_SOURCE" clean all TARGET="$TEMP_EXEC"
[[ -f "$TEMP_EXEC" && ! -L "$TEMP_EXEC" && -x "$TEMP_EXEC" ]] ||
    fail "build completed without producing a regular executable at $TEMP_EXEC."
run_as_r2 chmod 0755 "$TEMP_EXEC"

# Keep the newly built executable at TEMP_EXEC until the private Ollama
# service has passed its real inference preflight. A model-server failure must
# not replace the last known executable.

# Install both isolated model and R2 units. The FX collection stays on the host at R2_sounds/FX.
# These runner files live in the runtime-writable tree. Never chmod them as root:
# chmod follows symlinks, so a compromised r2 account could redirect the operation
# onto an unrelated host file. The r2 account owns this workspace and can set its
# own executable bits without privilege.
run_as_r2 chmod 0755 "$RUNNER_SOURCE" "$OLLAMA_RUNNER_SOURCE"

# Generate systemd units from this trusted, root-owned bootstrap. Never read
# privileged unit content from R2_SOURCE: that tree must remain writable by r2.
UNIT_STAGING_DIR="$(mktemp -d /run/r2-3po-install.XXXXXX)" ||
    fail "could not create a private root-owned unit staging directory."
chmod 0700 "$UNIT_STAGING_DIR"
cat > "$UNIT_STAGING_DIR/r2-ollama.service" <<'R2_OLLAMA_UNIT_EOF'
[Unit]
Description=R2-3PO isolated Ollama inference server (runs as r2)
Documentation=https://github.com/Xylin-Holstein/R2-3PO
After=network.target
Before=r2-3po.service
StartLimitIntervalSec=0

[Service]
Type=simple
User=r2
Group=r2
SupplementaryGroups=video render
WorkingDirectory=/home/x/R2_Home
Environment=HOME=/home/x/R2_Home
Environment=USER=r2
Environment=LOGNAME=r2
Environment=OLLAMA_HOST=127.0.0.1:11435
Environment=OLLAMA_MODELS=/home/x/R2_Home/.ollama/models
Environment=R2_MODEL=llama3.1:8b
Environment=R2_VISION_MODEL=qwen3-vl:4b-instruct-q4_K_M
# Apply egress isolation before the model server starts. This rule remains active
# for as long as this service is running, including when the R2 conversation
# service stops. Only the two local Ollama ports are allowed: 11435 for this service and 11434 for the interactive launcher.
ExecStartPre=+/bin/sh -c 'set -eu; while /usr/sbin/iptables -w -C OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK 2>/dev/null; do /usr/sbin/iptables -w -D OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK; done; /usr/sbin/iptables -w -N R2_OLLAMA_NETLOCK 2>/dev/null || true; /usr/sbin/iptables -w -F R2_OLLAMA_NETLOCK; /usr/sbin/iptables -w -A R2_OLLAMA_NETLOCK -o lo -d 127.0.0.1/32 -p tcp --dport 11435 -j ACCEPT;  /usr/sbin/iptables -w -A R2_OLLAMA_NETLOCK -o lo -d 127.0.0.1/32 -p tcp --dport 11434 -j ACCEPT;/usr/sbin/iptables -w -A R2_OLLAMA_NETLOCK -m conntrack --ctstate ESTABLISHED -o lo -s 127.0.0.1/32 -p tcp --sport 11435 -j ACCEPT;  /usr/sbin/iptables -w -A R2_OLLAMA_NETLOCK -m conntrack --ctstate ESTABLISHED -o lo -s 127.0.0.1/32 -p tcp --sport 11434 -j ACCEPT;/usr/sbin/iptables -w -A R2_OLLAMA_NETLOCK -j REJECT; /usr/sbin/iptables -w -I OUTPUT 1 -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK'
ExecStartPre=+/bin/sh -c 'set -eu; while /usr/sbin/ip6tables -w -C OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK 2>/dev/null; do /usr/sbin/ip6tables -w -D OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK; done; /usr/sbin/ip6tables -w -N R2_OLLAMA_NETLOCK 2>/dev/null || true; /usr/sbin/ip6tables -w -F R2_OLLAMA_NETLOCK; /usr/sbin/ip6tables -w -A R2_OLLAMA_NETLOCK -j REJECT; /usr/sbin/ip6tables -w -I OUTPUT 1 -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK'
ExecStart=/home/x/R2_Home/R2/tools/r2_ollama_runner.sh
ExecStopPost=+/bin/sh -c 'while /usr/sbin/iptables -w -C OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK 2>/dev/null; do /usr/sbin/iptables -w -D OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK 2>/dev/null || break; done; /usr/sbin/iptables -w -F R2_OLLAMA_NETLOCK 2>/dev/null || true; /usr/sbin/iptables -w -X R2_OLLAMA_NETLOCK 2>/dev/null || true; while /usr/sbin/ip6tables -w -C OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK 2>/dev/null; do /usr/sbin/ip6tables -w -D OUTPUT -m owner --uid-owner r2 -j R2_OLLAMA_NETLOCK 2>/dev/null || break; done; /usr/sbin/ip6tables -w -F R2_OLLAMA_NETLOCK 2>/dev/null || true; /usr/sbin/ip6tables -w -X R2_OLLAMA_NETLOCK 2>/dev/null || true; exit 0'
Restart=on-failure
RestartSec=5
KillSignal=SIGTERM
TimeoutStopSec=90
UMask=0077
StandardOutput=journal
StandardError=journal

[Install]
WantedBy=multi-user.target
R2_OLLAMA_UNIT_EOF

cat > "$UNIT_STAGING_DIR/r2-3po.service" <<'R2_SERVICE_UNIT_EOF'
[Unit]
Description=R2-3PO overnight companion
Documentation=https://github.com/Xylin-Holstein/R2-3PO
Wants=network-online.target r2-ollama.service
After=network-online.target r2-ollama.service sound.target
BindsTo=r2-ollama.service
StartLimitIntervalSec=0

[Service]
Type=simple
User=r2
Group=r2
# Permit the service to use local ALSA playback/capture devices when present.
# This is service-scoped; it does not add the r2 account to audio globally.
SupplementaryGroups=audio video render
WorkingDirectory=/home/x/R2_Home
Environment=R2_ROOT=/home/x/R2_Home
Environment=HOME=/home/x/R2_Home
Environment=R2_SOURCE=/home/x/R2_Home/R2
Environment=R2_EXEC=/home/x/R2_Home/r2
Environment=R2_FX_DIR=/home/x/R2_Home/R2_sounds/FX
Environment=R2_SERVICE_MODE=1
Environment=R2_MODEL=llama3.1:8b
Environment=R2_VISION_MODEL=qwen3-vl:4b-instruct-q4_K_M
Environment=R2_OLLAMA_BASE_URL=http://127.0.0.1:11435
# Per-UID egress isolation: only local Ollama TCP port 11435 is allowed for r2.
# These inline root commands avoid executing a mutable script from R2's
# runtime-writable source/data directory as root.
ExecStartPre=+/bin/sh -c 'set -eu; while /usr/sbin/iptables -w -C OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK 2>/dev/null; do /usr/sbin/iptables -w -D OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK; done; /usr/sbin/iptables -w -N R2_SVC_NETLOCK 2>/dev/null || true; /usr/sbin/iptables -w -F R2_SVC_NETLOCK; /usr/sbin/iptables -w -A R2_SVC_NETLOCK -o lo -d 127.0.0.1/32 -p tcp --dport 11435 -j ACCEPT; /usr/sbin/iptables -w -A R2_SVC_NETLOCK -m conntrack --ctstate ESTABLISHED -o lo -s 127.0.0.1/32 -p tcp --sport 11435 -j ACCEPT; /usr/sbin/iptables -w -A R2_SVC_NETLOCK -j REJECT; /usr/sbin/iptables -w -I OUTPUT 1 -m owner --uid-owner r2 -j R2_SVC_NETLOCK'
ExecStartPre=+/bin/sh -c 'set -eu; while /usr/sbin/ip6tables -w -C OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK 2>/dev/null; do /usr/sbin/ip6tables -w -D OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK; done; /usr/sbin/ip6tables -w -N R2_SVC_NETLOCK 2>/dev/null || true; /usr/sbin/ip6tables -w -F R2_SVC_NETLOCK; /usr/sbin/ip6tables -w -A R2_SVC_NETLOCK -j REJECT; /usr/sbin/ip6tables -w -I OUTPUT 1 -m owner --uid-owner r2 -j R2_SVC_NETLOCK'
ExecStart=/home/x/R2_Home/R2/tools/r2_service_runner.sh
# Always remove the temporary rules after service shutdown or failed startup.
ExecStopPost=+/bin/sh -c 'while /usr/sbin/iptables -w -C OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK 2>/dev/null; do /usr/sbin/iptables -w -D OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK 2>/dev/null || break; done; /usr/sbin/iptables -w -F R2_SVC_NETLOCK 2>/dev/null || true; /usr/sbin/iptables -w -X R2_SVC_NETLOCK 2>/dev/null || true; while /usr/sbin/ip6tables -w -C OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK 2>/dev/null; do /usr/sbin/ip6tables -w -D OUTPUT -m owner --uid-owner r2 -j R2_SVC_NETLOCK 2>/dev/null || break; done; /usr/sbin/ip6tables -w -F R2_SVC_NETLOCK 2>/dev/null || true; /usr/sbin/ip6tables -w -X R2_SVC_NETLOCK 2>/dev/null || true; exit 0'
Restart=always
RestartSec=10
KillSignal=SIGTERM
TimeoutStopSec=240
UMask=0077
StandardOutput=journal
StandardError=journal

[Install]
WantedBy=multi-user.target
R2_SERVICE_UNIT_EOF

# Both files were generated by this protected process. Set their final
# ownership/mode while still in private staging, never through a destination
# symlink. The original entries were captured before stopping either service.
chown root:root "$UNIT_STAGING_DIR/r2-ollama.service" "$UNIT_STAGING_DIR/r2-3po.service"
chmod 0644 "$UNIT_STAGING_DIR/r2-ollama.service" "$UNIT_STAGING_DIR/r2-3po.service"
publish_unit_configuration || fail "could not install the trusted embedded unit files."

log "Starting R2's dedicated Ollama server as user r2..."
OLLAMA_NEW_START_ATTEMPTED=1
if ! root_run systemctl start r2-ollama.service; then
    root_run systemctl --no-pager --full status r2-ollama.service || true
    root_run journalctl -u r2-ollama.service -n 80 --no-pager || true
    fail "R2's private Ollama server could not start. The existing user's Ollama service was not modified."
fi
# Match the exact default policy used by r2_service_runner.sh. A generic
# no-options probe can pass on CPU while the actual 20-layer/8192-context
# service configuration fails, so test the real policy before replacing R2.
NVIDIA_PCI_PRESENT=0
GTX_1050_TI=0
for vendor_file in /sys/bus/pci/devices/*/vendor; do
    [[ -r "$vendor_file" ]] || continue
    NVIDIA_VENDOR=""
    IFS= read -r NVIDIA_VENDOR < "$vendor_file" || continue
    NVIDIA_CLASS=""
    IFS= read -r NVIDIA_CLASS < "${vendor_file%/vendor}/class" 2>/dev/null || continue
    if [[ "$NVIDIA_VENDOR" == "0x10de" && "$NVIDIA_CLASS" == 0x03* ]]; then
        NVIDIA_PCI_PRESENT=1
        if [[ -r "${vendor_file%/vendor}/device" ]] &&
           IFS= read -r nvidia_device_id < "${vendor_file%/vendor}/device" &&
           [[ "$nvidia_device_id" == "0x1c82" ]]; then
            GTX_1050_TI=1
        fi
    fi
done
NVIDIA_QUERY_OK=0
NVIDIA_GPU_NAMES=""
if command -v nvidia-smi >/dev/null 2>&1; then
    if NVIDIA_GPU_NAMES="$(nvidia-smi --query-gpu=name --format=csv,noheader 2>/dev/null)" &&
       [[ -n "$NVIDIA_GPU_NAMES" ]]; then
        NVIDIA_QUERY_OK=1
    fi
fi
if [[ "$NVIDIA_QUERY_OK" == "1" ]] &&
   printf '%s\n' "$NVIDIA_GPU_NAMES" | grep -qi 'GTX 1050 Ti'; then
    GTX_1050_TI=1
fi
if [[ "$NVIDIA_PCI_PRESENT" == "1" && "$NVIDIA_QUERY_OK" != "1" ]]; then
    echo "[GPU] NVIDIA PCI hardware detected. Ollama preflight will verify GPU placement." >&2
fi

PREFLIGHT_GPU=0
PREFLIGHT_CTX=""
PREFLIGHT_POLICY_DEFAULTED=0
PREFLIGHT_GPU_ARGS=()
if [[ "$GTX_1050_TI" == "1" ]]; then
    PREFLIGHT_GPU=20
    PREFLIGHT_CTX=8192
    PREFLIGHT_POLICY_DEFAULTED=1
fi
if [[ "$NVIDIA_PCI_PRESENT" == "1" || "$PREFLIGHT_GPU" != "0" ]]; then
    PREFLIGHT_GPU_ARGS=(--require-gpu-offload)
fi
log "Preflight GPU/context policy: R2_OLLAMA_NUM_GPU=$PREFLIGHT_GPU R2_OLLAMA_NUM_CTX=${PREFLIGHT_CTX:-adaptive}"
probe_placement() {
    run_as_r2 env R2_MODEL="$R2_MODEL" R2_OLLAMA_BASE_URL="$R2_OLLAMA_BASE_URL" \
        R2_OLLAMA_NUM_GPU="$1" R2_OLLAMA_NUM_CTX="$2" \
        python3 "$R2_SOURCE/tools/preflight_ollama_model.py" \
        --wait-seconds "$3" --timeout 180 "${PREFLIGHT_GPU_ARGS[@]}"
}

if probe_placement "$PREFLIGHT_GPU" "$PREFLIGHT_CTX" 60; then
    PREFLIGHT_STATUS=0
else
    PREFLIGHT_STATUS=$?
fi
if [[ "$PREFLIGHT_STATUS" == "75" && "$PREFLIGHT_POLICY_DEFAULTED" == "1" ]]; then
    for layers in 20 12 8 4; do
        contexts=(8192 4096 2048)
        if [[ "$layers" == 20 ]]; then contexts=(4096 2048); fi
        for tokens in "${contexts[@]}"; do
            log "Retrying GTX 1050 Ti preflight with $layers GPU layers and $tokens context tokens."
            if probe_placement "$layers" "$tokens" 30; then
                PREFLIGHT_STATUS=0
                break 2
            else
                PREFLIGHT_STATUS=$?
                if [[ "$PREFLIGHT_STATUS" != 75 ]]; then break 2; fi
            fi
        done
    done
fi
if [[ "$PREFLIGHT_STATUS" != 0 ]]; then
    fail "R2's private Ollama server failed text and vision preflight. The previous R2 executable was preserved."
fi

# Preserve the last known executable only after the private model is usable.
# Refuse symlinks and unexpected file types rather than backing up an ambiguous target.
if [[ -L "$R2_EXEC" ]]; then
    fail "refusing symlinked existing executable: $R2_EXEC"
fi
if [[ -e "$R2_EXEC" ]]; then
    [[ -f "$R2_EXEC" && -x "$R2_EXEC" ]] ||
        fail "existing executable is not a regular executable file: $R2_EXEC"
    PRIOR_EXEC_PRESENT=1
    BACKUP_EXEC="$(run_as_r2 mktemp "$R2_ROOT/r2.previous.XXXXXX")" ||
        fail "could not reserve a rollback copy path as r2."
    if ! run_as_r2 cp "$R2_EXEC" "$BACKUP_EXEC"; then
        run_as_r2 rm -f "$BACKUP_EXEC"
        BACKUP_EXEC=""
        fail "could not preserve the previous executable; existing installation was left untouched."
    fi
    run_as_r2 chmod 0755 "$BACKUP_EXEC"
    log "Previous executable preserved at $BACKUP_EXEC"
fi

# The EXIT trap must also cover a signal immediately after the rename.
# Restoring the previous state is safe even when the rename itself failed.
NEW_EXEC_INSTALLED=1
run_as_r2 mv -fT -- "$TEMP_EXEC" "$R2_EXEC"
run_as_r2 chmod 0755 "$R2_EXEC"

log "Starting the reviewed R2 release..."
CORE_START_ATTEMPTED=1
if ! root_run systemctl start r2-3po.service; then
    root_run systemctl --no-pager --full status r2-3po.service || true
    root_run journalctl -u r2-3po.service -n 100 --no-pager || true
    fail "systemd could not start R2. Activation did not complete; inspect the reported preflight/dependency issue and rollback result."
fi

# Type=simple becomes active before ExecStart finishes its dependency checks.
# Require a core-emitted readiness marker as well as active systemd state.
if ! wait_for_core_ready; then
    root_run systemctl --no-pager --full status r2-3po.service || true
    root_run journalctl -u r2-3po.service -n 100 --no-pager || true
    fail "R2 did not reach active state. Inspect the service logs and rollback result before retrying deployment."
fi

if ! publish_boot_links; then
    fail "R2 reached readiness, but could not be enabled at boot. Inspect service state before retrying."
fi

if ! root_run systemctl is-active --quiet r2-3po.service ||
   [[ "$(root_run systemctl show -p InvocationID --value r2-3po.service)" != "$CORE_READY_INVOCATION" ]]; then
    fail "R2 invocation changed during boot-link publication; activation was not completed."
fi

INSTALL_SUCCEEDED=1
log "R2 core initialization was observed; service is active and enabled for boot."
root_run systemctl --no-pager --full status r2-3po.service || true
log "Live logs: journalctl -u r2-3po.service -f"
log "Stop cleanly: sudo systemctl stop r2-3po.service"
