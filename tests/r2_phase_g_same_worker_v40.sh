#!/usr/bin/env bash
set -euo pipefail
root="$RUNNER_TEMP/v40-same-worker"
mkdir -p "$root/retained"
run_arm() (
  SCOPE="$1"
  case "$SCOPE" in
    control) SOURCE=6773acfedebf25a64ce43ec0fa35838df887448f ;;
    candidate) SOURCE=5e438f36c70ee302065ee6bb2bdf84050f9849fd ;;
    *) return 1 ;;
  esac
  R2_EVIDENCE_DIR="$root/$SCOPE-input"
  checkout="$root/$SCOPE-checkout"
  git worktree add --detach "$checkout" "$SOURCE"
  cd "$checkout"
  set -euo pipefail
  mkdir -p "$R2_EVIDENCE_DIR/run"
  test "$(git rev-parse HEAD)" = "$SOURCE"
  test "$(git hash-object r2_ci_prepared_recurrent.h)" = 09e2c4e0141949b010cdda37b1f52e03bfb444f8
  test "$(git hash-object tests/r2_ci_prepared_host_experiment.h)" = 70e4532d3f97c049710cbfa73381214ad3bee211
  test "$(git hash-object tests/r2_cognitive_reproducible_workload.py)" = 9be43ef3651b32485fb09220c6c057944ef8ea37
  test "$(git hash-object tests/r2_cognitive_mixed_workload.py)" = 8e7bd250c5d7509a7869de38fa6d0d335a0e2b14
  test "$(git hash-object r2_ci_prepared_scheduler.h)" = 73d276b52fa0f67b95545457ebc65bd829182c1d
    test "$(git hash-object r2_ci_registry.h)" = d1e8e9cff2c3f4e09acaee5db07ca781987f1f94
    test "$(git hash-object r2_ci_prepared_evidence.h)" = 35bf99b73f7f6139b51c5c9089037f41a2c99b32
    test "$(git hash-object r2_ci_prepared_consolidation.h)" = 680f08816d2dbf62e9de26eb395f25593e1109c2
    test "$(git hash-object r2_ci_prepared_aux_binding.h)" = d8899c866000bcf36f18336f7fbf72863766e304
    test "$(git hash-object r2_ci_prepared_workspace_delivery.h)" = 42f6d82f1984e024ab4d0e5de81e8dcbced1d6f4
    test "$(git hash-object r2_ci_prepared_consolidation_ack.h)" = 4b30b0bb2f434ab6c140d1688bd76ebba0b98e7e
  if [[ "$SCOPE" == candidate ]]; then
    expected_delivery=bd9fb8e656d7129b3ad1f98387cb323a5bbf076f
  else
    expected_delivery=b7d85e960bcaad299614cfbc5f679701029aaba4
  fi
  test "$(git hash-object r2_ci_prepared_delivery.h)" = "$expected_delivery"
  git cat-file -e d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc^{commit}
  printf '%s\n' "$SOURCE" > "$R2_EVIDENCE_DIR/candidate"
  git hash-object r2_ci_prepared_delivery.h r2_ci_prepared_recurrent.h tests/r2_ci_prepared_host_experiment.h r2_ci_registry.h r2_ci_prepared_evidence.h r2_ci_prepared_consolidation.h r2_ci_prepared_aux_binding.h r2_ci_prepared_workspace_delivery.h r2_ci_prepared_consolidation_ack.h > "$R2_EVIDENCE_DIR/profile-blobs"
  unset PYTHONOPTIMIZE R2_TEST_SANITIZERS R2_TEST_COGNITIVE
  python3 --version
  cc --version
  pkg-config --modversion sqlite3 libpulse libpulse-simple libcurl json-c openssl
  set +e
  python3 -B tests/r2_cognitive_reproducible_workload.py --candidate "$SOURCE" -- \
    --layout-matrix --scenario-mix --restart-before-drain --restart-foreground \
    --concurrent-writes --resource-baseline-window --history 4096 --turns 32 --batch 4 \
    --context 8192 --drain-seconds 180 --repeat 1 --drain-observer endpoints \
    --sqlite-profile --output-dir "$R2_EVIDENCE_DIR/run" 2>&1 | tee "$R2_EVIDENCE_DIR/console.log"
  rc=${PIPESTATUS[0]}
  printf '%s\n' "$rc" > "$R2_EVIDENCE_DIR/exit-status"

  set -e
  case "$rc" in 0|2) ;; *) printf 'Unexpected original exit status: %s\n' "$rc" >&2 ;; esac
  tarfile="$root/prepared-owner-v40.tar.xz"
  XZ_OPT=-1 tar --exclude=run/old --exclude=run/new --exclude=run/candidate --exclude=run/baseline \
    -cJf "$tarfile" -C "$R2_EVIDENCE_DIR" .
  zip -jq -0 "$root/retained/$SCOPE.zip" "$tarfile"
  rm "$tarfile"
)
case "$1" in
  control-first) order=(control candidate) ;;
  candidate-first) order=(candidate control) ;;
  *) exit 1 ;;
esac
{
  printf 'pair_order=%s,%s\n' "${order[0]}" "${order[1]}"
  uname -srm
  getconf _NPROCESSORS_ONLN
  grep -m1 '^model name' /proc/cpuinfo
  findmnt -no FSTYPE,SOURCE --target "$RUNNER_TEMP"
  cat /proc/self/cgroup
} > "$root/retained/same-worker-controls.txt"
for scope in "${order[@]}"; do
  printf 'arm_start_%s=%s\n' "$scope" "$(date -u +%FT%TZ)" >> "$root/retained/same-worker-controls.txt"
  run_arm "$scope"
  printf 'arm_end_%s=%s\n' "$scope" "$(date -u +%FT%TZ)" >> "$root/retained/same-worker-controls.txt"
done
python3 -B tests/r2_cognitive_prepared_owner_readback.py "$root"
(
  cd "$root/retained"
  sha256sum control.zip candidate.zip independent-owner-comparison.json same-worker-controls.txt > SHA256SUMS
)
