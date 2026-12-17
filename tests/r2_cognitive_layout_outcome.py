"""Exact common operation evidence across detached physical layouts.

The C owners validate their own publication/replay proofs. Here we compare
the original decision, full canonical source/destination frames and result,
and exact evidence revisions/digests. Observation ordinals and derived
proof chains are retained separately: they describe an execution history,
not a different native source or accepted decision.
"""
from contextlib import closing
import hashlib
import json
import os
import shutil
import sqlite3
import stat
import struct

STAGES = ("ci_extended_manifest_v1", "ci_extended_frame_v1", "ci_extended_verify_v1")


def native_input_receipt(path, journal, previous=None, *, allow_read_sidecars=False):
    """Verify the private native payload without opening SQLite.

    A stopped WAL-mode read-only connection can create an empty WAL and
    nonempty SHM. Neither contains new committed payload pages. Preserve
    the original main file identity and bytes; reject a nonempty WAL,
    rollback journal, aliased/symlinked file or unexpected sidecar mode.
    The caller owns the stopped disposable fixture, not a live store.
    None is permitted only when first sealing a stopped original seed;
    its exact header selects the journal mode for subsequent readback.
    A continuation baseline taken after read-only verification may opt in
    to the same empty-WAL/SHM allowance. Original seed sealing and cloning
    remain strict unless that explicit option is supplied.
    """
    if journal not in (None, "DELETE", "WAL") or (journal is None and previous is not None):
        raise ValueError("unknown native input journal mode")

    def file_info(file):
        info = file.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise ValueError("invalid native input file: " + file.name)
        return info

    info = file_info(path)
    with path.open("rb") as stream:
        header = stream.read(100)
        mode = {b"\x01\x01": "DELETE", b"\x02\x02": "WAL"}.get(header[18:20])
        if (len(header) != 100 or header[:16] != b"SQLite format 3\0" or
                mode is None or (journal is not None and mode != journal)):
            raise ValueError("native input is not the requested SQLite journal mode")
        journal = mode
        stream.seek(0)
        seal = hashlib.file_digest(stream, "sha256").hexdigest()
    main = {"identity": [info.st_dev, info.st_ino], "bytes": info.st_size, "sha256": seal}
    if previous is not None and (previous["journal"] != journal or previous["main"] != main):
        raise ValueError("original native fixture identity or bytes changed")
    sidecars = {}
    for suffix in ("-wal", "-shm", "-journal"):
        file = path.with_name(path.name + suffix)
        try:
            sidecar = file_info(file)
        except FileNotFoundError:
            continue
        if (previous is None and not allow_read_sidecars) or journal != "WAL" or suffix == "-journal" or (
                suffix == "-wal" and sidecar.st_size != 0):
            raise ValueError("unexpected native input sidecar: " + file.name)
        sidecars[suffix] = sidecar.st_size
    if "-shm" in sidecars and "-wal" not in sidecars:
        raise ValueError("native input SHM lacks its WAL")
    current = file_info(path)
    if (current.st_dev, current.st_ino, current.st_size, current.st_mtime_ns) != (
            info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns):
        raise ValueError("native input changed during readback")
    return {"journal": journal, "main": main, "sidecars": sidecars}


