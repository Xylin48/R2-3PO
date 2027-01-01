"""Reopen original and output databases and reconcile preserved owner traces."""
from contextlib import closing
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode, inspect, inventory
from historical_deferred import protected
from r2_cognitive_compatibility import native_snapshot
from summarize_refresh import read_events
from verify_refresh_archive import compare_rows, extract, projection_suffix


def verify_restart(path, original, report):
    assert digest(path) == "575b963fb7dc0fc55f434af144ee239fa2d92ad05ec92edb68558f520705235b"
    assert digest(original) == "1ed90c74c338648fab32970e818e4c1b86bdc57a5b81916a092e9348120be40f"
    with zipfile.ZipFile(original) as archive:
        assert archive.testzip() is None
        initial = extract(archive, "native/workspace/", report / "restart-input")
    with zipfile.ZipFile(path) as archive:
        assert archive.testzip() is None
        input_state = boundary(initial)
        results = {}
        for label in ("interrupt", "restart"):
            arm = extract(archive, f"{label}/evidence/native/", report / "restart-check")
            result = json.loads((arm / "result.json").read_text())
            work = arm / "workspace"
            final = boundary(work)
            assert result["before"] == json.loads(encode(input_state))
            assert result["after"] == json.loads(encode(final))
            assert final["projection"]["current_rows_verified"]
            compare_rows(initial, work)
            trace = read_events(arm / "native.log")
            assert trace["slice_count"] == result["slices"]
            suffix = projection_suffix(work, input_state["projection"], final["projection"])
            if label == "interrupt":
                assert final["verify"] == [(73, 0)]
                assert not final["decisions"] and result["requests"] == 0
                assert trace["advances"] == trace["refresh"][-1][4] == 19
                assert not trace["first_ready_ns"]
            else:
                assert final["verify"] == [(80, 1)]
                assert trace["refresh"][0][3] == 0
                assert trace["advances"] == trace["refresh"][-1][5] == 34
            assert result["exit_status"] == 0
            input_state = final
            results[label] = dict(result=result, trace=trace, projection_suffix=suffix)
    return results


def verify_detached(path, original, report):
    assert digest(path) == "cbd9dcd29926a86b57dba83d9159b43c2778639b3854cbaebf72cac9a064dd77"
    initial, start = inspect(report / "deferred-input", original, "deferred",
                             "e65943843b926eb33d4e1f57059bcea180e643ab0a7d1c1c8c08301a9d254253")
    assert start["stage"][0][1:] == (79, "") and not start["verify"]
    projection = start["projection"]
    content = protected(initial)
    corpus = native_snapshot(initial)
    states = []
    with closing(db_ro(initial / "cognitive-workspace.db")) as db:
        frame_query = "SELECT * FROM ci_extended_frame_v1 WHERE position <= 79 ORDER BY manifest,position"
        frames = db.execute(frame_query).fetchall()
    with zipfile.ZipFile(path) as archive:
        report_input = json.loads(archive.read("authenticated-input.json"))
        assert report_input["boundary"] == json.loads(encode(start))
        assert report_input["files"] == inventory(initial)
        assert report_input["protected"] == content
        assert archive.testzip() is None
        for label in ("historical", "current-1", "profiled-1", "profiled-2", "current-2"):
            arm = extract(archive, f"{label}/", report / "deferred-check")
            work = arm / "workspace"
            result = json.loads((arm / "result.json").read_text())
            stop = boundary(work)
            assert stop["verify"] == [(80, 1)] and not stop["decisions"]
            assert stop["projection"] == projection and native_snapshot(work) == corpus
            assert stop["stage"] == [("EB57F41C48E735986D3FC6EFE87180735285E578E34E95563F5D5EE1CA62AA5F",
                                      80, "8F35938FD8398F97DAB9670CA44EA9B3904B057D6466D8D1FDF990C49995EF8F")]
            with closing(db_ro(work / "cognitive-workspace.db")) as db:
                assert db.execute(frame_query).fetchall() == frames
            assert content == protected(work) == result["protected_sha256"]
            assert result["after"] == json.loads(encode(stop)) and result["exit"] == 0
            lines = [line.split(":") for line in (arm / "owner-units.txt").read_text().splitlines()]
            assert [int(row[1]) for row in lines] == result["units"] == [2] * 81 + [3] * 3
            assert sum(int(row[2]) for row in lines) == result["elapsed_ns"]
            assert sum(int(row[3]) for row in lines) == result["thread_cpu_ns"]
            states.append(result)
    return states


if __name__ == "__main__":
    restart, detached, frame73, frame79, output = (Path(p).resolve() for p in sys.argv[1:])
    readback = dict(full_review_interruption=verify_restart(restart, frame73, output),
                    historical_deferred_detached=verify_detached(detached, frame79, output))
    (output / "independent-restart-deferred-readback.json").write_text(encode(readback) + "\n")
