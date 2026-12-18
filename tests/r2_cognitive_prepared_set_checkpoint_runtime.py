"""Exercise coordinated checkpointing with original C-generated semantic state.

Requires the compiled cognitive_extended_semantic_runtime,
cognitive_prepared_aux_binding_runtime and cognitive_prepared_extended_lane_runtime
fixtures. Default mode retains the seed's one synthetic native database.
The optional native template is a sealed detached five-owner installation
created by the exact executable fixture. Only independent copies are
seeded and resumed; no installed user store or live R2 is opened.
"""
import argparse
from contextlib import closing, ExitStack
from pathlib import Path
import sqlite3
import subprocess
import time
from unittest.mock import patch
from r2_cognitive_checkpoint_evidence import CheckpointEvidence

import r2_cognitive_prepared_set_checkpoint as prepared
from r2_cognitive_prepared_classification_runtime import clone
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role
from r2_cognitive_prepared_cut_verification import check_cut, CURSORS
from r2_cognitive_split_restore_publication_test import fail, no_stage
from r2_cognitive_split_restore_experiment import verify_cut
from r2_cognitive_table_image import logical_image, configure_journal, require_journal
from r2_cognitive_layout_outcome import native_input_receipt
from r2_cognitive_continuation_receipt import continuation_receipt
from r2_cognitive_native_installation_receipt import append_receipt
from r2_cognitive_installed_native_seed import (
    INSTALLED_NATIVE, MEMORY, template_receipt, verify_installed_seed, qualifying_native_receipt,
)

NATIVE = ("native.db",)


def read_rows(path, statement, parameters=()):
    with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        return db.execute(statement, parameters).fetchall()


def role_images(root):
    return tuple((role, logical_image(root / f"{role}.db")) for role in prepared.ROLES)


def operation_state(root, receipt, manifest):
    work, knowledge = root / "workspace.db", root / "knowledge.db"
    return (
        read_rows(work, "SELECT operation,state FROM ci_extended_decision_v1 WHERE receipt=?", (receipt,)),
        read_rows(knowledge, "SELECT * FROM ci_extended_result_v1 WHERE manifest=?", (manifest,)),
        read_rows(knowledge, "SELECT * FROM ci_extended_delivery_proof_v1 WHERE manifest=?", (manifest,)),
        read_rows(knowledge, "SELECT * FROM ci_extended_delivery_source_v1 WHERE manifest=? ORDER BY position", (manifest,)),
    )


def stage_state(path, manifest):
    return (
        read_rows(path, "SELECT header,position,cursor,checksum,seal FROM ci_extended_manifest_v1 WHERE id=?", (manifest,)),
        read_rows(path, "SELECT position,cursor,checksum,verified FROM ci_extended_verify_v1 WHERE manifest=?", (manifest,)),
        read_rows(path, "SELECT position,kind,source_ref,generation,owner,native_id,page_end,payload FROM ci_extended_frame_v1 WHERE manifest=? ORDER BY position", (manifest,)),
    )


def delivery_fault_chain(call, read_state, operation, total, positions, initial_cut):
    """Verify existing C failure modes at one independently restored boundary 3."""
    positions = tuple(positions)
    assert positions and positions[0] == 1 and len(set(positions)) == len(positions)
    assert read_state() == ([(operation, 1)], [], [], [])

    def step(mode, status, visits, position, reads):
        result, cut, transfer = call(mode, expected_status=status)
        assert (result, transfer) == ((status, visits, position, reads), 0), (mode, result)
        return cut, read_state()

    unavailable_cut, unavailable = step("unavailable", 0, 1, 0, 1)
    assert unavailable_cut == initial_cut
    assert unavailable == ([(operation, 1)], [], [], [])
    _, prefix = step("prefix", 1, 1, 1, 2)
    assert prefix[:3] == ([(operation, 1)], [], [])
    assert [row[0] for row in prefix[3]] == [positions[0]]
    _, denied = step("publish-deny", -1, total + 1, total, 2 * len(positions))
    assert denied[:3] == ([(operation, 1)], [], [])
    assert tuple(row[0] for row in denied[3]) == positions
    assert denied[3][0][1] > prefix[3][0][1]
    assert denied[3][0][2:] == prefix[3][0][2:]
    committed_cut, committed = step("ack-deny", 6, total + 1, total, 2 * len(positions))
    assert committed[0] == [(operation, 1)]
    assert len(committed[1]) == len(committed[2]) == 1
    assert tuple(row[0] for row in committed[3]) == positions
    for prior, current in zip(denied[3], committed[3]):
        assert current[1] > prior[1] and current[2:] == prior[2:]
    final_cut, acknowledged = step("normal", 4, 1, 0, 0)
    assert final_cut == committed_cut
    assert acknowledged == ([(operation, 2)], *committed[1:])
    return (4, 1, 0, 0), final_cut, 0


