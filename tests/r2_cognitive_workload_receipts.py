"""Comparable corpus and scripted foreground request receipts for V40.

Independent fixture stores may have different generated IDs and generations.
Compare their exact content multisets, not their local allocation order.
Retain a separate identity receipt for each run; do not substitute content
hashes for R2's native identity or evidence revision. Model context is recorded
separately from request controls because retrieval can change actual context.
"""
import hashlib
import json
from pathlib import Path


def verify_retained_original_action(root, expected_sha256):
    """Read the original scripted write from a completed private run."""
    from r2_cognitive_compatibility import native_owner_case

    _, filename, original, _ = native_owner_case("detached-restore")
    path = Path(root).absolute() / "workspace" / filename
    if not path.is_file() or any(part.is_symlink() for part in (path, *path.parents)):
        raise ValueError("missing or aliased original action file")
    expected = hashlib.sha256(original.encode("utf-8")).hexdigest()
    if expected_sha256 != expected:
        raise ValueError("original action receipt differs from the scripted write")
    with path.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != expected:
            raise ValueError("retained original action bytes differ")


def digest(domain, value):
    payload = json.dumps(value, sort_keys=True, separators=(",", ":"),
                         ensure_ascii=True, allow_nan=False).encode("ascii")
    return hashlib.sha256(domain.encode("ascii") + b"\0" + payload).hexdigest()


def corpus_receipt(rows, cohorts, generation):
    if generation is not None and (type(generation) is not bytes or len(generation) != 16 or not any(generation)):
        raise ValueError("invalid native generation")
    if not cohorts or any(type(name) is not str or not name for name in cohorts):
        raise ValueError("named workload cohorts required")
    if any(type(event) is not int or event <= 0 for event in rows):
        raise ValueError("invalid native snapshot identity")
    generation_hex = generation.hex() if generation is not None else None

    def selected_receipt(ids):
        selected = []
        for event in sorted(ids):
            row = rows.get(event)
            if type(row) not in (tuple, list) or len(row) != 5 or any(type(value) is not str for value in row):
                raise ValueError("missing or malformed native conversation row")
            selected.append((event, tuple(row)))
        return {
            "count": len(selected),
            "semantic_sha256": digest("R2-CI-workload-corpus-v1", sorted(row for _, row in selected)),
            "identity_sha256": digest("R2-CI-workload-identity-v1", [generation_hex, selected]),
        }

    seen, receipts = set(), {}
    for name, members in sorted(cohorts.items()):
        ids = tuple(members)
        if any(type(event) is not int or event <= 0 for event in ids):
            raise ValueError("invalid native event identity")
        if len(set(ids)) != len(ids) or seen.intersection(ids):
            raise ValueError("duplicate or overlapping cohort identity")
        seen.update(ids)
        receipts[name] = selected_receipt(ids)
    # A cohort-only hash must not conceal unexpected archive rows. Retain
    # their exact content/identity independently, even when both modes
    # happen to contain the same unexpected rows.
    unassigned = selected_receipt(set(rows) - seen)
    return {"generation": generation_hex, "cohorts": receipts,
            "snapshot_count": len(rows), "unassigned": unassigned,
            "semantic_sha256": digest("R2-CI-workload-cohorts-v1",
                {name: [item["count"], item["semantic_sha256"]] for name, item in receipts.items()})}


def foreground_request(payload, marker):
    """Record the actual request configuration, not a model-quality verdict."""
    if type(marker) is not str or not marker or type(payload) is not dict:
        raise ValueError("invalid foreground request identity")
    model, messages = payload.get("model"), payload.get("messages")
    if (type(model) is not str or not model or type(payload.get("options")) is not dict or
            type(messages) is not list or not messages or
            any(type(m) is not dict or type(m.get("role")) is not str or
                type(m.get("content")) is not str for m in messages)):
        raise ValueError("malformed foreground model request")
    users = [m["content"] for m in messages if m["role"] == "user"]
    if not users or users[-1] != marker:
        raise ValueError("foreground request marker differs")
    controls = {key: value for key, value in payload.items() if key != "messages"}
    return {"marker": marker, "model": model,
            "control_sha256": digest("R2-CI-model-controls-v1", controls),
            "context_sha256": digest("R2-CI-model-context-v1", messages),
            "input_bytes": sum(len(m["content"].encode("utf-8")) for m in messages)}


