#!/usr/bin/env python3
"""CI-22/V30–V36: matched original model-boundary and delivery owners.

One original C seed, independent clones, all three physical layouts and
DELETE/WAL. Scripted choices, not Llama accuracy or production activation.
Each request/response runs in a fresh process; persisted owners determine
continuation. Existing layout-specific publication owners verify delivery.
"""
import argparse
from contextlib import closing
import copy
import json
import os
import sqlite3
from pathlib import Path
import subprocess
import sys

from r2_cognitive_compatibility_common import archive
from r2_cognitive_pending_compatibility import compile_fixture
from r2_cognitive_layout_workload import SOURCES as DELIVERY_SOURCES, journal_mode, verify_seed, verify_final
from r2_cognitive_layout_outcome import (
    copy_native_input, native_input_receipt, ro, digest, decision, stage, validate_stage, verify_initial,
)
from r2_cognitive_layout_receipts import sha256
from r2_cognitive_single_file import audit, from_snapshot, ROLES
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, MANIFEST
from r2_cognitive_topology_report import verified_topology_catalog
from r2_cognitive_installed_native_seed import INSTALLED_NATIVE, MEMORY, template_receipt, verify_installed_seed
from r2_cognitive_native_installation_receipt import INITIALIZED, regular_identity

REPO = Path(__file__).resolve().parents[1]
DRIVER = Path("tests/r2_cognitive_matched_reasoning.py")
SOURCES = {**DELIVERY_SOURCES, "reasoning": "cognitive_matched_reasoning_runtime.c"}
LAYOUTS = ("one", "three", "four")
JOURNALS = ("DELETE", "WAL")
ROOTS, PAGES = 53, 27
PHASES = (("reject", 0), *(("assess", i) for i in range(1, ROOTS + 1)),
          *(("synthesis", i) for i in range(1, PAGES + 1)), ("build", 0), ("adopt", 0))
ACCEPTED = ROOTS + PAGES + 1


def require(ok, message):
    if not ok:
        raise ValueError(message)


def count(db, name):
    return db.execute(f"SELECT count(*) FROM main.{name}").fetchone()[0]


def make_seed(base, binary, timeout, template):
    seed = base / "seed"
    seed.mkdir()
    template_seal = template_receipt(template) if template is not None else None
    if template is not None:
        audit._copy_marker(template / MEMORY, seed / "native.db")
    subprocess.run([binary, "--seed-installed" if template is not None else "--seed-compatibility", seed, "6"],
                   check=True, timeout=timeout)
    native_base = verify_installed_seed(template / MEMORY, seed / "native.db") if template is not None else 0
    if template is not None:
        require(template_receipt(template) == template_seal, "original initialized native template changed")
    receipts = {name: native_input_receipt(seed / name, None) for name in ("work", "queue", "index", "native.db")}
    snapshot = base / "seed-sealed"
    audit.create_snapshot_set(seed, snapshot, cognitive_paths={
        f"Cognitive/{role}.db": seed / ("work" if role == "workspace" else role) for role in ROLES})
    seal = audit.verify_snapshot_manifest(snapshot)
    require(seal["status"] == "verified", "original concept seed did not seal")
    catalog = verified_topology_catalog(snapshot, compare_original=True)
    require(catalog["snapshot_manifest_sha256"] == seal["manifest_sha256"], "schema inventory seal differs")
    with closing(ro(seed / "work")) as w, closing(ro(seed / "index")) as i, closing(ro(seed / "native.db")) as n:
        thread, version = w.execute("SELECT id,version FROM main.ci_thread").fetchone()
        require(count(w, "ci_thread") == 1 and count(w, "ci_concept_reasoning") == 0 and
                count(w, "ci_extended_assessment") == 0 and count(w, "ci_extended_synthesis") == 0 and
                count(w, "ci_extended_decision_v1") == 0 and count(i, "ci_extended_result_v1") == 0,
                "seed is not an initial unassessed concept")
        quota = w.execute("SELECT q1,q2,q3,q4,q5 FROM main.ci_workspace_meta").fetchone()
        table = "r2_log_conversations" if template is not None else "r2_log_pending_conversations"
        texts = dict(n.execute(f"SELECT event_id,user_text FROM main.{table} WHERE event_id>?", (native_base,)))
        require(set(texts) == set(range(native_base + 1, native_base + ROOTS + 1)), "original native corpus differs")
    verify_seed(seed, receipts)
    return seed, snapshot, seal, receipts, catalog, thread, version, quota, texts, template_seal, native_base


