"""Continue the independently reconciled original deferred operation in native owners."""
from contextlib import ExitStack
import json
from pathlib import Path
import sys

import delivery
from native_predecision import read_native_base


def sample(work):
    with ExitStack() as stack:
        ws = stack.enter_context(delivery.open_db(work / "cognitive-workspace.db"))
        dst = stack.enter_context(delivery.open_db(work / "cognitive-prepared/knowledge.db"))
        start = delivery.time.monotonic_ns()
        state, = ws.execute("SELECT state FROM ci_extended_decision_v1 WHERE receipt=135 AND operation=?",
                            (delivery.OP,)).fetchone()
        ws_visible = delivery.time.monotonic_ns()
        dst.execute("BEGIN")
        stage = dst.execute("SELECT position,seal FROM ci_extended_manifest_v1 WHERE id=?", (delivery.MID,)).fetchone()
        position, seal = stage if stage is not None else (0, None)
        verification = dst.execute("SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?",
                                   (delivery.MID,)).fetchone()
        observations, = dst.execute("SELECT count(*) FROM ci_extended_delivery_source_v1 WHERE manifest=?",
                                    (delivery.MID,)).fetchone()
        publication, = dst.execute("SELECT count(*) FROM ci_extended_result_v1 WHERE manifest=? AND operation=?",
                                   (delivery.MID, delivery.OP)).fetchone()
        return dict(start_ns=start, workspace_read_ns=ws_visible, knowledge_read_ns=delivery.time.monotonic_ns(),
                    state=state, position=position, sealed=seal == delivery.SEAL, verification=verification,
                    observed_sources=observations, publication=publication)


if __name__ == "__main__":
    independent, donor, control, profile, output = (Path(arg).resolve() for arg in sys.argv[1:])
    readback = json.loads((independent / "independent-native-deferred-readback.json").read_text())
    assert readback["result"]["end_reason"] == "verified-workspace-visible"
    original = independent / "stopped/native/workspace"
    result = readback["result"]["after"]
    assert result["projection"]["current_rows_verified"] and result["projection"]["head"] == 18109
    assert result["verify"] == [[80, 1]]
    (manifest, position, seal), = result["stage"]
    (receipt, state, operation), = result["decisions"]
    assert (receipt, state, position) == (135, 1, 80)
    assert operation.lower() == "b6ffd60d0dae8d4164f6cd93f8897db1cea27a1105b0ca307aec1467b9f5f884"
    delivery.MID, delivery.SEAL, delivery.OP = map(bytes.fromhex, (manifest, seal, operation))
    delivery.sample = sample
    native = delivery.native_snapshot(original)
    before = delivery.readback(original, native)
    inventory = delivery.inventory(original)
    delivery.save(output / "authenticated-entry.json", dict(readback=before, files=inventory))
    print(json.dumps(before, default=str), flush=True)
    # The producer stopped on workspace verification visibility. Preserve
    # any destination prefix committed before its orderly shutdown.
    assert before["boundary"]["state"] == 1
    assert not before["publication"] and not before["proof"]
    with delivery.open_db(original / "cognitive-workspace.db") as db:
        (candidate,), = db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
    base = read_native_base(donor)
    for kind, source in (("control", control), ("profiled", profile)):
        delivery.run(source, original, inventory, native, base, candidate, output / kind)
        assert delivery.inventory(original) == inventory
