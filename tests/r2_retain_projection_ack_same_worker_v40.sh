#!/usr/bin/env bash
set -euo pipefail
test "$GITHUB_REF" = refs/heads/phase-g/evidence-v40-projection-ack-same-worker
target=docs/cognitive-integration/evidence/continuation-v40-projection-ack-same-worker
test ! -e "$target"
mkdir -p "$target"
read_zip() {
  local id="$1" digest="$2" output="$3"
  gh api "repos/$GITHUB_REPOSITORY/actions/artifacts/$id/zip" > "$output"
  printf '%s  %s\n' "$digest" "$output" | sha256sum --strict -c
}
for attempt in $(seq 1 90); do
  jobs=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/52174553879/jobs")
  test "$(jq '.jobs | length' <<<"$jobs")" = 2
  if [[ "$(jq '[.jobs[] | select(.status=="completed")] | length' <<<"$jobs")" == 2 ]]; then break; fi
  sleep 45
done
test "$(jq '[.jobs[] | select(.status=="completed")] | length' <<<"$jobs")" = 2
items=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/52174553879/artifacts")
printf '%s\n' "$jobs" > "$target/jobs.json"
printf '%s\n' "$items" > "$target/artifacts.json"
for order in control-first candidate-first; do
  row=$(jq -er --arg name "same-worker-projection-ack-v40-$order" '.artifacts[] | select(.name==$name and .expired==false) | [.id,.digest] | @tsv' <<<"$items")
  read -r id digest <<<"$row"
  test "${digest#sha256:}" != "$digest"
  digest="${digest#sha256:}"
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
git add -f -- "$target"
git -c user.name='github-actions[bot]' -c user.email='41898282+github-actions[bot]@users.noreply.github.com' commit -m 'Retain both exact V40 same-worker pair archives and independent analysis'
git push origin "HEAD:$GITHUB_REF"