def assemble(root, seed, snapshot, layout, journal, receipt, quota, template):
    root.mkdir()
    native = (root / "native" / MEMORY if template is not None else
              root / ("native/native.db" if layout == "four" else "native.db"))
    native.parent.mkdir(exist_ok=True)
    copied = copy_native_input(seed / "native.db", native, receipt)
    companions = {}
    if template is not None:
        for name in (*INSTALLED_NATIVE, INITIALIZED):
            if name == MEMORY:
                continue
            target = native.parent / name
            audit._copy_marker(template / name, target)
            require(sha256(target) == sha256(template / name), "native companion clone differs")
            companions[name] = {"identity": regular_identity(target, nonempty=name != INITIALIZED), "sha256": sha256(target)}
    source = lambda role: snapshot / f"Cognitive/{role}.db"
    extra = None
    if layout == "one":
        work = index = root / "combined.db"
        binding = from_snapshot(snapshot, work)
        identity = [binding["source_manifest_sha256"], binding["physical_catalog_sha256"],
                    *(binding["source_schema_sha256"][role] for role in ROLES), *binding["lineage"]]
        paths = {"combined": "combined.db"}
        args = [native, work, *identity]
        delivery = [work, *identity, "--measure-delivery", native]
    elif layout == "three":
        paths = {"workspace": "work", "queue": "queue", "index": "index"}
        for role, name in paths.items():
            audit.snapshot_database(source(role), root / name)
        work, index = root / "work", root / "index"
        args = [native, work, root / "queue", index, *quota]
        delivery = [root, "measure-installed", native, *quota] if template is not None else [root, "measure"]
    else:
        require(layout == "four", "unknown physical layout")
        split = root / "split"
        projection = enroll_index(split, assemble_index(source("index"), split))
        work, index = root / "workspace.db", split / "knowledge.db"
        audit.snapshot_database(source("workspace"), work)
        audit.snapshot_database(source("queue"), root / "queue.db")
        (native.parent / ".r2-cognitive-set-v1").write_bytes(b"R2CISET1" + b"".join(projection.identity()[:4]))
        paths = {"workspace": "workspace.db", "queue": "queue.db",
                 "episodic": "split/episodic.db", "knowledge": "split/knowledge.db"}
        roles = [root / paths[role] for role in ("workspace", "queue", "episodic", "knowledge")]
        args = [native, split / MANIFEST, native.parent, *roles, *quota]
        delivery = [split / MANIFEST, native.parent, *roles, native, "measure-resume"]
        extra = split, projection
    for name in paths.values():
        journal_mode(root / name, journal)
    journal_mode(native, journal)
    baseline = native_input_receipt(native, journal)
    require(baseline["main"]["identity"] == copied["main"]["identity"], "native clone replaced")
    logs = root / "logs"
    logs.mkdir()
    return {"root": root, "layout": layout, "journal": journal, "work": work, "index": index, "native": native,
            "paths": paths, "args": args, "delivery": delivery, "extra": extra, "baseline": baseline, "logs": logs,
            "companions": companions}


def invoke(argv, log, timeout):
    argv = [str(arg) for arg in argv]
    with log.with_suffix(".stdout").open("wb") as out, log.with_suffix(".stderr").open("wb") as err:
        subprocess.run(argv, check=True, stdout=out, stderr=err, timeout=timeout)
    return log.with_suffix(".stdout").read_text(encoding="utf-8")


