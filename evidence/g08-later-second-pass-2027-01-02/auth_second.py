"""Authenticate the original deferred partial cut and recover only a verified disposable copy."""
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import shutil
import sqlite3
import sys
import tarfile
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode, inventory
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_layout_fixture import load_manifest, read_group_tx
from r2_cognitive_prepared_cut_verification import E, TABLES, KEYS, validate_image

OUTER="3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a"
INNER="aff79ac893c83559d35c6ca3efddd457f2900194991f9f2122d087e44d58cd6c"
ORIGINAL="46eae71a4760a7daeb4e247af809fb5140ec6532"
PREFIX="matched/run/deferred-review/four-file/workspace"


def authenticate(raw, root):
    assert digest(raw)==OUTER
    with zipfile.ZipFile(raw) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        archive_bytes=z.read(z.namelist()[0])
    assert hashlib.sha256(archive_bytes).hexdigest()==INNER
    with tarfile.open(fileobj=io.BytesIO(archive_bytes)) as archive:
        assert archive.extractfile("revision").read().decode().strip()==ORIGINAL
        members=[m for m in archive.getmembers() if m.name.startswith(PREFIX+"/")]
        assert members
        archive.extractall(root/"raw",members,filter="data")
        native_base=json.load(archive.extractfile("matched/run/common-6/common.json"))["bootstrap"]["native_base"]
    entry=root/"raw"/PREFIX
    raw_inventory=inventory(entry)
    assert not (entry/"cognitive-prepared/knowledge.db-journal").exists()
    recovered=root/"recovered"
    shutil.copytree(entry,recovered)
    assert inventory(recovered)==raw_inventory
    state=boundary(recovered)
    assert state["counts"]==[(2,52),(56,46)] and state["checkpoint"]==[(1,101)]
    assert not any(state[key] for key in ("synthesis","audit","stage","verify","decisions"))
    project=state["projection"]
    assert (project["acknowledged"],project["applied"],project["head"])==(9646,9646,9646)
    assert project["current_rows_verified"]
    assert native_base==18
    native,generation=native_snapshot(recovered)
    assert len(native)==4230
    with closing(db_ro(recovered/"cognitive-workspace.db")) as db:
        retry=db.execute("SELECT version,receipt,prior_done,prior_deferred FROM ci_extended_retry_v1").fetchall()
        deferred=db.execute("SELECT version,receipt,native_id,revision FROM ci_extended_deferred_v1").fetchall()
    assert retry==[(55,54,52,1)] and deferred==[(18,17,native_base+17,1)]
    info=dict(state=state,raw_inventory=raw_inventory,recovered_inventory=inventory(recovered),
              original_generation=generation.hex(),native_base=native_base,original_source=ORIGINAL,raw_archive_sha256=OUTER,
              retry=retry,deferred=deferred)
    assert inventory(entry)==raw_inventory
    assert {k:v for k,v in raw_inventory.items() if not k.endswith("-shm")} == {k:v for k,v in info["recovered_inventory"].items() if not k.endswith("-shm")}
    return recovered,info


if __name__=="__main__":
    donor,root=(Path(p).resolve() for p in sys.argv[1:])
    _,result=authenticate(donor,root)
    (root/"authenticated-input.json").write_text(encode(result)+"\n")
    print(encode({k:v for k,v in result.items() if not k.endswith("inventory")}))
