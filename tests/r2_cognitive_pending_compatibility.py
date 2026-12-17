#!/usr/bin/env python3
"""Cross-revision native extended-operation compatibility on synthetic owners.

Seed a real accepted operation via the candidate's existing native semantic
fixture, and independently via the pinned baseline fixture's original owner
logic. Other explicitly selected baselines retain candidate-produced scope.
Run the same small component driver against two immutable
header revisions. Exercise durable copy, verification and commit/ack
boundaries. This is NOT an old/new full R2 executable or real model test.
"""
from __future__ import annotations

import argparse
from contextlib import closing, nullcontext
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

from r2_cognitive_compatibility_common import BASELINE, OWNERS, archive, extended_history, preserve_history, ro
from r2_cognitive_classification_history import classification_history, verify_classification_history
from r2_cognitive_layout_outcome import native_input_receipt
from r2_cognitive_table_image import logical_image, configure_journal, require_journal
from r2_cognitive_native_installation_receipt import regular_identity, append_receipt

FILES = ("native.db", "work", "queue", "index")
JOURNALS = ("DELETE", "WAL")


def compile_fixture(source: Path, headers: Path, output: Path, sanitize: bool, *,
                    log: Path | None = None) -> None:
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-I", str(headers)]
    if sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
    compiler = shlex.split(os.environ.get("CC", "cc"))
    # Retain compiler diagnostics before reporting a failed build. Existing
    # callers without a retained output directory still use the terminal.
    with (nullcontext(None) if log is None else log.open("w", encoding="utf-8")) as stream:
        subprocess.run(compiler + flags + ["-UNDEBUG", str(source), "-o", str(output),
                       "-lsqlite3", "-lcrypto", "-ljson-c"], check=True, timeout=180,
                       stdout=stream, stderr=subprocess.STDOUT if stream is not None else None)


# The pinned older fixture already produces a real 53-root decision. Its
# original entry point deletes the private stores after the test. Adapt only
# the fixture's output path and stop boundary; compile all owner logic
# against the untouched older archive. Never manufacture a legacy row.
LEGACY_SEED_BLOB = "fcd0bff4f365d74f8d38f94ea7fcf3eb1666dcd7"


