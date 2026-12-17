"""G11 physical reconstruction/checkpoint costs on stopped private trial roles.

This is comparable payload assembly and SQLite backup/restore, not a
crash-consistent live multi-owner checkpoint or regeneration from native
history. The caller has stopped all writers and verified the trial cut.
"""
import hashlib
import json
from pathlib import Path
import statistics
import time

ROLE_NAMES = {"one": ("combined",), "three": ("workspace", "queue", "index"),
              "four": ("workspace", "queue", "episodic", "knowledge")}
SCOPE = "stopped derived physical role payloads; sealed-source assembly, SQLite backup and restore; no native-history regeneration"


def image_digest(image):
    data = json.dumps(image, sort_keys=True, separators=(",", ":"), ensure_ascii=True,
                      allow_nan=False).encode("ascii")
    return hashlib.sha256(data).hexdigest()


def physical_copy_cost(root, paths, output, backup, logical_image, *, layout, assembly_ns, source_seal):
    """Measure only the actual copy calls; verify exact typed images outside them."""
    root, output = Path(root).absolute(), Path(output).absolute()
    if (layout not in ROLE_NAMES or set(paths) != set(ROLE_NAMES[layout]) or
            output.exists() or not output.is_relative_to(root) or output == root or
            any(p.is_symlink() for p in (output, *output.parents))):
        raise ValueError("invalid private layout cost paths")
    sources = {}
    identities = set()
    for role in ROLE_NAMES[layout]:
        path = root / paths[role]
        if (not path.is_relative_to(root) or ".." in path.parts or
                not path.is_file() or any(p.is_symlink() for p in (path, *path.parents))):
            raise ValueError("invalid physical cost source")
        info = path.stat()
        identity = info.st_dev, info.st_ino
        if info.st_nlink != 1 or identity in identities:
            raise ValueError("aliased physical cost source")
        identities.add(identity)
        sources[role] = path
    before = {role: image_digest(logical_image(path)) for role, path in sources.items()}
    checkpoint, restored = output / "checkpoint", output / "restored"
    checkpoint.mkdir(parents=True)
    restored.mkdir()
    sealed = {role: checkpoint / (role + ".db") for role in sources}
    replay = {role: restored / (role + ".db") for role in sources}
    started = time.monotonic_ns()
    for role, path in sources.items():
        backup(path, sealed[role])
    checkpoint_ns = time.monotonic_ns() - started
    if {role: image_digest(logical_image(path)) for role, path in sealed.items()} != before:
        raise ValueError("checkpoint physical role image differs")
    started = time.monotonic_ns()
    for role, path in sealed.items():
        backup(path, replay[role])
    restore_ns = time.monotonic_ns() - started
    if ({role: image_digest(logical_image(path)) for role, path in replay.items()} != before or
            {role: image_digest(logical_image(path)) for role, path in sealed.items()} != before or
            {role: image_digest(logical_image(path)) for role, path in sources.items()} != before):
        raise ValueError("restore or source physical role image differs")
    result = {"scope": SCOPE, "layout": layout, "source_manifest_sha256": source_seal,
              "assembly_ns": assembly_ns, "checkpoint_ns": checkpoint_ns, "restore_ns": restore_ns,
              "roles": {role: {"logical_sha256": before[role],
                              "checkpoint_main_bytes": sealed[role].stat().st_size,
                              "restore_main_bytes": replay[role].stat().st_size} for role in sources}}
    validate_cost(result, layout, source_seal)
    return result


def sha(value):
    return type(value) is str and len(value) == 64 and all(c in "0123456789abcdef" for c in value)


def validate_cost(value, layout, source_seal):
    if (type(value) is not dict or set(value) != {"scope", "layout", "source_manifest_sha256",
            "assembly_ns", "checkpoint_ns", "restore_ns", "roles"} or value["scope"] != SCOPE or
            value["layout"] != layout or layout not in ROLE_NAMES or not sha(source_seal) or
            value["source_manifest_sha256"] != source_seal or
            any(type(value[k]) is not int or value[k] < 0 for k in ("assembly_ns", "checkpoint_ns", "restore_ns")) or
            type(value["roles"]) is not dict or set(value["roles"]) != set(ROLE_NAMES[layout])):
        raise ValueError("invalid physical layout cost receipt")
    for receipt in value["roles"].values():
        if (type(receipt) is not dict or set(receipt) != {"logical_sha256", "checkpoint_main_bytes",
                "restore_main_bytes"} or not sha(receipt["logical_sha256"]) or
                any(type(receipt[k]) is not int or receipt[k] < 100
                    for k in ("checkpoint_main_bytes", "restore_main_bytes"))):
            raise ValueError("invalid physical role cost image")
    return value


def summarize_costs(trials, seeds, *, required=False):
    present = [entry.get("physical_cost") is not None for entry in trials]
    if not any(present) and not required:
        return None
    if not all(present):
        raise ValueError("incomplete physical cost inventory")
    groups = {}
    for entry in trials:
        key = entry["boundary"], entry["journal"], entry["layout"]
        cost = validate_cost(entry["physical_cost"], entry["layout"],
                             seeds[str(entry["boundary"])]["seal"]["manifest_sha256"])
        groups.setdefault(key, []).append(cost)
    rows = []
    for (boundary, journal, layout), costs in sorted(groups.items()):
        metrics = {}
        for name in ("assembly_ns", "checkpoint_ns", "restore_ns"):
            values = [cost[name] for cost in costs]
            metrics[name] = {"min": min(values), "median": statistics.median(values), "max": max(values),
                             "sample_stddev": statistics.stdev(values) if len(values)>1 else None}
        rows.append({"boundary": boundary, "journal": journal, "layout": layout,
                     "trials": len(costs), "scope": SCOPE, "costs": metrics})
    return rows
