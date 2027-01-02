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

OUTER="f629e62493d9c7b59518726e42e5b614b51fda5db59dcca68e45deeca3ec3dc3"
INNER="e93ae27b55917ee039df6185e06bc32c32781d6f3c611f2d85e01289fde44917"
ORIGINAL="94b439771af30cba91e4e0171f19ab5f5ce7a489"
PREFIX="run/deferred-review/four-file/workspace"


def pending_group(work, expected):
    split=work/"cognitive-prepared"
    manifest=load_manifest(split)
    cut=expected["applied"]
    with closing(projection_ro(split/"episodic.db")) as source, closing(projection_ro(split/"knowledge.db")) as target:
        source.execute("BEGIN")
        target.execute("BEGIN")
        group=read_group_tx(source,manifest.binding,cut)
        assert (group.first,group.last)==(cut+1,expected["head"])
        suffix=source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} "
                              "WHERE sequence>? ORDER BY sequence DESC",(cut,)).fetchall()
        assert [row[0] for row in suffix]==list(range(group.last,cut,-1))
        for (table,columns),keys in zip(TABLES.items(),KEYS,strict=True):
            key_indices=tuple(columns.index(k) for k in keys.split(","))
            def key(row):
                return tuple(row[i] for i in key_indices)
            query=f"SELECT {','.join(columns)} FROM {table}"
            projected_at_cut={key(row):row for row in source.execute(query)}
            for _,entity,_,before,after in suffix:
                if entity==table:
                    if after is not None:
                        value=validate_image(table,after)
                        assert projected_at_cut.pop(key(value))==value
                    if before is not None:
                        value=validate_image(table,before)
                        assert key(value) not in projected_at_cut
                        projected_at_cut[key(value)]=value
            assert projected_at_cut=={key(row):row for row in target.execute(query)},table
    return dict(first=group.first,last=group.last,digest=group.digest.hex(),
                events=[list(row[:3]) for row in reversed(suffix)])


def authenticate(raw, root):
    assert digest(raw)==OUTER
    with zipfile.ZipFile(raw) as z:
        assert z.testzip() is None and z.namelist()==["r2-individual-full.tar.xz"]
        archive_bytes=z.read(z.namelist()[0])
    assert hashlib.sha256(archive_bytes).hexdigest()==INNER
    with tarfile.open(fileobj=io.BytesIO(archive_bytes)) as archive:
        assert archive.extractfile("revision").read().decode().strip()==ORIGINAL
        members=[m for m in archive.getmembers() if m.name.startswith(PREFIX+"/")]
        assert members
        archive.extractall(root/"raw",members,filter="data")
        native_base=json.load(archive.extractfile("run/common-6/common.json"))["bootstrap"]["native_base"]
    entry=root/"raw"/PREFIX
    raw_inventory=inventory(entry)
    journal="cognitive-prepared/knowledge.db-journal"
    knowledge="cognitive-prepared/knowledge.db"
    assert (entry/journal).stat().st_size==29240
    recovered=root/"recovered"
    shutil.copytree(entry,recovered)
    assert inventory(recovered)==raw_inventory
    with closing(sqlite3.connect((recovered/knowledge).absolute().as_uri()+"?mode=rw",uri=True)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall()==[("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall()==[]
    assert not (recovered/journal).exists()
    assert inventory(entry)==raw_inventory
    state=boundary(recovered)
    assert state["counts"]==[(2,52),(56,6)] and state["checkpoint"]==[(1,61)]
    assert not any(state[key] for key in ("synthesis","audit","stage","verify","decisions"))
    project=state["projection"]
    assert (project["acknowledged"],project["applied"],project["head"])==(7590,7590,7592)
    native,generation=native_snapshot(recovered)
    assert len(native)==4230
    with closing(db_ro(recovered/"cognitive-workspace.db")) as db:
        retry=db.execute("SELECT version,receipt,prior_done,prior_deferred FROM ci_extended_retry_v1").fetchall()
        deferred=db.execute("SELECT version,receipt,native_id,revision FROM ci_extended_deferred_v1").fetchall()
    assert retry==[(55,54,52,1)] and deferred==[(18,17,native_base+17,1)]
    info=dict(state=state,raw_inventory=raw_inventory,recovered_inventory=inventory(recovered),
              original_generation=generation.hex(),native_base=native_base,original_source=ORIGINAL,raw_archive_sha256=OUTER,
              retry=retry,deferred=deferred,pending=pending_group(recovered,project))
    assert set(raw_inventory)^set(info["recovered_inventory"])=={journal}
    assert all(raw_inventory[k]==v for k,v in info["recovered_inventory"].items() if k!=knowledge and not k.endswith("-shm"))
    return recovered,info


if __name__=="__main__":
    donor,root=(Path(p).resolve() for p in sys.argv[1:])
    _,result=authenticate(donor,root)
    (root/"authenticated-input.json").write_text(encode(result)+"\n")
    print(encode({k:v for k,v in result.items() if not k.endswith("inventory")}))