def baseline_seed_source(raw: bytes) -> str:
    blob = hashlib.sha1(b"blob " + str(len(raw)).encode("ascii") + b"\0" + raw).hexdigest()
    if blob != LEGACY_SEED_BLOB:
        raise ValueError("historical seed source differs from the reviewed baseline")
    source = raw.decode("utf-8")
    changes = (
        ('static void explicit_choice(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration g,int roots,int change_before_publish,const char *work_path)',
         'static int retained_boundary;\nstatic const char *retained_directory;\nstatic void explicit_choice(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration g,int roots,int change_before_publish,const char *work_path)'),
        ('    memcpy(manifest,pending.offer.manifest,32);\n    /* Fault before the first destination stage.',
         """    memcpy(manifest,pending.offer.manifest,32);
    if(retained_boundary) {
        if(retained_boundary==1) return;
        R2CIExtendedFreshness flight={0};
        R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
        if(retained_boundary==4)
            sql(s->work,"CREATE TEMP TRIGGER retain_ack BEFORE UPDATE ON main.ci_extended_decision_v1 "
                "BEGIN SELECT RAISE(ABORT,'retained baseline ack'); END;");
        int stopped=0;
        for(int64_t unit=0;unit<staged.position*4+16;unit++) {
            int64_t after=0,receipt=0;
            int n=r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&flight,reader,src,&state);
            if(retained_boundary==4 && n==-1) {
                assert(scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;")==1 &&
                       scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
                stopped=1;
                break;
            }
            assert(n>=0 && state==R2_CI_KINTENT_PENDING);
            R2CIExtendedStage destination={0};
            assert(r2_ci_stage_load(s->index,manifest,&destination)==1);
            if((retained_boundary==2 && destination.position==2 && !destination.sealed) ||
               (retained_boundary==3 && destination.sealed &&
                scalar(s->index,"SELECT count(*) FROM ci_extended_verify_v1 WHERE verified=1;")==1)) {
                assert(!scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
                stopped=1;
                break;
            }
        }
        assert(stopped && scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
        if(retained_boundary==4) sql(s->work,"DROP TRIGGER temp.retain_ack;");
        return;
    }
    /* Fault before the first destination stage."""),
        ('    sqlite3 *src=NULL;char dir[]="/tmp/r2-ci-semantic-XXXXXX";assert(mkdtemp(dir));\n    char work[256],queue[256],index[256];',
         """    sqlite3 *src=NULL;char temp[]="/tmp/r2-ci-semantic-XXXXXX";
    const char *dir=retained_directory?retained_directory:mkdtemp(temp);
    assert(dir && strlen(dir)<4080);
    char work[4096],queue[4096],index[4096],native[4096];"""),
        ('    assert(!sqlite3_open(":memory:",&src));',
         """    assert(snprintf(native,sizeof(native),"%s/native.db",dir)>0);
    if(retained_directory) {
        assert(access(work,F_OK)!=0 && access(queue,F_OK)!=0 &&
               access(index,F_OK)!=0 && access(native,F_OK)!=0);
    }
    assert(!sqlite3_open(retained_directory?native:":memory:",&src));"""),
        ('        unlink(work);unlink(queue);unlink(index);rmdir(dir);\n        return 0;\n    }\n    if(eligible==3 || eligible==8)',
         """        if(!retained_directory) {unlink(work);unlink(queue);unlink(index);rmdir(dir);}
        return 0;
    }
    if(eligible==3 || eligible==8)"""),
        ('int main(void)\n{\n    assert(!run(1)',
         """int main(int argc,char **argv)
{
    if(argc==4 && !strcmp(argv[1],"--seed-compatibility") &&
       argv[2][0]=='/' && strlen(argv[3])==1 && argv[3][0]>='1' && argv[3][0]<='4') {
        retained_directory=argv[2];retained_boundary=argv[3][0]-'0';
        return run(1);
    }
    if(argc!=1) return 2;
    assert(!run(1)"""),
    )
    for before, after in changes:
        if source.count(before) != 1:
            raise ValueError("historical seed adaptation anchor differs")
        source = source.replace(before, after, 1)
    return source


def snapshot(directory: Path) -> tuple[dict[str, set[tuple]], int, int]:
    history: dict[str, set[tuple]] = {}
    for owner, filename in (("native", "native.db"), ("workspace", "work"),
                            ("queue", "queue"), ("index", "index")):
        with closing(ro(directory / filename)) as db, db:
            db.execute("BEGIN")
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
            if owner == "native":
                for table in ("r2_log_events", "r2_log_conversations",
                              "r2_log_pending_conversations", "r2_sensory_journal",
                              "r2_sensory_journal_diary_links", "r2_sensory_journal_reflection_links",
                              "r2_ci_store_identity"):
                    history[table] = set(db.execute("SELECT * FROM " + table).fetchall())
                assert len(history["r2_log_pending_conversations"]) == 53
            else:
                app = db.execute("PRAGMA application_id").fetchone()[0]
                identity = db.execute(OWNERS[owner]).fetchall()
                assert app and len(identity) == 1
                history[owner + "_identity"] = {(app, *identity[0])}
                history.update(extended_history(db, owner))
                history.update(classification_history(db, owner))
                if owner == "workspace":
                    decisions = db.execute("SELECT state FROM ci_extended_decision_v1").fetchall()
                    assert len(decisions) == 1 and decisions[0][0] in (1, 2)
                    state = decisions[0][0]
                if owner == "index":
                    results = db.execute("SELECT count(*) FROM ci_extended_result_v1").fetchone()[0]
    verify_classification_history(history)
    assert len(history["extended_decisions"]) == 1
    assert history["workspace_accepted_manifests"] and history["workspace_accepted_frames"]
    assert history["extended_reasoning_slots"]
    assert history["queue_identity"] and history["index_identity"]
    assert next(iter(history["queue_identity"]))[2] == next(iter(history["index_identity"]))[1]
    if state == 2:
        assert results == 1 and history["extended_applied_keys"] == history["extended_result_keys"]
    return history, state, results