def copy_native_input(source, target, sealed, *, allow_read_sidecars=False):
    """Clone the exact stopped native file, not an independently re-backed image.

    The caller owns both private directories and has stopped all writers.
    No source SQLite connection is opened and no target path is overwritten.
    A sidecar on the original native seed invalidates this precondition.
    An explicitly requested stopped continuation fork may retain only the
    empty WAL/read SHM verified by native_input_receipt; copy main bytes only.
    """
    journal = sealed["journal"]
    before = native_input_receipt(source, journal, sealed)
    if before["sidecars"] and not allow_read_sidecars:
        raise ValueError("original native seed is not sidecar-free")
    for suffix in ("", "-wal", "-shm", "-journal"):
        if os.path.lexists(target.with_name(target.name + suffix)):
            raise FileExistsError("native clone path already exists")
    with source.open("rb") as incoming:
        fd = os.open(target, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
        with os.fdopen(fd, "wb") as outgoing:
            shutil.copyfileobj(incoming, outgoing, 1024 * 1024)
    copied = native_input_receipt(target, journal)
    if (copied["main"]["identity"] == before["main"]["identity"] or
            any(copied["main"][key] != before["main"][key] for key in ("bytes", "sha256"))):
        raise ValueError("native clone differs from stopped original seed")
    if native_input_receipt(source, journal, sealed) != before:
        raise ValueError("original native seed changed during cloning")
    return copied


def typed(value):
    if value is None:
        return ["null", None]
    if type(value) is bytes:
        return ["blob", value.hex()]
    if type(value) is str:
        return ["text", value]
    if type(value) is int:
        return ["integer", value]
    if type(value) is float:
        return ["real", value.hex()]
    raise ValueError("unsupported SQLite value")


def digest(rows):
    payload = json.dumps([[typed(cell) for cell in row] for row in rows],
                         ensure_ascii=True, separators=(",", ":")).encode("ascii")
    return {"rows": len(rows), "sha256": hashlib.sha256(payload).hexdigest()}


def ro(path):
    return sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)


def stage(db, prefix):
    if prefix not in ("", "r2w_", "r2i_"):
        raise ValueError("invalid fixed role namespace")
    orders = ("id", "manifest,position", "manifest")
    return tuple(db.execute(f"SELECT * FROM main.{prefix}{name} ORDER BY {order}").fetchall()
                 for name, order in zip(STAGES, orders))


def decision(db):
    rows = db.execute("SELECT workspace,receipt,manifest,seal,note,operation,state "
                      "FROM main.ci_extended_decision_v1").fetchall()
    if len(rows) != 1:
        raise ValueError("exactly one retained operation required")
    row = rows[0]
    if (type(row[1]) is not int or row[1] <= 0 or type(row[4]) is not str or not row[4] or
            type(row[-1]) is not int or row[-1] not in (1, 2) or
            any(type(row[i]) is not bytes or len(row[i]) != size
                for i, size in ((0, 16), (2, 32), (3, 32), (5, 32)))):
        raise ValueError("invalid retained decision")
    return row


def original(path):
    with closing(ro(path)) as db:
        db.execute("BEGIN")
        d = decision(db)
        frames = stage(db, "")
        if d[-1] != 1:
            raise ValueError("original decision is not pending")
        validate_stage(frames, d)
        return d, frames


def stage_checksum(identity, position, cursor):
    # Match r2_ci_stage_checksum: the header and independent verifier
    # use the same encoding but bind to the manifest ID and seal respectively.
    domain = b"R2CI-stage-v1"
    return hashlib.sha256(
        struct.pack(">Q", len(domain)) + domain + struct.pack(">Q", len(identity)) + identity
        + struct.pack(">QQ", position, len(cursor)) + cursor
    ).digest()


def validate_stage(frames, d):
    headers, payloads, verified = frames
    if (len(headers) != 1 or len(verified) != 1 or
            headers[0][0] != d[2] or headers[0][5] != d[3] or
            type(headers[0][2]) is not int or headers[0][2] <= 0 or
            type(headers[0][3]) is not bytes or len(payloads) != headers[0][2] or
            headers[0][4] != stage_checksum(d[2], headers[0][2], headers[0][3]) or
            verified[0] != (d[2], headers[0][2], headers[0][3],
                            stage_checksum(d[3], headers[0][2], headers[0][3]), 1) or
            any(row[0] != d[2] or row[1] != i or type(row[1]) is not int or
                type(row[2]) is not int or row[2] not in (1, 2)
                for i, row in enumerate(payloads, 1))):
        raise ValueError("incomplete original independently verified stage")


