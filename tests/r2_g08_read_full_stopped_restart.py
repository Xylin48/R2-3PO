import hashlib, io, json, sqlite3, tarfile, zipfile
from contextlib import closing
from pathlib import Path

from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import verified_choices
from r2_cognitive_layout_fixture import projection_receipt
from r2_cognitive_mixed_extended import extended_status, semantic_path

root = Path.cwd()
raw = root / "retain"
def extract(file, member):
    with zipfile.ZipFile(file) as zipped:
        assert zipped.testzip() is None and zipped.namelist() == [member]
        payload = zipped.read(member)
    return payload

def untar(payload, output):
    output.mkdir()
    with tarfile.open(fileobj=io.BytesIO(payload)) as archive:
        archive.extractall(output, filter="data")

def readonly(path):
    return sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)

original_tar = extract(root / "original.zip", "matched.tar.xz")
assert hashlib.sha256(original_tar).hexdigest() == "5bf8932d21113df33331e3ef48a0ce4b780884a9ad9346dfee99fd652e5b481e"
untar(original_tar, root / "archive")
assert (root / "archive/revision").read_text().strip() == "64adc3a056ea87445b81c02b06b4899c7a3501bf"
assert (root / "archive/exit-status").read_text().strip() == "1"
run = root / "archive/matched/run"
original = run / "full-review/four-file/workspace"
base = json.loads((run / "common-6/common.json").read_text())["bootstrap"]["native_base"]
before = native_snapshot(original)
assert len(before[0]) == 4230
scope = "four-file"
with closing(readonly(semantic_path(original, "workspace", scope))) as old:
    old_assess = set(old.execute("SELECT * FROM ci_extended_assessment"))
    old_frames = old.execute("SELECT * FROM ci_extended_frame_v1 ORDER BY position").fetchall()
    assert len(old_frames) == 80
    assert old.execute("SELECT position, verified FROM ci_extended_verify_v1").fetchall() == [(77, 0)]
assert len(old_assess) == 53
receipt_rows = {}
for mode in ("leak",):
    out = root / mode
    restart_tar = extract(raw / "full-restart.zip", "replay.tgz")
    assert hashlib.sha256(restart_tar).hexdigest() == "2502946780f6a095f355aebcfe952cb4b2582e580e6e0db746e3f2b4ae95cb16"
    untar(restart_tar, out)
    trial = out / "continuation"
    ws = trial / "workspace"
    native = native_snapshot(ws)
    assert native == before
    with closing(readonly(semantic_path(ws, "workspace", scope))) as work:
        assertions = set(work.execute("SELECT * FROM ci_extended_assessment"))
        assert old_assess == assertions
        assert work.execute("SELECT * FROM ci_extended_frame_v1 ORDER BY position").fetchall() == old_frames
        assert work.execute("SELECT position, verified FROM ci_extended_verify_v1").fetchall() == [(80, 1)]
        synthesis = work.execute("SELECT count(*) FROM ci_extended_synthesis").fetchone()[0]
        decisions = work.execute("SELECT workspace,receipt,manifest,seal,operation,state FROM ci_extended_decision_v1").fetchall()
    status = extended_status(ws, scope, allow_unstarted=True)
    projection = projection_receipt(ws, require_current=True, verify_current_rows=True)
    assert projection["head"] == projection["acknowledged"] == projection["applied"] == 10186
    assert status == (2, 1, 53)
    proof = None
    if status == (2,1,53):
        assert len(assertions) == 53 and synthesis == 27 and len(decisions) == 1
        workspace_id, receipt, manifest, seal, operation, state = decisions[0]
        assert state == 2
        with closing(readonly(semantic_path(ws, "knowledge", scope))) as know:
            result, = know.execute("SELECT workspace,receipt,manifest,seal,operation FROM ci_extended_result_v1").fetchall()
            assert result == (workspace_id, receipt, manifest, seal, operation)
            fk = {row[2] for row in know.execute("PRAGMA foreign_key_list(ci_extended_delivery_source_v1)")}
            frame_table, = fk
            assert frame_table in ("ci_extended_frame_v1", "r2i_ci_extended_frame_v1")
            assert know.execute(f"SELECT * FROM {frame_table} WHERE manifest=? ORDER BY position", (manifest,)).fetchall() == old_frames
            delivery = know.execute(
                "SELECT f.native_id,f.generation,f.owner,s.position,s.revision,s.digest "
                "FROM ci_extended_delivery_source_v1 s "
                f"JOIN {frame_table} f USING(manifest,position) "
                "WHERE s.manifest=? AND f.kind=1 ORDER BY s.position", (manifest,)).fetchall()
            assert len(delivery) == 53 and {x[0] for x in delivery} == set(range(base+1,base+54))
            for native_id,generation,owner,position,revision,digest in delivery:
                assert owner == 2 and generation == native[1]
                assert know.execute("SELECT revision,digest FROM ci_source_revision WHERE generation=? AND owner=? AND native_id=?",
                                   (generation,owner,native_id)).fetchall() == [(revision,digest)]
            (epoch, count, chain, sealed), = know.execute(
                "SELECT serial,sources,chain,proof FROM ci_extended_delivery_proof_v1 WHERE manifest=?", (manifest,)).fetchall()
            assert count == 53 and len(chain) == len(sealed) == 32
        proof = {"receipt":receipt,"manifest":manifest.hex(),"seal":seal.hex(),"sources":count,"delivery_epoch":epoch,
                 "source_first":base+1,"source_last":base+53}
    trace = json.loads((trial / "model-transcript.json").read_text())
    with closing(readonly(semantic_path(ws, "knowledge", scope))) as know:
        ((candidate,),) = know.execute("SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    verified = list(verified_choices(trace["records"], candidate, base, defer=False))
    (request, _, _, answer), = verified
    assert "knowledge" in answer and request["phase"] == "restart_process"
    checks = 0
    for path in sorted(ws.rglob("*.db")):
        with closing(readonly(path)) as owner:
            assert owner.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert owner.execute("PRAGMA foreign_key_check").fetchall() == []
            checks += 1
    checked = {"native_rows":len(native[0]),"old_assessments_preserved":len(old_assess),
               "assessment_count":len(assertions),"synthesis_count":synthesis,"status":list(status),
               "projection":projection,"integrity_and_fk_count":checks,"terminal_proof":proof, "frames_exact":len(old_frames),
               "adoption_request_elapsed_ns":request["request_elapsed_ns"]}
    receipt_rows[mode] = checked
    print(json.dumps({"mode":mode,**checked}))
(raw / "native-owners-independent.json").write_text(json.dumps(receipt_rows,indent=2)+"\n")