def resume_extended(binary, root, cut, delivery, boundary, native_names=NATIVE, native_memory="native.db",
                    initialized=False, *, journal, evidence_path=None, fault_chain=False, qualifying_action=False):
    """Execute the original detached C lane after publication, never on the sealed snapshot."""
    if fault_chain and (boundary != 3 or not initialized):
        raise ValueError("fault chain requires restored initialized boundary 3")
    roles = tuple(f"{role}.db" for role in prepared.ROLES)
    natives = tuple(f"native/{name}" for name in native_names)
    markers = (prepared.MANIFEST, f"native/{prepared.WITNESS}")
    if initialized:
        markers += (f"native/{prepared.INITIALIZED}",)
    if qualifying_action:
        markers += (prepared.QUALIFYING_ACTION,)
    initial = continuation_receipt(root, roles, natives, markers, journal)
    def retain(status, **fields):
        if evidence_path is not None:
            append_receipt(evidence_path, {"status": status, "fixture": root.name,
                                          "boundary": boundary, "journal": journal, **fields})
    retain("initial", receipt=initial)
    work = root / "workspace.db"
    native = root / "native" / native_memory
    [(receipt, manifest, operation)] = read_rows(work,
        "SELECT receipt,manifest,operation FROM ci_extended_decision_v1 WHERE state=1")
    [quota] = read_rows(work, "SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta")
    before = operation_state(root, receipt, manifest)
    original_stage = stage_state(work, manifest)
    initial_stage = stage_state(root / "knowledge.db", manifest)
    [header] = original_stage[0]
    total = header[1]
    assert total > 2 and header[4] is not None and len(original_stage[2]) == total
    assert len(original_stage[1]) == 1 and original_stage[1][0][0] == total and original_stage[1][0][3] == 1
    if boundary == 1:
        assert initial_stage == ([], [], [])
    elif boundary == 2:
        assert len(initial_stage[0]) == 1 and initial_stage[0][0][1] == 2 and initial_stage[0][0][4] is None
        assert not initial_stage[1] and initial_stage[2] == original_stage[2][:2]
    else:
        assert initial_stage[0] == original_stage[0] and initial_stage[2] == original_stage[2]
        assert len(initial_stage[1]) == 1 and initial_stage[1][0][0] == total and initial_stage[1][0][3] == 1
    assert before[0] == [(operation, 1)]
    assert bool(before[1]) == (boundary == 4) and bool(before[2]) == (boundary == 4)
    def native_images():
        return tuple((name, logical_image(root / "native" / name)) for name in native_names)
    native_rows = native_images()
    # Marker identities and bytes are included in the independent
    # continuation receipt, not merely the logical comparison.
    argv = [binary, str(root / prepared.MANIFEST), str(root / "native"),
            *(str(root / f"{role}.db") for role in prepared.ROLES), str(native),
            ]
    ordinal = 0
    def call(mode="normal", *, expected_status=4):
        nonlocal ordinal
        ordinal += 1
        observed = continuation_receipt(root, roles, natives, markers, journal, initial)
        retain("child-started", ordinal=ordinal, mode=mode, receipt=observed)
        try:
            p = subprocess.run([*argv, mode, str(receipt), *map(str, quota)],
                               capture_output=True, text=True, timeout=300)
        except subprocess.TimeoutExpired as error:
            def text(value):
                return value.decode("utf-8", errors="replace") if isinstance(value, bytes) else value
            retain("child-timeout", ordinal=ordinal, mode=mode,
                   stdout=text(error.stdout), stderr=text(error.stderr))
            raise
        retain("child-exited", ordinal=ordinal, mode=mode,
               returncode=p.returncode, stdout=p.stdout, stderr=p.stderr)
        assert p.returncode == 0, (boundary, p.returncode, p.stdout, p.stderr)
        result = tuple(map(int, p.stdout.strip().split(":")))
        transfer = 0
        if mode == "resume":
            assert len(result) == 5, (boundary, result)
            transfer, *result = result
            result = tuple(result)
        assert len(result) == 4 and result[0] == expected_status, (boundary, mode, result)
        with (closing(open_role(root, "episodic")) as source,
              closing(open_role(root, "knowledge")) as target):
            check_cut(source, target, *delivery.identity()[-2:], delivery.identity())
            current, = source.execute(f"SELECT after_id,digest FROM {CURSORS[0]}").fetchall()
        verify_cut(root, current, delivery)
        assert current[0] >= cut[0]
        assert native_rows == native_images()
        observed = continuation_receipt(root, roles, natives, markers, journal, initial)
        retain("child-verified", ordinal=ordinal, mode=mode, receipt=observed)
        return result, current, transfer
    if fault_chain:
        source_frames = {row[0]: row for row in original_stage[2] if row[1] == 1}

        def fault_state():
            state = operation_state(root, receipt, manifest)
            assert stage_state(work, manifest) == original_stage
            assert stage_state(root / "knowledge.db", manifest) == original_stage
            # Delivery observations must still bind the canonical source
            # revision and digest, not merely have the expected count.
            observations = read_rows(root / "knowledge.db",
                "SELECT position,observation,revision,digest FROM ci_extended_delivery_source_v1 "
                "WHERE manifest=? ORDER BY position", (manifest,))
            for position, observation, revision, digest in observations:
                frame = source_frames[position]
                current = read_rows(root / "episodic.db",
                    "SELECT observation,revision,digest FROM ci_source_revision "
                    "WHERE generation=? AND owner=? AND native_id=?", frame[3:6])
                assert len(current) == 1 and current[0][0] >= observation
                assert current[0][1:] == (revision, digest)
            if state[1]:
                assert read_rows(root / "knowledge.db",
                    "SELECT operation FROM ci_extended_result_v1 WHERE manifest=?", (manifest,)) == [(operation,)]
                assert read_rows(root / "knowledge.db",
                    "SELECT sources FROM ci_extended_delivery_proof_v1 WHERE manifest=?", (manifest,)) == [(len(source_frames),)]
            return (*state[:3], observations)

        first, final_cut, transfer = delivery_fault_chain(
            call, fault_state, operation, total, source_frames, cut)
        retain("fault-chain-acknowledged", source_frames=len(source_frames))
    else:
        first, final_cut, transfer = call("resume" if boundary in (1, 2) else "normal")
    assert transfer == ({1: 2 * total + 2, 2: 2 * total - 1}.get(boundary, 0)), (boundary, total, transfer)
    finished_stage = stage_state(root / "knowledge.db", manifest)
    # Match the complete independently verified cursor and its checksum,
    # not just its terminal position or verified flag.
    assert finished_stage == original_stage
    after = operation_state(root, receipt, manifest)
    assert after[0] == [(operation, 2)] and len(after[1]) == len(after[2]) == 1 and after[3]
    if boundary == 4:
        assert first == (4, 1, 0, 0) and final_cut == cut and after[1:] == before[1:]
    elif not fault_chain:
        assert first[1] > 1 and first[2] > 0 and first[3] > 0
    # Exact receipt replay is not allowed to mutate any other cognitive
    # row (workspace generation, queue, source journal or learned state).
    final_roles = role_images(root)
    assert call() == ((4, 1, 0, 0), final_cut, 0)
    assert operation_state(root, receipt, manifest) == after
    assert stage_state(root / "knowledge.db", manifest) == finished_stage
    assert role_images(root) == final_roles
    return first, final_cut, transfer, after, finished_stage, final_roles


