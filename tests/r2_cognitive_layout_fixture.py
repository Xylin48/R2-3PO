"""Shared private original-host layout materialization for G03/G04/G11.

The source is a verified stopped snapshot. Layout assembly is outside
measured intervals. Never rewrite the original native or derived source.
"""
from contextlib import closing
import json
from pathlib import Path
import shutil

from r2_cognitive_restore_layout import digest, fixture_layout
from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest
from r2_cognitive_single_file import from_snapshot as assemble_single
from r2_cognitive_projection_group_delivery_experiment import (
    group_head_tx, read_group_tx, source_cursor, target_cursor, require_current_target,
    SOURCE, GROUP,
)

LAYOUTS = ("three-file", "four-file", "one-file")
PHYSICAL = {
    "three-file": {"workspace": "cognitive-workspace.db", "queue": "cognitive-queue.db",
                   "index": "cognitive-index.db"},
    "four-file": {"workspace": "cognitive-workspace.db", "queue": "cognitive-queue.db",
                  "episodic": "cognitive-prepared/episodic.db", "knowledge": "cognitive-prepared/knowledge.db"},
    "one-file": {"combined": "cognitive-single/roles.db"},
}


def layout_flags(layout):
    if layout not in (*LAYOUTS, "disabled"):
        raise ValueError("unknown original-host physical placement")
    return {"prepared_layout": layout == "four-file", "single_layout": layout == "one-file"}


def physical_paths(layout):
    if layout == "disabled":
        # Default path family, absent after the original roles are
        # retained outside the disabled trial's measured workspace.
        return PHYSICAL["three-file"].copy()
    return PHYSICAL[layout].copy()


def activate_environment(env, layout):
    flags = layout_flags(layout)
    if flags["prepared_layout"] or flags["single_layout"]:
        # Do not leave a legacy path that could accidentally conceal a
        # fallback. Alternate hosts are compiled with private fixed paths.
        for key in ("WORKSPACE", "QUEUE", "INDEX"):
            env.pop("R2_COGNITIVE_" + key, None)
        env["R2_TEST_PREPARED_LAYOUT" if flags["prepared_layout"] else "R2_TEST_SINGLE_LAYOUT"] = "1"
    return env


def projection_receipt(workspace, *, require_current=False, verify_current_rows=False):
    split = workspace / "cognitive-prepared"
    delivery = load_manifest(split)
    with closing(projection_ro(split / "episodic.db")) as source, closing(projection_ro(split / "knowledge.db")) as target:
        source.execute("BEGIN")
        target.execute("BEGIN")
        for db in (source, target):
            assert db.execute("PRAGMA quick_check(1)").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
        ack = source_cursor(source, delivery)
        applied = target_cursor(target, delivery, source)
        head = group_head_tx(source, delivery.binding)
        assert 0 <= ack[0] <= applied[0] <= head
        if ack != applied:
            group = read_group_tx(source, delivery.binding, ack[0])
            assert group is not None and (group.last, group.digest) == applied
        current = ack == applied and ack[0] == head
        if require_current and not current:
            raise ValueError("stopped split projection is not fully acknowledged")
        verify = current and (require_current or verify_current_rows)
        if verify:
            # Matching cursor digests alone do not prove the actual three
            # projected tables have the same canonical typed row images.
            require_current_target(source, target, delivery, ack)
        receipt = {"acknowledged": ack[0], "applied": applied[0], "head": head,
                   "ack_digest": ack[1].hex(), "applied_digest": applied[1].hex()}
        if verify_current_rows:
            receipt["current_rows_verified"] = verify
        return receipt


def projection_quiet(workspace):
    """Cheap live readiness hint only; final stopped cut is validated separately.

    Read the source acknowledgment and group head in ONE snapshot. Never
    require equality between independently sampled live role snapshots.
    """
    split = workspace / "cognitive-prepared"
    with closing(projection_ro(split / "episodic.db")) as source:
        source.execute("BEGIN")
        ack = source.execute(f"SELECT after_id FROM main.{SOURCE} WHERE id=1").fetchall()
        head = source.execute(f"SELECT coalesce(max(last),0) FROM main.{GROUP}").fetchone()
        if len(ack) != 1 or type(ack[0][0]) is not int or type(head[0]) is not int:
            raise ValueError("invalid live projection readiness observation")
        return ack[0][0] == head[0]


def install_layout(detached, workspace, manifest, layout, evidence_dir):
    """Relocate one exact snapshot, then prepare only the selected experiment."""
    flags = layout_flags(layout)
    detached, workspace, evidence_dir = map(Path, (detached, workspace, evidence_dir))
    fixture_layout(detached, workspace, manifest["present"])
    retained = evidence_dir / "original-roles-retained"
    def retain_roles(names):
        retained.mkdir()
        for role in names:
            old = workspace / f"cognitive-{role}.db"
            assert digest(old) == digest(detached / f"Cognitive/{role}.db")
            old.rename(retained / old.name)
            assert not old.exists()
    if flags["prepared_layout"]:
        split = workspace / "cognitive-prepared"
        roles = assemble_index(workspace / "cognitive-index.db", split)
        enroll_index(split, roles)
        retain_roles(("index",))
        assert projection_receipt(workspace)["head"] == 0
    elif flags["single_layout"]:
        merged = workspace / "cognitive-single"
        merged.mkdir()
        report = assemble_single(detached, merged / "roles.db")
        with (evidence_dir / "single-assembly.json").open("x", encoding="utf-8") as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
            stream.write("\n")
        hashes = [report["source_manifest_sha256"], report["physical_catalog_sha256"],
                  *(report["source_schema_sha256"][role] for role in ("workspace", "queue", "index"))]
        pieces = [bytes.fromhex(value) for value in hashes + report["lineage"]]
        assert [len(piece) for piece in pieces] == [32]*5 + [16]*4
        with (merged / "expectation.bin").open("xb") as stream:
            stream.write(b"R2SINGL1" + b"".join(pieces))
        retain_roles(("workspace", "queue", "index"))
    elif layout == "disabled":
        retain_roles(("workspace", "queue", "index"))
    return flags


def copy_original_action(source, workspace, name):
    shutil.copyfile(source / name, workspace / name)
    if digest(source / name) != digest(workspace / name):
        raise ValueError("original native action file differs")