def verify_initial(work, index, seed, boundary, *, combined=False):
    """Exclude unequal pre-transferred work from a matched timing trial."""
    d, original_stage = seed
    if boundary not in (1, 3):
        raise ValueError("unsupported matched-operation boundary")
    with closing(ro(work)) as w, closing(ro(index)) as i:
        w.execute("BEGIN")
        i.execute("BEGIN")
        if digest([decision(w)]) != digest([d]):
            raise ValueError("initial decision differs from original")
        source = stage(w, "r2w_" if combined else "")
        dest = stage(i, "r2i_" if combined else "")
        expected = tuple(digest(rows) for rows in original_stage)
        if tuple(digest(rows) for rows in source) != expected:
            raise ValueError("initial source stage differs from original")
        initial_dest = expected if boundary == 3 else tuple(digest([]) for _ in STAGES)
        if tuple(digest(rows) for rows in dest) != initial_dest:
            raise ValueError("initial destination transfer boundary differs")
        for table in ("ci_extended_result_v1", "ci_extended_delivery_source_v1",
                      "ci_extended_delivery_proof_v1"):
            if i.execute(f"SELECT count(*) FROM main.{table}").fetchone() != (0,):
                raise ValueError("initial destination has unexpected published evidence")
        return {"decision": digest([d]), "source_stage": list(expected),
                "destination_stage": list(initial_dest)}


def outcome(work, index, seed, *, combined=False):
    d, original_stage = seed
    with closing(ro(work)) as w, closing(ro(index)) as i:
        w.execute("BEGIN")
        i.execute("BEGIN")
        actual = decision(w)
        if digest([actual]) != digest([(*d[:-1], 2)]):
            raise ValueError("acknowledged decision differs from original")
        source = stage(w, "r2w_" if combined else "")
        dest = stage(i, "r2i_" if combined else "")
        expected = tuple(digest(rows) for rows in original_stage)
        if any(tuple(digest(rows) for rows in current) != expected for current in (source, dest)):
            raise ValueError("source or destination verified stage differs from original")
        result = i.execute("SELECT * FROM main.ci_extended_result_v1 ORDER BY id").fetchall()
        if len(result) != 1:
            raise ValueError("exactly one original result required")
        linked = i.execute("SELECT workspace,receipt,manifest,seal,note,operation "
                           "FROM main.ci_extended_result_v1").fetchall()
        if digest(linked) != digest([d[:-1]]):
            raise ValueError("published result names a different decision")
        observations = i.execute("SELECT manifest,position,observation,revision,digest "
                                 "FROM main.ci_extended_delivery_source_v1 ORDER BY manifest,position").fetchall()
        positions = [row[1] for row in original_stage[1] if row[2] == 1]
        if (not positions or [row[1] for row in observations] != positions or
                any(row[0] != d[2] or type(row[1]) is not int or type(row[2]) is not int or
                    type(row[3]) is not int or not 0 < row[3] <= row[2] or
                    type(row[4]) is not bytes or len(row[4]) != 32 for row in observations)):
            raise ValueError("published source observations do not cover the original frames")
        proof = i.execute("SELECT manifest,serial,sources,chain,proof "
                          "FROM main.ci_extended_delivery_proof_v1").fetchall()
        if (len(proof) != 1 or proof[0][0] != d[2] or type(proof[0][1]) is not int or
                proof[0][1] <= 0 or type(proof[0][2]) is not int or proof[0][2] != len(positions) or
                any(type(value) is not bytes or len(value) != 32 for value in proof[0][3:])):
            raise ValueError("published proof does not name the original source set")
        return {
            "semantic": {"decision": digest([actual]), "stage": list(expected),
                         "result": digest(result),
                         "source_revisions": digest([(m, p, r, h) for m, p, _, r, h in observations])},
            "execution_history": {"observations": digest(observations), "proof": digest(proof)},
            "source_count": len(positions),
        }