def destination_progress(directory: Path) -> tuple[int, int, int]:
    """Distinguish a copied header, durable frames, verification and observations."""
    with closing(ro(directory / "index")) as db, db:
        db.execute("BEGIN")
        stages = db.execute("SELECT position FROM ci_extended_manifest_v1").fetchall()
        verification = db.execute("SELECT position FROM ci_extended_verify_v1").fetchall()
        observations = db.execute("SELECT count(*) FROM ci_extended_delivery_source_v1").fetchone()[0]
        assert len(stages) <= 1 and len(verification) <= 1
        copied = stages[0][0] if stages else -1
        verified = verification[0][0] if verification else 0
        assert -1 <= copied and 0 <= verified <= max(0, copied) and observations >= 0
        return copied, verified, observations


def scenario_plan(old, new):
    return (
        ("accepted", 1, ((old, "step", 1), (new, "finish", 2))),
        ("copied", 2, ((new, "step", 1), (old, "step", 1), (new, "finish", 2))),
        ("verified", 3, ((old, "step", 1), (new, "finish", 2))),
        ("committed-old-ack", 4, ((new, "read", 1), (old, "ack", 2))),
        ("committed-new-ack", 4, ((old, "read", 1), (new, "ack", 2))),
    )



def observe(directory, journal, identities, native):
    """Independently retain physical binding and complete logical images."""
    require_journal(directory, FILES, journal)
    images = {name: logical_image(directory / name) for name in FILES}
    if {name: regular_identity(directory / name, nonempty=True) for name in FILES} != identities:
        raise ValueError("pending compatibility file identity changed")
    native_after = native_input_receipt(directory / "native.db", journal, native)
    return images, native_after


