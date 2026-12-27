#!/usr/bin/env bash
set -euo pipefail
test "$GITHUB_REF" = refs/heads/phase-g/evidence-retained-v40-same-worker-pairs
target=docs/cognitive-integration/evidence/continuation-v40-prepared-owner-same-worker
test ! -e "$target"
mkdir -p "$target"
read_zip() {
  local id="$1" digest="$2" output="$3"
  gh api "repos/$GITHUB_REPOSITORY/actions/artifacts/$id/zip" > "$output"
  printf '%s  %s\n' "$digest" "$output" | sha256sum --strict -c
}
for order in control-first candidate-first; do
  case "$order" in
    control-first) id=17963279538; digest=9a697cf9c100e55fc671c8cc590b9e63254a0aafb352729446e81d08263bc851 ;;
    candidate-first) id=17963388174; digest=669ac9cee76963e9f85e56acef8860aa80fa89331353a4654adc9cee11ec7dc3 ;;
  esac
  root="$RUNNER_TEMP/$order"
  mkdir -p "$root/retained" "$target/$order"
  read_zip "$id" "$digest" "$target/$order/original.zip"
  unzip -q "$target/$order/original.zip" -d "$root/retained"
  (cd "$root/retained" && sha256sum --strict -c SHA256SUMS)
  cp "$root/retained/independent-owner-comparison.json" "$root/prior.json"
  python3 -B tests/r2_cognitive_prepared_owner_readback.py "$root" > /dev/null
  cmp "$root/retained/independent-owner-comparison.json" "$root/prior.json"
  python3 -B tests/r2_v40_archived_owner_resources.py "$root/retained" > "$target/$order/resources.json"
  cp "$root/retained/independent-owner-comparison.json" "$root/retained/same-worker-controls.txt" "$target/$order/"
  jq -c 'with_entries(.value |= {exit_status,historical_live_ack,closed_projection,integrity_checks})' "$target/$order/independent-owner-comparison.json"
done
python3 -B tests/r2_v40_archived_owner_resources.py \
  docs/cognitive-integration/evidence/continuation-v40-prepared-owner-profiles/raw \
  --original > "$target/cross-worker-resources.json"
git add -f -- "$target"
git -c user.name='github-actions[bot]' -c user.email='41898282+github-actions[bot]@users.noreply.github.com' commit -m 'Retain both exact V40 same-worker pair archives and independent analysis'
git push origin "HEAD:$GITHUB_REF"