def late_publication_refusal(snapshot, output, selected, verifier):
    """Race a new destination into place at the actual no-replace publication boundary."""
    original_rename = prepared.audit._rename_new_directory
    attempts = []

    def late_destination(source, destination):
        assert destination == output and source.parent == output.parent
        attempts.append(source)
        destination.mkdir()
        (destination / "keep").write_bytes(b"late arrival")
        original_rename(source, destination)

    with patch.object(prepared.audit, "_rename_new_directory", late_destination):
        fail(lambda: prepared.restore_set(snapshot, output, selected, verifier=verifier), FileExistsError)
    assert len(attempts) == 1, "restore did not reach the publication boundary"
    assert {p.name for p in output.iterdir()} == {"keep"}
    assert (output / "keep").read_bytes() == b"late arrival"
    assert not attempts[0].exists() and not list(output.parent.glob(".r2-split-*"))


def run(binary, seed_builder, extended_binary, boundaries=None, native_template=None, *, output_dir=None,
        native_action=None, qualification=None):
    if not __debug__:
        raise RuntimeError("checkpoint acceptance requires Python assertions")
    evidence = CheckpointEvidence(boundaries, output_dir)
    with evidence.run():
        return _run(binary, seed_builder, extended_binary, native_template, evidence, native_action, qualification)