def cases(base: Path, seed: Path, old: Path, new: Path, env: dict[str, str],
          journals=JOURNALS, *, baseline_produced=False) -> int:
    if not __debug__:
        raise RuntimeError("pending compatibility requires Python assertions")
    journals = tuple(journals)
    if not journals or len(set(journals)) != len(journals) or not set(journals) <= set(JOURNALS):
        raise ValueError("invalid pending compatibility journal selection")
    scenarios = scenario_plan(old, new)
    evidence = base / "pending-compatibility.jsonl"
    plan = [(journal, name, boundary) for journal in journals for name, boundary, _ in scenarios]
    append_receipt(evidence, {"status": "started", "plan": plan})
    completed = 0
    for journal in journals:
        for name, boundary, actions in scenarios:
            label = journal + "/" + name
            stage = "seed"
            directory = base / journal.lower() / name
            try:
                directory.mkdir(parents=True)
                with (directory / "seed.log").open("w", encoding="utf-8") as log:
                    subprocess.run([str(seed), "--seed-compatibility", str(directory), str(boundary)],
                                   check=True, timeout=180, env=env, stdout=log, stderr=subprocess.STDOUT)
                stage = "initial"
                configure_journal(directory, FILES, journal)
                identities = {filename: regular_identity(directory / filename, nonempty=True)
                              for filename in FILES}
                native_input = native_input_receipt(directory / "native.db", journal)
                previous, state, count = snapshot(directory)
                images, native_after = observe(directory, journal, identities, native_input)
                native_image = images["native.db"]
                assert state == 1 and count == int(boundary == 4), label
                native = {k: v for k, v in previous.items() if k.startswith("r2_")}
                progress = destination_progress(directory)
                if boundary == 1:
                    assert progress == (-1, 0, 0), label
                elif boundary == 2:
                    assert progress == (2, 0, 0), label
                else:
                    assert progress[0] > 2 and progress[0] == progress[1], label
                    assert (progress[2] > 0) == (boundary == 4), label
                append_receipt(evidence, {"status": "seeded", "case": label, "boundary": boundary,
                                         "identities": identities, "native_input": native_after,
                                         "images": images, "progress": progress})
                if baseline_produced:
                    # The new initializer may legitimately add schema
                    # objects. Keep this distinct from exact replay, which
                    # is not permitted to change the post-upgrade image.
                    stage = "candidate-initializer"
                    with (directory / "candidate-initializer.log").open("w", encoding="utf-8") as log:
                        subprocess.run([str(new), str(directory), "open"], check=True,
                                       timeout=180, env=env, stdout=log, stderr=log)
                    current, next_state, next_count = snapshot(directory)
                    next_images, native_after = observe(directory, journal, identities, native_input)
                    preserve_history(previous, current, label + "/" + stage)
                    assert next_images["native.db"] == native_image, label
                    assert {k: v for k, v in current.items() if k.startswith("r2_")} == native
                    assert (next_state, next_count) == (state, count), label
                    assert destination_progress(directory) == progress, label
                    append_receipt(evidence, {"status": "migration-preserved", "case": label,
                                             "boundary": boundary, "before": images,
                                             "after": next_images, "native_input": native_after,
                                             "state": state, "result_count": count, "progress": progress})
                    previous, images = current, next_images
                for ordinal, (binary, mode, expected) in enumerate(
                        (*actions, (old, "read", 2), (new, "read", 2)), 1):
                    stage = f"{ordinal}-{binary.name}-{mode}"
                    with (directory / (stage + ".log")).open("w", encoding="utf-8") as log:
                        subprocess.run([str(binary), str(directory), mode], check=True, timeout=180,
                                       env=env, stdout=log, stderr=subprocess.STDOUT)
                    current, state, count = snapshot(directory)
                    next_images, native_after = observe(directory, journal, identities, native_input)
                    preserve_history(previous, current, label + "/" + stage)
                    assert next_images["native.db"] == native_image, label
                    assert {k: v for k, v in current.items() if k.startswith("r2_")} == native
                    assert state == expected and count == int(state == 2 or boundary == 4), label
                    observed = destination_progress(directory)
                    if mode == "step":
                        assert all(a <= b for a, b in zip(progress, observed)) and observed != progress, label
                    elif mode in ("read", "ack"):
                        assert observed == progress, label
                    if mode == "read":
                        # An already committed receipt read is not another
                        # publication. No native or cognitive logical image
                        # may be changed by either revision's read replay.
                        assert next_images == images, (label, stage, "read replay changed state")
                    if state == 2:
                        assert observed[0] == observed[1] and observed[2] > 0, label
                    append_receipt(evidence, {"status": "transition-passed", "case": label,
                                             "stage": stage, "state": state, "result_count": count,
                                             "images": next_images, "native_input": native_after,
                                             "progress": observed})
                    previous, progress, images = current, observed, next_images
                completed += 1
                append_receipt(evidence, {"status": "case-passed", "case": label})
                print(f"PASS {label}: original inputs, file identities and exact read replay retained",
                      flush=True)
            except BaseException as error:
                append_receipt(evidence, {"status": "failed", "case": label, "stage": stage,
                                         "type": type(error).__name__, "message": str(error),
                                         "completed": completed})
                raise
    if completed != len(plan):
        raise ValueError("pending compatibility plan incomplete")
    append_receipt(evidence, {"status": "passed", "completed": completed, "expected": len(plan)})
    return completed


def last_build_receipt(evidence: Path) -> dict:
    with evidence.open(encoding="utf-8") as stream:
        rows = [json.loads(line) for line in stream]
    if not rows or not isinstance(rows[-1], dict):
        raise ValueError("missing pending compatibility build receipt")
    return rows[-1]


