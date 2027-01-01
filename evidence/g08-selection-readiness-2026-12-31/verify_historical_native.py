"""Reopen the real native deferred diagnostic and verify its exact stopping cut."""
from collections import Counter
from contextlib import closing
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode, inspect
from historical_deferred import protected
from native_predecision import read_native_base
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import verified_choices
from summarize_refresh import payloads, read_events
from verify_refresh_archive import extract, projection_suffix

raw, donor, out = (Path(arg).resolve() for arg in sys.argv[1:4])
assert digest(raw) == sys.argv[4]
original, before = inspect(out / "input", donor, "deferred",
                           "e65943843b926eb33d4e1f57059bcea180e643ab0a7d1c1c8c08301a9d254253")
metadata = {key: before.pop(key) for key in ("inner_sha256", "native_revision")}
assert before["projection"]["head"] == 17252
assert before["stage"][0][1:] == (79, "") and not before["verify"]
with zipfile.ZipFile(raw) as archive:
    assert archive.testzip() is None
    native = extract(archive, "native/", out / "stopped")
    producer_clock = json.loads(archive.read("refresh-readback.json"))
work = native / "workspace"
after = boundary(work)
result = json.loads((native / "result.json").read_text())
assert result["before"] == json.loads(encode(before))
assert result["after"] == json.loads(encode(after))
assert result["exit_status"] == 0 and native_snapshot(original) == native_snapshot(work)
assert before["audit"] == after["audit"] and before["counts"] == after["counts"]
assert before["synthesis"] == after["synthesis"]
(manifest_id, position, seal), = after["stage"]
assert (manifest_id, before["stage"][0][0]) == ("EB57F41C48E735986D3FC6EFE87180735285E578E34E95563F5D5EE1CA62AA5F",) * 2
assert position in (79, 80)
assert seal == ("" if position == 79 else "8F35938FD8398F97DAB9670CA44EA9B3904B057D6466D8D1FDF990C49995EF8F")
query = "SELECT * FROM ci_extended_frame_v1 WHERE position <= 79 ORDER BY manifest,position"
with closing(db_ro(original / "cognitive-workspace.db")) as a, closing(db_ro(work / "cognitive-workspace.db")) as b:
    assert a.execute(query).fetchall() == b.execute(query).fetchall()
    (candidate,), = b.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
records = json.loads((native / "model-transcript.json").read_text())["records"]
assert len(records) == result["requests"]
choices = list(verified_choices(records, candidate, read_native_base(donor), defer=True))
if not after["decisions"]:
    assert protected(original) == protected(work)
else:
    from verify_refresh_archive import hash_fields
    import struct

    [(receipt, status, operation)] = after["decisions"]
    assert (receipt, status) == (135, 1) and after["checkpoint"] == [(1, 136)]
    assert len(choices) == 1
    record, request, stage, answer = choices[0]
    assert answer["knowledge"]["kind"] == "adopt_extended" and answer["knowledge"]["seal"] == seal.lower()
    with closing(db_ro(work / "cognitive-workspace.db")) as db:
        (token, sealed, note), = db.execute("SELECT workspace,seal,note FROM ci_extended_decision_v1").fetchall()
        assert (sealed.hex(), note) == (seal.lower(), answer["note"])
        slots = db.execute("SELECT slot,generation,native_id,observation,revision,digest FROM ci_concept_reasoning_source WHERE receipt=? ORDER BY slot",
                           (receipt,)).fetchall()
        wire = []
        for i, (slot, generation, event, observation, revision, content) in enumerate(slots, 1):
            assert slot == i and observation >= revision > 0
            assert [(s["native_event"], s["source_revision"]) for s in request["utterances"] if s["slot"] == i] == [(event, revision)]
            wire.append(generation + struct.pack(">QQQQQQ", 2, event, observation, revision, 1, 1) + content)
        assert hash_fields(b"R2CI-extended-adopt-v1", token, receipt, 136, sealed, note.encode(), len(wire), *wire).hex() == operation.lower()
trace = read_events(native / "native.log")
assert producer_clock == json.loads(json.dumps(trace))
assert trace["slice_count"] == result["slices"] and trace["requested_pause_ms"] == result["requested_pause_ms"]
lines = (native / "native.log").read_text(errors="replace").splitlines()
assert not any(x in line for x in ("ERROR: AddressSanitizer", "runtime error:", "LeakSanitizer") for line in lines)
build = payloads(lines, "G08_REASON_BUILD")
suffix = projection_suffix(work, before["projection"], after["projection"])
with closing(db_ro(work / "cognitive-prepared/knowledge.db")) as db:
    destination = {name: db.execute(f"SELECT count(*) FROM {name} WHERE manifest=?", (bytes.fromhex(manifest_id),)).fetchone()[0]
                   for name in ("ci_extended_result_v1", "ci_extended_delivery_proof_v1", "ci_extended_delivery_source_v1")}
    assert not destination["ci_extended_result_v1"] and not destination["ci_extended_delivery_proof_v1"]
report = dict(metadata=metadata, result=result, trace=trace, build_tuples=[list(row) for row in build],
              projection_suffix=suffix, model_transport_records=len(records), original_oracle_responses=len(choices),
              destination=destination)
(out / "independent-native-deferred-readback.json").write_text(encode(report) + "\n")
print(encode(dict(after=result["after"], refresh_advances=trace["advances"], build_rows=len(build),
                  projection_suffix=suffix, endpoints=result["end_reason"], destination=destination)))