def native_unchanged(case):
    for name, expected in case["companions"].items():
        path = case["native"].parent / name
        require({"identity": regular_identity(path, nonempty=name != INITIALIZED), "sha256": sha256(path)} == expected,
                "unmodified native companion differs: " + name)
    return native_input_receipt(case["native"], case["journal"], case["baseline"])


def comparable(record, phase, ordinal, texts):
    """Only placement-specific adoption seal and observation ordinal differ legitimately.

    Full original requests, replies, receipts and physical proofs are retained.
    Do not remove any other semantic field to make different results match.
    """
    require(record["phase"] == phase, "owner returned wrong phase")
    require(type(record["before"]) is int and type(record["after"]) is int, "invalid thread version")
    if phase == "build":
        require(record["after"] == record["before"] and record["native_reads"] == 0,
                "pre-decision build changed reasoning or read native data")
        return {"phase": phase, "version": record["after"]}
    accept = phase != "reject"
    require(record["accepted"] is accept and record["after"] == record["before"] + int(accept),
            "unexpected model-return disposition")
    require(type(record["native_reads"]) is int and record["native_reads"] > 0, "no actual native input reads")
    request, response = copy.deepcopy(record["request"]), copy.deepcopy(record["response"])
    sources = record["sources"]
    utterances = request["utterances"]
    require(0 < len(sources) == len(utterances) <= 3, "bounded source inventory differs")
    for slot, (source, row) in enumerate(zip(sources, utterances), 1):
        require(source["owner"] == 2 and source["native_id"] in texts and
                type(source["revision"]) is int and type(source["observation"]) is int and
                0 < source["revision"] <= source["observation"] and
                len(bytes.fromhex(source["generation"])) == 16 and len(bytes.fromhex(source["digest"])) == 32 and
                row["slot"] == slot and row["native_event"] == source["native_id"] and
                row["source_revision"] == source["revision"] and row["user_text"] == texts[source["native_id"]],
                "model input does not identify exact original utterance/revision")
    if phase == "assess":
        expected_root = sorted(texts)[ordinal - 1]
        require(record["root"] == expected_root and sources[0]["native_id"] == expected_root, "assessment skipped or repeated a root")
    if phase == "adopt":
        seal = record["offer_seal"]
        require(len(bytes.fromhex(seal)) == len(bytes.fromhex(record["offer_manifest"])) == 32 and
                request["extended_semantic_review"]["adoption_seal"] == seal and response["knowledge"]["seal"] == seal,
                "adoption does not name this layout's verified offer")
        request["extended_semantic_review"]["adoption_seal"] = "verified-layout-local-seal"
        response["knowledge"]["seal"] = "verified-layout-local-seal"
    return {"phase": phase, "before": record["before"], "after": record["after"], "accepted": accept,
            "request": request, "response": response,
            "sources": [{k: v for k, v in row.items() if k != "observation"} for row in sources]}