def execute_archived(base: Path, old_sha: str, new_sha: str,
                     sanitize: bool, journals: tuple[str, ...]) -> int:
    """Run the compiler and verdict code from the exact candidate archive."""
    if not __debug__:
        raise RuntimeError("pending compatibility requires Python assertions")
    old, new = base / "old", base / "new"
    evidence = base / "pending-compatibility-build.jsonl"
    stage = "validate-archive"
    try:
        if (not base.is_absolute() or Path(__file__).resolve().parent != new / "tests" or
                any(p.is_symlink() for p in (base, *base.parents, old, new, new / "tests")) or
                not old.is_dir() or not new.is_dir() or
                any(len(sha) != 40 or any(c not in "0123456789abcdef" for c in sha)
                    for sha in (old_sha, new_sha)) or old_sha == new_sha or
                last_build_receipt(evidence) != {"status": "archived", "baseline": old_sha,
                                                  "candidate": new_sha}):
            raise ValueError("pending compatibility requires the retained exact candidate archive")
        journals = tuple(journals)
        if not journals or len(set(journals)) != len(journals) or not set(journals) <= set(JOURNALS):
            raise ValueError("invalid pending compatibility journal selection")
        driver = new / "tests/r2_cognitive_pending_compatibility.c"
        seed = base / "seed"
        old_bin, new_bin = base / "old-component", base / "new-component"
        for source, headers, binary in (
                (new / "tests/cognitive_extended_semantic_runtime.c", new, seed),
                (driver, old, old_bin), (driver, new, new_bin)):
            stage = "build-" + binary.name
            log = base / (binary.name + ".build.log")
            compile_fixture(source, headers, binary, sanitize, log=log)
            with binary.open("rb") as stream:
                seal = hashlib.file_digest(stream, "sha256").hexdigest()
            append_receipt(evidence, {"status": "built", "binary": binary.name, "sha256": seal,
                                      "log": log.name})
        baseline_seed = None
        if old_sha == BASELINE:
            stage = "build-baseline-seed"
            original = old / "tests/cognitive_extended_semantic_runtime.c"
            adapted = base / "baseline-retained-seed.c"
            adapted.write_text(baseline_seed_source(original.read_bytes()), encoding="utf-8")
            baseline_seed = base / "baseline-seed"
            log = base / "baseline-seed.build.log"
            compile_fixture(adapted, old, baseline_seed, sanitize, log=log)
            append_receipt(evidence, {"status": "built", "binary": baseline_seed.name,
                                      "sha256": hashlib.sha256(baseline_seed.read_bytes()).hexdigest(),
                                      "source_blob": LEGACY_SEED_BLOB,
                                      "adapted_source_sha256": hashlib.sha256(adapted.read_bytes()).hexdigest(),
                                      "log": log.name})
        env = os.environ.copy()
        if sanitize:
            env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        with driver.open("rb") as stream:
            seal = hashlib.file_digest(stream, "sha256").hexdigest()
        with Path(__file__).open("rb") as stream:
            harness = hashlib.file_digest(stream, "sha256").hexdigest()
        append_receipt(evidence, {"status": "ready", "driver": seal, "harness": harness,
                                  "baseline": old_sha, "candidate": new_sha})
        stage = "cases"
        count = cases(base, seed, old_bin, new_bin, env, journals)
        if count != 5 * len(journals):
            raise ValueError("pending compatibility case count incomplete")
        if baseline_seed is not None:
            stage = "baseline-produced-cases"
            historical = base / "baseline-produced"
            historical.mkdir()
            old_count = cases(historical, baseline_seed, old_bin, new_bin, env, journals,
                              baseline_produced=True)
            if old_count != 5 * len(journals):
                raise ValueError("baseline-produced pending compatibility case count incomplete")
            count += old_count
        append_receipt(evidence, {"status": "passed", "completed": count})
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "stage": stage,
                                  "type": type(error).__name__, "message": str(error)})
        raise
    print(f"PASS {count} cross-revision native component scenarios (synthetic owner; not whole R2)")
    return 0