def comparison_evidence(results):
    """Compare actual supplied corpus and foreground controls across trials.

    A mismatch is retained rather than removing the result. Identical
    controls/corpus are prerequisites, not proof of equivalent semantics,
    machine conditions, resource behavior or model accuracy.
    """
    if not results:
        raise ValueError("workload trials required")
    baseline = results[0]
    mismatches = []

    def controls(trial):
        requests = trial["foreground_requests"]
        if not requests or len({item["marker"] for item in requests}) != len(requests):
            raise ValueError("distinct ordered foreground requests required")
        return [(item["marker"], item["model"], item["control_sha256"]) for item in requests]

    expected = controls(baseline)
    for position, trial in enumerate(results):
        reasons = []
        corpus = trial["corpus"]
        unassigned = corpus.get("unassigned")
        if (type(unassigned) is not dict or type(unassigned.get("count")) is not int or
                unassigned["count"] < 0 or type(corpus.get("snapshot_count")) is not int or
                corpus["snapshot_count"] != unassigned["count"] +
                sum(item["count"] for item in corpus["cohorts"].values())):
            reasons.append("native corpus coverage unverified")
        elif unassigned["count"]:
            reasons.append("native rows outside declared cohorts")
        if trial["corpus"]["semantic_sha256"] != baseline["corpus"]["semantic_sha256"]:
            reasons.append("native cohort content differs")
        if controls(trial) != expected:
            reasons.append("foreground request order or model controls differ")
        if reasons:
            mismatches.append({"result_index": position, "trial": trial["trial"],
                               "enabled": trial["enabled"], "observer": trial["drain_observer"],
                               "reasons": reasons})
    return {"matched_corpus_and_foreground_controls": not mismatches,
            "reference_result_index": 0, "mismatches": mismatches,
            "scope": "complete archived conversation cohort coverage, content multiset and request controls only; context and local identities recorded separately"}


def projection_completion(results):
    """Distinguish complete native turn drain from a current split projection.

    The actual stopped-store validator owns the group/cut proof. This
    receipt-level check never treats a valid pending cut as current.
    """
    current, pending, missing = [], [], []
    for index, trial in enumerate(results):
        if trial.get("physical_layout") != "four-file":
            continue
        cut = trial.get("closed_projection")
        if cut is None:
            missing.append(index)
            continue
        if type(cut) is not dict:
            raise ValueError("invalid closed projection receipt")
        ack, applied, head = (cut.get(key) for key in ("acknowledged", "applied", "head"))
        a, b = cut.get("ack_digest"), cut.get("applied_digest")
        if (any(type(value) is not int for value in (ack, applied, head)) or
                not 0 <= ack <= applied <= head or
                any(type(value) is not str or len(value) != 64 or
                    any(c not in "0123456789abcdef" for c in value) for value in (a, b)) or
                (ack == applied and a != b) or cut.get("current") is not (ack == applied == head)):
            raise ValueError("inconsistent closed projection receipt")
        proof = cut.get("current_rows_verified")
        if proof is not None and (type(proof) is not bool or (proof and not cut["current"])):
            raise ValueError("inconsistent closed projection row verification")
        if cut["current"] and proof is not True:
            missing.append(index)
        else:
            (current if cut["current"] else pending).append(index)
    return {"current_result_indices": current, "pending_result_indices": pending,
            "missing_result_indices": missing,
            "all_four_file_cuts_current": bool(current) and not pending and not missing}