def verify_work(case, thread, version, accepted, phase, ordinal, record):
    with closing(ro(case["work"])) as w, closing(ro(case["index"])) as i:
        w.execute("BEGIN")
        i.execute("BEGIN")
        require(w.execute("SELECT version FROM main.ci_thread WHERE id=?", (thread,)).fetchone() == (version + accepted,),
                "actual saved checkpoint version differs")
        require(count(w, "ci_concept_reasoning") == accepted and
                count(w, "ci_extended_assessment") == min(accepted, ROOTS) and
                count(w, "ci_extended_synthesis") == min(max(accepted - ROOTS, 0), PAGES) and
                count(w, "ci_extended_decision_v1") == int(accepted == ACCEPTED) and
                count(i, "ci_extended_result_v1") == 0, "reasoning ledger counts differ from completed operations")
        if phase not in ("reject", "build"):
            rid, saved, wait, note = w.execute("SELECT id,version,wait,note FROM main.ci_concept_reasoning ORDER BY id DESC LIMIT 1").fetchone()
            require(saved == record["after"] and wait == int(record["response"]["wait"]) and
                    note == record["response"]["note"], "saved decision differs from model response")
            rows = w.execute("SELECT generation,native_id,observation,revision,digest FROM main.ci_concept_reasoning_source "
                             "WHERE receipt=? ORDER BY slot", (rid,)).fetchall()
            expected = [(bytes.fromhex(s["generation"]), s["native_id"], s["observation"], s["revision"], bytes.fromhex(s["digest"]))
                        for s in record["sources"]]
            require(rows == expected, "saved source receipts differ from exact model input")
            if phase == "assess":
                assessment = w.execute("SELECT ordinal,native_id,receipt,slot,kind,note FROM main.ci_extended_assessment "
                                       "ORDER BY ordinal DESC LIMIT 1").fetchone()
                require(assessment == (ordinal, record["root"], rid, 1, 1, record["response"]["extended_review"]["note"]),
                        "actual assessment does not match original source/response")
            elif phase == "synthesis":
                synth = w.execute("SELECT from_count,through_count,receipt,note FROM main.ci_extended_synthesis "
                                  "ORDER BY through_count DESC LIMIT 1").fetchone()
                require(synth == ((ordinal - 1) * 2, min(ordinal * 2, ROOTS), rid,
                                  record["response"]["extended_synthesis"]["note"]), "actual synthesis page differs")
        if phase == "build":
            frames = stage(w, "r2w_" if case["layout"] == "one" else "")
            require(len(frames[0]) == len(frames[2]) == 1 and len(frames[1]) == ROOTS + PAGES and
                    frames[2][0][-1] == 1 and frames[0][0][5] is not None, "complete original stage was not verified")
        if phase == "adopt":
            d = decision(w)
            require(d[-1] == 1 and d[2].hex() == record["offer_manifest"] and d[3].hex() == record["offer_seal"],
                    "durable decision differs from verified model offer")
            validate_stage(stage(w, "r2w_" if case["layout"] == "one" else ""), d)
    native_unchanged(case)


# Compare stable semantic fields separately from execution-specific observation
# ordinals, chain digests and layout-local manifest/proof identities. The latter
# are retained in the original databases and checked by each actual owner.
LEDGERS = {
    "thread": "SELECT * FROM main.ci_thread ORDER BY id",
    "thread_dependencies": "SELECT thread,ordinal,generation,owner,native_id,revision,digest FROM main.ci_thread_dep ORDER BY thread,ordinal",
    "checkpoints": "SELECT * FROM main.ci_concept_checkpoint ORDER BY thread,version",
    "reasoning": "SELECT id,thread,version,wait,note,polarity,status FROM main.ci_concept_reasoning ORDER BY id",
    "reasoning_sources": "SELECT receipt,slot,generation,native_id,revision,digest FROM main.ci_concept_reasoning_source ORDER BY receipt,slot",
    "session": "SELECT * FROM main.ci_extended_session ORDER BY thread,start_version",
    "assessment": "SELECT thread,start_version,ordinal,ref,receipt,slot,version,generation,native_id,revision,digest,kind,note FROM main.ci_extended_assessment ORDER BY ordinal",
    "synthesis": "SELECT thread,start_version,receipt,version,from_count,through_count,prior_receipt,note FROM main.ci_extended_synthesis ORDER BY through_count",
}


def ledger(case):
    with closing(ro(case["work"])) as db:
        db.execute("BEGIN")
        return {key: digest(db.execute(sql).fetchall()) for key, sql in LEDGERS.items()}


