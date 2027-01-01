"""Run matched native predecision owner sequences with independent row readback."""
from collections import Counter
from contextlib import closing
import hashlib
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess

from r2_cognitive_prepared_cut_verification import audit_cut
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role, MANIFEST
from r2_cognitive_prepared_classification_runtime import clone

HERE = Path.cwd()
ARTIFACTS = HERE / "measurement"
ARTIFACTS.mkdir()

def save(path, value):
    path.write_text(json.dumps(value, sort_keys=True, indent=2) + "\n")

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def rows(db, table):
    return [list(r) for r in db.execute(f'SELECT * FROM "{table}" ORDER BY rowid')]

def payload(values):
    return json.dumps(values, separators=(",", ":"), default=bytes.hex).encode()

def make_seed():
    seed = HERE / "original-predecision"
    seed.mkdir()
    subprocess.run([HERE/"cognitive_extended_semantic_runtime", "--seed-compatibility", seed, "5"],
                   check=True, capture_output=True)
    return seed

def make_template(seed, journal):
    root = HERE / ("template-" + journal)
    root.mkdir()
    split = root/"split"
    native = root/"native"
    native.mkdir()
    manifest = enroll_index(split, assemble_index(seed/"index", split))
    for name, path in (("work", root/"work.db"), ("queue", root/"queue.db"), ("native.db", native/"native.db")):
        clone(seed/name, path)
    (native/".r2-cognitive-set-v1").write_bytes(b"R2CISET1" + b"".join(manifest.identity()[:4]))
    for path in (root/"work.db", root/"queue.db", split/"episodic.db", split/"knowledge.db"):
        with closing(sqlite3.connect(path)) as db:
            assert db.execute(f"PRAGMA journal_mode={journal}").fetchone()[0].upper() == journal
    return root

def inventory(root):
    return {str(p.relative_to(root)):digest(p) for p in sorted(root.rglob("*")) if p.is_file()}

def sample(work):
    reasons = rows(work, "ci_concept_reasoning")
    checkpoints = work.execute("SELECT * FROM ci_concept_checkpoint ORDER BY thread,version").fetchall()
    assess = work.execute("SELECT * FROM ci_extended_assessment ORDER BY thread,start_version,ordinal").fetchall()
    synthesis = work.execute("SELECT * FROM ci_extended_synthesis ORDER BY thread,start_version,through_count").fetchall()
    assert len(assess) == 53 and len(synthesis) == 27
    assert work.execute("SELECT count(*) FROM ci_extended_decision_v1").fetchone() == (0,)
    return hashlib.sha256(payload([reasons,checkpoints,assess,synthesis])).hexdigest()

def analyze(units, trace):
    timings = {}
    if not trace:
        return timings
    scopes = []
    for line in trace.splitlines():
        _, name, depth, _, _, _, at, wall, cpu, child_wall, child_cpu = line.split()
        depth, at, wall, cpu, child_wall, child_cpu = map(int,(depth,at,wall,cpu,child_wall,child_cpu))
        assert wall >= child_wall and cpu >= child_cpu
        scopes.append((name,depth,at,wall,cpu,child_wall,child_cpu))
        if depth:
            continue
        if name != "r2_ci_prepared_extended_build_step":
            raise ValueError(name)
        phase = units[analyze.index][1]
        analyze.index += 1
        cpu_total = wall_total = 0
        for leaf, _, _, elapsed, thread, nested_elapsed, nested_cpu in scopes:
            counter = timings.setdefault(str(phase), {}).setdefault(leaf, Counter())
            counter.update(calls=1, exclusive_cpu_ns=thread-nested_cpu,
                           exclusive_wall_ns=elapsed-nested_elapsed, inclusive_cpu_ns=thread,
                           inclusive_wall_ns=elapsed)
            cpu_total += thread-nested_cpu
            wall_total += elapsed-nested_elapsed
        assert (cpu_total,wall_total) == (cpu,wall)
        scopes.clear()
    assert not scopes and analyze.index == len(units)
    return timings