def _run(binary, seed_builder, extended_binary, native_template, evidence, native_action=None, qualification=None):
    template = None if native_template is None else Path(native_template).absolute()
    initialized = template is not None
    native_names = INSTALLED_NATIVE if initialized else NATIVE
    native_memory = MEMORY if initialized else "native.db"
    boundaries = tuple(dict.fromkeys(case[0] for case in evidence.plan))
    original_template = template_receipt(template) if initialized else None
    qualifying_action = native_action is not None
    if qualifying_action != (qualification is not None) or (qualifying_action and not initialized):
        raise ValueError("qualifying action and native identity receipt must accompany an initialized template")
    def verify_qualification(memory, action):
        if qualifying_action and qualifying_native_receipt(memory, action, **qualification["inputs"]) != qualification["native"]:
            raise ValueError("original qualifying native receipt differs")
    if qualifying_action:
        verify_qualification(template / MEMORY, native_action)
    for boundary in boundaries:
        with evidence.directory(boundary) as directory:
            seed = directory / "seed"
            seed.mkdir()
            if initialized:
                prepared.audit._copy_marker(template / MEMORY, seed / "native.db")
            subprocess.run([seed_builder, "--seed-installed" if initialized else "--seed-compatibility",
                            str(seed), str(boundary)], check=True, timeout=300)
            seed_names = ("index", "work", "queue", "native.db")
            seed_receipts = {name: native_input_receipt(seed / name, None) for name in seed_names}
            if initialized:
                verify_installed_seed(template / MEMORY, seed / "native.db")
                assert template_receipt(template) == original_template
            for journal in ("DELETE", "WAL"):
                base = Path(directory) / journal.lower()
                base.mkdir()
                live, snapshot, restored = (base / name for name in ("live", "snapshot", "restored"))
                delivery = enroll_index(live, assemble_index(seed / "index", live))
                (live / "native").mkdir()
                for original, destination in (("work", "workspace.db"), ("queue", "queue.db"),
                                              ("native.db", "native/" + native_memory)):
                    clone(seed / original, live / destination)
                    assert logical_image(seed / original) == logical_image(live / destination)
                if initialized:
                    for name in native_names:
                        if name != native_memory:
                            prepared.audit._copy_marker(template / name, live / "native" / name)
                    prepared.audit._copy_marker(template / prepared.INITIALIZED, live / "native" / prepared.INITIALIZED)
                if qualifying_action:
                    prepared.audit._copy_marker(native_action, live / prepared.QUALIFYING_ACTION)
                    verify_qualification(live / "native" / native_memory, live / prepared.QUALIFYING_ACTION)
                marker = live / "native" / prepared.WITNESS
                marker.write_bytes(b"R2CISET1" + b"".join(delivery.identity()[:4]))
                db_names = [*(f"{role}.db" for role in prepared.ROLES), *(f"native/{name}" for name in native_names)]

                def dump(root):
                    return {name: logical_image(root / name) for name in db_names}

                def probe(root, mode="normal", job=0):
                    argv = [binary, str(root / prepared.MANIFEST), str(root / "native"),
                            *(str(root / f"{role}.db") for role in prepared.ROLES), mode, str(job), *map(str, quota)]
                    p = subprocess.run(argv, capture_output=True, text=True, timeout=90)
                    assert p.returncode == 0, (journal, mode, job, p.returncode, p.stdout, p.stderr)
                    values = tuple(map(int, p.stdout.strip().split(":")))
                    assert len(values) == 11, values
                    return values

                with ExitStack() as stack:
                    dbs = {name: stack.enter_context(closing(sqlite3.connect(live / name)))
                           for name in db_names}
                    for db in dbs.values():
                        assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
                    assert dbs["workspace.db"].execute(
                        "SELECT count(*) FROM ci_extended_decision_v1 WHERE state=1"
                    ).fetchone() == (1,)
                    [quota] = dbs["workspace.db"].execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchall()
                    jobs = dbs["queue.db"].execute("SELECT id,state,episode FROM ci_job ORDER BY id").fetchall()
                    original = dump(live)
                    normal = probe(live)
                    assert normal[:2] == (0, 0), normal
                    receipts = {}
                    for job, state, episode in jobs:
                        observed = probe(live, "job", job)
                        assert observed[:2] == (1, 0) and observed[7:10] == (job, state, episode or 0)
                        if state == 5:
                            assert observed[10] == episode
                        receipts[job] = observed
                    assert dump(live) == original
                    calls = []

                    def verify(root, cut):
                        assert probe(root) == normal
                        for job, observed in receipts.items():
                            assert probe(root, "job", job) == observed
                        assert dump(root) == original
                        verify_qualification(root / "native" / native_memory, root / prepared.QUALIFYING_ACTION)
                        calls.append(cut)
                        return True

                    checkpoint_started = time.monotonic_ns()
                    selected = prepared.checkpoint_set(live, snapshot, native_names, initialized=initialized,
                                                       verifier=verify, qualifying_action=qualifying_action)
                    checkpoint_elapsed = time.monotonic_ns() - checkpoint_started
                    cut, _, _ = prepared.checked_record(snapshot, selected)
                    assert calls == [cut] and dump(live) == original
                    restore_started = time.monotonic_ns()
                    restored_delivery = prepared.restore_set(snapshot, restored, selected, verifier=verify)
                    restore_elapsed = time.monotonic_ns() - restore_started
                    assert restored_delivery == delivery
                    assert calls == [cut, cut]
                    assert prepared.record(restored, cut, native_names, initialized, qualifying_action=qualifying_action) == selected
                    assert verify(restored, cut) and dump(live) == original
                    append_receipt(base / "checkpoint-cost.jsonl", {
                        "boundary": boundary, "journal": journal, "initialized": initialized,
                        "native_owners": list(native_names), "derived_roles": list(prepared.ROLES),
                        "scope": "verified end-to-end checkpoint and restore calls, including semantic verifier; not isolated copy or rebuild time",
                        "checkpoint_elapsed_ns": checkpoint_elapsed, "restore_elapsed_ns": restore_elapsed,
                    })
                    evidence.passed(boundary, journal, "checkpoint_restore")

                    wrong = {**selected, "cut": [cut[0] + 1, cut[1].hex()]}
                    output = base / "wrong-cut"
                    fail(lambda: prepared.restore_set(snapshot, output, wrong, verifier=verify),
                         ValueError, "receipt or images differ")
                    no_stage(base, output)
                    if qualifying_action:
                        # A receipt from a native-only cut cannot authorize this
                        # selected qualifying action-bearing cut, even if the
                        # projection and every database digest are unchanged.
                        incomplete = {key: value for key, value in selected.items() if key != "qualifying_action"}
                        incomplete["files"] = {key: value for key, value in selected["files"].items()
                                               if key != prepared.QUALIFYING_ACTION}
                        output = base / "incomplete-action-receipt"
                        fail(lambda: prepared.restore_set(snapshot, output, incomplete, verifier=verify),
                             ValueError, "inventory differs")
                        no_stage(base, output)
                        stale = {**selected, "files": {**selected["files"], prepared.QUALIFYING_ACTION:
                            {**selected["files"][prepared.QUALIFYING_ACTION], "sha256": "0" * 64}}}
                        output = base / "stale-action-receipt"
                        fail(lambda: prepared.restore_set(snapshot, output, stale, verifier=verify),
                             ValueError, "receipt or images differ")
                        no_stage(base, output)
                    evidence.passed(boundary, journal, "wrong_cut_refused")

                    output = base / "denied"
                    fail(lambda: prepared.restore_set(snapshot, output, selected, verifier=lambda *_: False),
                         ValueError, "semantic verifier did not accept")
                    no_stage(base, output)
                    assert prepared.checked_record(snapshot, selected)[0] == cut
                    assert dump(live) == original
                    late_publication_refusal(snapshot, base / "late-destination", selected, verify)
                    assert prepared.checked_record(snapshot, selected)[0] == cut
                    assert dump(live) == original
                    append_receipt(base / "publication-receipts.jsonl", {
                        "status": "late-destination-refused", "boundary": boundary,
                        "journal": journal, "destination_preserved": True,
                        "sealed_source_preserved": True, "staging_removed": True,
                    })
                    evidence.passed(boundary, journal, "verifier_refused")

                # The sealed source remains immutable. Compare resumed restored state
                # with the independently retained uninterrupted fixture, after the
                # negative restore cases have finished and all Python handles close.
                # Snapshot publication deliberately normalizes every backup to
                # standalone DELETE mode. Only after exact restore acceptance
                # may the private continuation switch to the selected mode.
                # Never reconfigure the immutable sealed snapshot itself.
                configure_journal(restored, db_names, journal)
                require_journal(live, db_names, journal)
                require_journal(restored, db_names, journal)
                assert dump(live) == dump(restored) == original
                assert prepared.checked_record(snapshot, selected)[0] == cut
                continuation_log = base / "continuation-receipts.jsonl"
                expected = resume_extended(extended_binary, live, cut, delivery, boundary, native_names,
                                           native_memory, initialized, journal=journal, evidence_path=continuation_log,
                                           qualifying_action=qualifying_action)
                actual = resume_extended(extended_binary, restored, cut, delivery, boundary, native_names,
                                         native_memory, initialized, journal=journal, evidence_path=continuation_log,
                                           qualifying_action=qualifying_action)
                assert actual == expected, (boundary, journal, actual, expected)
                if initialized and boundary == 3:
                    # Keep the ordinary live/restored comparison intact.
                    # Faults deliberately advance observations, so exercise
                    # them on another exact restoration of the same seal.
                    faulted = base / "faulted"
                    assert prepared.restore_set(snapshot, faulted, selected, verifier=verify) == delivery
                    assert prepared.record(faulted, cut, native_names, initialized, qualifying_action=qualifying_action) == selected
                    configure_journal(faulted, db_names, journal)
                    assert dump(faulted) == original
                    resume_extended(extended_binary, faulted, cut, delivery, boundary, native_names,
                                    native_memory, initialized, journal=journal,
                                    evidence_path=base / "fault-receipts.jsonl", fault_chain=True,
                                    qualifying_action=qualifying_action)
                    verify_qualification(faulted / "native" / native_memory, faulted / prepared.QUALIFYING_ACTION)
                    assert prepared.checked_record(snapshot, selected)[0] == cut
                assert prepared.checked_record(snapshot, selected)[0] == cut
                for root in (live, restored):
                    verify_qualification(root / "native" / native_memory, root / prepared.QUALIFYING_ACTION)
                if qualifying_action:
                    verify_qualification(template / MEMORY, native_action)
                for name, receipt in seed_receipts.items():
                    native_input_receipt(seed / name, receipt["journal"], receipt)
                evidence.passed(boundary, journal, "continuation_replay")
    if initialized:
        assert template_receipt(template) == original_template
    scope = "five initialized native owners" if initialized else "one synthetic native owner"
    print(f"original C prepared-set checkpoint and continuation ({scope}): "
          f"{evidence.completed}/{len(evidence.plan)} cases passed")
    return evidence.completed


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=lambda name: str(Path(name).resolve()))
    parser.add_argument("--seed-builder", required=True, type=lambda name: str(Path(name).resolve()))
    parser.add_argument("--extended-binary", required=True, type=lambda name: str(Path(name).resolve()))
    parser.add_argument("--boundary", action="append", type=int, choices=(1, 2, 3, 4),
                        help="Select seed boundary; default: all four")
    parser.add_argument("--native-template", type=Path,
                        help="Sealed detached native-only fixture produced by exact executable initialization")
    parser.add_argument("--output-dir", type=Path,
                        help="Existing empty directory for original case evidence and isolated artifacts")
    args = parser.parse_args()
    run(args.binary, args.seed_builder, args.extended_binary, args.boundary, args.native_template,
        output_dir=args.output_dir)