def publish(case, binaries, timeout):
    combined = case["layout"] == "one"
    with closing(ro(case["work"])) as db:
        db.execute("BEGIN")
        d = decision(db)
        source = stage(db, "r2w_" if combined else "")
        validate_stage(source, d)
    operation = d, source
    initial = verify_initial(case["work"], case["index"], operation, 1, combined=combined)
    argv = [binaries[case["layout"]], *case["delivery"]]
    if case["layout"] == "four":
        argv.extend((d[1], *case["quota"]))
    invoke(argv, case["logs"] / "delivery", timeout)
    final = verify_final(case["root"], case["paths"], case["journal"], case["work"], case["index"], operation, case["extra"])
    require(final["source_count"] == ROOTS, "delivered evidence inventory differs")
    with closing(ro(case["index"])) as i, closing(ro(case["work"])) as w:
        i.execute("BEGIN")
        w.execute("BEGIN")
        prefix = "r2i_" if combined else ""
        delivered = i.execute(f"SELECT f.generation,f.native_id,s.revision,s.digest FROM main.{prefix}ci_extended_frame_v1 f "
                              "JOIN main.ci_extended_delivery_source_v1 s ON f.manifest=s.manifest AND f.position=s.position "
                              "ORDER BY f.native_id").fetchall()
        assessments = w.execute("SELECT generation,native_id,revision,digest FROM main.ci_extended_assessment ORDER BY native_id").fetchall()
        require(delivered == assessments, "delivery revisions differ from actual assessment provenance")
        result = i.execute("SELECT id,candidate,workspace,receipt,thread,version,note FROM main.ci_extended_result_v1").fetchall()
        semantic = {"result": digest(result), "sources": digest(delivered)}
    native_unchanged(case)
    return {"initial": initial, "final": final, "common_semantics": semantic}