def launch_archived(base: Path, old_sha: str, new_sha: str,
                    sanitize: bool, journals: tuple[str, ...]) -> int:
    """Isolate Python imports as well as the already isolated C sources."""
    evidence = base / "pending-compatibility-build.jsonl"
    scripts = base / "new" / "tests"
    bootstrap = (
        "import subprocess, sys; from pathlib import Path; "
        "sys.path.insert(0, sys.argv[1]); "
        "import r2_cognitive_pending_compatibility as driver\n"
        "try:\n"
        "    result = driver.execute_archived(Path(sys.argv[2]), sys.argv[3], sys.argv[4], "
        "bool(int(sys.argv[5])), tuple(sys.argv[6:]))\n"
        "except subprocess.CalledProcessError as error:\n"
        "    raise SystemExit(error.returncode if error.returncode > 0 else 128 - error.returncode)\n"
        "raise SystemExit(result)\n"
    )
    try:
        subprocess.run([sys.executable, "-I", "-B", "-c", bootstrap, str(scripts), str(base),
                        old_sha, new_sha, str(int(sanitize)), *journals], cwd=scripts, check=True)
        expected = (10 if old_sha == BASELINE else 5) * len(journals)
        if last_build_receipt(evidence) != {"status": "passed", "completed": expected}:
            raise ValueError("archived pending compatibility acceptance incomplete")
    except BaseException as error:
        if last_build_receipt(evidence).get("status") != "failed":
            append_receipt(evidence, {"status": "failed", "stage": "execute-archive",
                                      "type": type(error).__name__, "message": str(error)})
        raise
    return 0


def main() -> int:
    if not __debug__:
        raise RuntimeError("pending compatibility requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", default=BASELINE)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--journal", action="append", choices=JOURNALS,
                        help="Select journal modes; default: both DELETE and WAL")
    parser.add_argument("--output-dir", type=Path,
                        help="Existing empty private directory for exact source, fixtures and transition evidence")
    args = parser.parse_args()
    output = None if args.output_dir is None else args.output_dir.absolute()
    if output is not None and (not output.is_dir() or any(p.is_symlink() for p in (output, *output.parents))
                               or any(output.iterdir())):
        parser.error("--output-dir requires an existing empty regular directory")
    if args.journal is not None and len(set(args.journal)) != len(args.journal):
        parser.error("duplicate journal selection")
    with (tempfile.TemporaryDirectory(prefix="r2-pending-compatibility-") if output is None
          else nullcontext(str(output))) as tmp:
        base = Path(tmp)
        evidence = base / "pending-compatibility-build.jsonl"
        append_receipt(evidence, {"status": "started", "baseline_ref": args.baseline,
                                  "candidate_ref": args.candidate, "sanitize": args.sanitize,
                                  "journals": args.journal or JOURNALS})
        stage = "archive-baseline"
        try:
            old, new = base / "old", base / "new"
            old_sha = archive(args.baseline, old)
            stage = "archive-candidate"
            new_sha = archive(args.candidate, new)
            if old_sha == new_sha:
                parser.error("baseline and candidate must differ")
            print(f"Native component compatibility baseline={old_sha} candidate={new_sha}", flush=True)
            append_receipt(evidence, {"status": "archived", "baseline": old_sha, "candidate": new_sha})
        except BaseException as error:
            append_receipt(evidence, {"status": "failed", "stage": stage,
                                      "type": type(error).__name__, "message": str(error)})
            raise
        return launch_archived(base, old_sha, new_sha, args.sanitize, tuple(args.journal or JOURNALS))


if __name__ == "__main__":
    raise SystemExit(main())