def run(template, label, mode):
    trial = ARTIFACTS/label
    trial.mkdir()
    root = trial/"workspace"
    expected = inventory(template)
    shutil.copytree(template, root)
    assert inventory(root) == expected
    split = root/"split"
    work_path = root/"work.db"
    with closing(sqlite3.connect(work_path)) as work:
        quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
        thread, version = work.execute("SELECT thread,max(version) FROM ci_concept_checkpoint GROUP BY thread").fetchone()
        initial = sample(work)
        for table in ("ci_extended_audit_cursor","ci_extended_manifest_v1","ci_extended_verify_v1"):
            assert work.execute(f"SELECT count(*) FROM {table}").fetchone() == (0,)
    cmd = [HERE/("warm-"+mode), split/MANIFEST, root/"native", work_path, root/"queue.db",
           split/"episodic.db", split/"knowledge.db", "sequence", *map(str,(thread,version,*quota))]
    try:
        with (trial/"owner-units.txt").open("w") as out, (trial/"owner-scopes.txt").open("w") as err:
            completed = subprocess.run(cmd, stdout=out, stderr=err, timeout=30)
    finally:
        save(trial/"input.json", expected)
    assert completed.returncode == 0
    trace = (trial/"owner-scopes.txt").read_text()
    assert bool(trace) == (mode == "profiled")
    units = [tuple(map(int, r[:4])) + tuple(r[4:]) for line in (trial/"owner-units.txt").read_text().splitlines()
             if (r := line.split(":"))]
    assert [row[0] for row in units] == list(range(1,245))
    assert [row[1] for row in units] == [1]*80 + [2]*161 + [3]*3
    assert all(row[4:]==("0"*64,"0"*64) for row in units[:-3])
    assert units[-1][4:] == units[-2][4:] == units[-3][4:]
    with (closing(sqlite3.connect(work_path)) as work, closing(open_role(split,"episodic")) as source,
          closing(open_role(split,"knowledge")) as knowledge):
        assert sample(work) == initial
        assert work.execute("SELECT visited,assessed,through_count FROM ci_extended_audit_cursor").fetchall() == [(53,53,53)]
        manifest, seal = (bytes.fromhex(x) for x in units[-1][4:])
        assert work.execute("SELECT id,position,seal FROM ci_extended_manifest_v1").fetchall() == [(manifest,80,seal)]
        assert work.execute("SELECT position,verified FROM ci_extended_verify_v1").fetchall() == [(80,1)]
        frames = work.execute("SELECT * FROM ci_extended_frame_v1 ORDER BY position").fetchall()
        assert [f[1] for f in frames] == list(range(1,81))
        assert knowledge.execute("SELECT count(*) FROM ci_extended_result_v1").fetchone() == (0,)
        identity = load_manifest(split).identity()
        source.execute("BEGIN")
        knowledge.execute("BEGIN")
        audit_cut(source,knowledge,*identity[-2:],identity)
        for db in (work,source,knowledge):
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        source.rollback()
        knowledge.rollback()
    for name, old in expected.items():
        if name.split("/")[0] in ("native","split") or name == "queue.db":
            if not name.endswith(("-shm","-wal")):
                assert digest(root/name) == old, name
    analyze.index = 0
    totals = {
        "owner_calls": len(units), "durable_audit_units": 80, "durable_stage_units": 161,
        "read_only_offer_checks": 3, "protected_rows": initial, "frames": hashlib.sha256(payload(frames)).hexdigest(),
        "manifest": manifest.hex(), "seal": seal.hex(), "cpu_ns": sum(row[3] for row in units),
        "elapsed_ns": sum(row[2] for row in units), "exclusive_profiles": analyze(units,trace),
    }
    save(trial/"readback.json",totals)
    return totals

def main():
    seed = make_seed()
    matrix = {}
    for journal in ("DELETE","WAL"):
        template = make_template(seed,journal)
        arms = []
        for order,mode in enumerate(("baseline","profiled","profiled","baseline"),1):
            arms.append(run(template,f"{journal}-{order}-{mode}",mode))
        for key in ("protected_rows","frames","manifest","seal"):
            assert len({row[key] for row in arms}) == 1
        matrix[journal] = arms
    save(ARTIFACTS/"matrix.json",matrix)

if __name__=="__main__":
    main()