def recall_after_delivery(case, binaries, texts, installed, timeout):
    """Read through the actual foreground consumer, then correct one endpoint
    in this private native clone. No change is made to the sealed seed."""
    with closing(ro(case["index"])) as db:
        subject, object_ = db.execute(
            "SELECT a.native_id,b.native_id FROM ci_candidate c "
            "JOIN ci_ref a ON a.id=c.subject JOIN ci_ref b ON b.id=c.object"
        ).fetchone()
    require(subject in texts and object_ in texts and subject != object_,
            "candidate endpoints differ from original corpus")
    cue = next(root for root in sorted(texts)[ROOTS // 2:]
               if root not in (subject, object_))
    def query(phase):
        argv = [binaries["reasoning"], case["layout"], cue, phase, *case["args"]]
        value = json.loads(invoke(argv, case["logs"] / phase, timeout))
        require(value["phase"] == phase and value["cue"] == cue and value["native_reads"] > 0,
                "foreground context did not resolve original cue")
        return value
    before = query("recall")
    require(before["current"] and before["historical_roots"] == ROOTS and
            before["verified"] == before["sources"] and before["feedback_anchor"] in (subject, object_) and
            "Prior integrated interpretation=" in before["context"],
            "accepted relation not consumed by original foreground formatter")
    original = native_unchanged(case)
    # Keep a byte-exact independent pre-correction artifact. The mutable
    # target is always this fixture's private clone, not an installed R2.
    copy_native_input(case["native"], case["root"] / "native-before-correction.db", original)
    table = "r2_log_conversations" if installed else "r2_log_pending_conversations"
    with closing(sqlite3.connect(case["native"])) as db:
        with db:
            require(db.execute(f"SELECT user_text FROM main.{table} WHERE event_id=?", (subject,)).fetchone()
                    == (texts[subject],), "correction target did not identify original endpoint")
            cursor = db.execute(f"UPDATE main.{table} SET user_text=? WHERE event_id=?",
                                (texts[subject] + " [corrected native endpoint]", subject))
            require(cursor.rowcount == 1, "correction did not affect exactly one endpoint")
    corrected = native_input_receipt(case["native"], case["journal"])
    require(corrected["main"]["identity"] == original["main"]["identity"] and
            corrected["main"]["sha256"] != original["main"]["sha256"],
            "native correction did not preserve identity and change bytes")
    after = query("recall-revised")
    require(not after["current"] and not after["historical_roots"] and after["verified"] < after["sources"] and
            not after["feedback_anchor"] and "Prior integrated interpretation is not current evidence" in after["context"],
            "changed native endpoint did not suppress stale synthesis")
    require(native_input_receipt(case["native"], case["journal"], corrected) == corrected,
            "foreground consumer modified corrected native source")
    for name, expected in case["companions"].items():
        path = case["native"].parent / name
        require({"identity": regular_identity(path, nonempty=name != INITIALIZED), "sha256": sha256(path)} == expected,
                "correction affected unrelated native owner")
    # The original result/receipt remains persisted. Recall must not turn
    # a source correction into an invented replacement adoption.
    with closing(ro(case["index"])) as db:
        require(db.execute("SELECT id FROM ci_extended_result_v1").fetchone() == (before["receipt"],),
                "foreground context changed persisted adoption")
    return {"current": before, "revised": after, "native_before": original,
            "native_corrected": corrected, "corrected_endpoint": subject}


def execute(base, revision, args):
    report = {"revision": revision, "sanitize": args.sanitize, "journals": args.journal or list(JOURNALS),
              "scope": "scripted matched native model-boundary, delivery and foreground recall fixture; not real model accuracy",
              "status": "incomplete", "binaries": {}, "cases": [], "matched_phases": [],
              "installed_native": args.native_template is not None}
    result_path = base / "matched-reasoning.json"
    def retain():
        result_path.write_text(json.dumps(report, sort_keys=True, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    retain()
    try:
        binaries = {}
        for name, source in SOURCES.items():
            path = base / (name + "-owner")
            compile_fixture(REPO / "tests" / source, REPO, path, args.sanitize, log=base / (name + "-build.log"))
            binaries[name] = path
            report["binaries"][name] = {"source_sha256": sha256(REPO / "tests" / source), "binary_sha256": sha256(path)}
            retain()
        template = args.native_template.absolute() if args.native_template is not None else None
        seed, snapshot, seal, receipts, catalog, thread, version, quota, texts, template_seal, native_base = make_seed(
            base, binaries["seed"], args.timeout, template)
        report["seed"] = {"seal": seal, "receipts": receipts, "schema_inventory": catalog, "thread": thread,
                          "version": version, "native_roots": len(texts), "native_base": native_base,
                          "installed_template": template_seal}
        retain()
        require(catalog["original_runtime_source_comparison"]["status"] == "matched", "original runtime catalog differs")
        reference_ledger = reference_result = reference_recall = None
        for journal in report["journals"]:
            cases = []
            native_value = None
            for layout in LAYOUTS:
                case = assemble(base / f"{journal.lower()}-{layout}", seed, snapshot, layout, journal, receipts["native.db"], quota, template)
                case["quota"] = quota
                main = case["baseline"]["main"]
                identity = main["bytes"], main["sha256"]
                require(native_value is None or native_value == identity, "matched native clone bytes differ")
                native_value = identity
                case["record"] = {"layout": layout, "journal": journal, "native_before": case["baseline"],
                                  "status": "started", "steps": [], "native_companions": case["companions"]}
                report["cases"].append(case["record"])
                cases.append(case)
                retain()
            accepted = 0
            for number, (phase, ordinal) in enumerate(PHASES):
                expected = accepted + int(phase not in ("reject", "build"))
                common = None
                shift = number % len(cases)
                for case in cases[shift:] + cases[:shift]:
                    log = case["logs"] / f"{number:03d}-{phase}"
                    argv = [binaries["reasoning"], case["layout"], thread, phase, *case["args"]]
                    raw = invoke(argv, log, args.timeout)
                    record = json.loads(raw)
                    require(record["before"] == version + accepted, "owner resumed different saved version")
                    normalized = comparable(record, phase, ordinal, texts)
                    verify_work(case, thread, version, expected, phase, ordinal, record)
                    case["record"]["steps"].append({"number": number, "phase": phase, "ordinal": ordinal,
                        "before": record["before"], "after": record["after"], "native_reads": record["native_reads"],
                        "receipt_sha256": sha256(log.with_suffix(".stdout"))})
                    retain()
                    require(common is None or common == normalized, f"matched model semantics differ: {journal} {phase} {ordinal}")
                    common = normalized
                accepted = expected
                report["matched_phases"].append({"journal": journal, "number": number, "phase": phase, "ordinal": ordinal})
                retain()
            require(accepted == ACCEPTED, "complete assessment/synthesis/adoption plan required")
            for case in cases:
                observed = ledger(case)
                require(reference_ledger is None or reference_ledger == observed, "matched durable reasoning ledger differs")
                reference_ledger = observed
                case["record"]["ledger"] = observed
                delivery = publish(case, binaries, args.timeout)
                require(reference_result is None or reference_result == delivery["common_semantics"], "matched published semantics differ")
                reference_result = delivery["common_semantics"]
                case["record"]["delivery"] = delivery
                case["record"]["native_after"] = native_unchanged(case)
                recall = recall_after_delivery(case, binaries, texts, template is not None, args.timeout)
                semantic = {phase: {k: v for k, v in recall[phase].items() if k != "native_reads"}
                            for phase in ("current", "revised")}
                require(reference_recall is None or reference_recall == semantic,
                        "matched foreground interpretation/reconsideration differs")
                reference_recall = semantic
                case["record"]["foreground"] = recall
                case["record"]["status"] = "completed"
                retain()
            verify_seed(seed, receipts)
            require(audit.verify_snapshot_manifest(snapshot) == seal, "original seed seal changed")
            if template is not None:
                require(template_receipt(template) == template_seal, "initialized native template changed during workload")
            print(f"PASS {journal}: three layouts, {ACCEPTED} accepted responses each, original delivery", flush=True)
        report["status"] = "passed"
    except BaseException as error:
        report["status"] = "failed"
        report["failure"] = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        retain()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--native-template", type=Path,
                        help="Sealed five-owner native-only fixture from the original full-native checkpoint run")
    parser.add_argument("--journal", action="append", choices=JOURNALS)
    parser.add_argument("--timeout", type=int, default=900)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    base = args.output_dir.absolute()
    if (not __debug__ or args.timeout <= 0 or not base.is_dir() or any(base.iterdir()) or
            any(p.is_symlink() for p in (base, *base.parents)) or
            (args.journal and len(args.journal) != len(set(args.journal)))):
        parser.error("assertions, distinct journals, positive timeout and empty regular output required")
    if args.execute_archive:
        require(REPO.parent == base.parent, "archive execution requires private sibling output directory")
        execute(base, args.candidate, args)
        return 0
    candidate = base / "candidate"
    revision = archive(args.candidate, candidate)
    run = base / "run"
    run.mkdir()
    argv = [sys.executable, "-E", "-s", "-B", str(candidate / DRIVER), "--execute-archive",
            "--candidate", revision, "--output-dir", str(run), "--timeout", str(args.timeout)]
    for journal in args.journal or ():
        argv.extend(("--journal", journal))
    if args.native_template is not None:
        argv.extend(("--native-template", str(args.native_template.absolute())))
    env = os.environ.copy()
    if args.sanitize:
        argv.append("--sanitize")
        env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
    subprocess.run(argv, cwd=candidate, env=env, check=True)
    result = json.loads((run / "matched-reasoning.json").read_text(encoding="utf-8"))
    journals = args.journal or list(JOURNALS)
    require(result["status"] == "passed" and result["revision"] == revision and result["journals"] == journals and
            result["sanitize"] is args.sanitize and result["installed_native"] is (args.native_template is not None) and
            len(result["cases"]) == len(journals) * len(LAYOUTS) and
            len(result["matched_phases"]) == len(journals) * len(PHASES) and
            all(c["status"] == "completed" and len(c["steps"]) == len(PHASES) for c in result["cases"]),
            "archived matched reasoning workload incomplete")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
