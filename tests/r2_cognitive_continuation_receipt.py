"""Per-directory continuity receipts for stopped detached restoration trials.

A logical image does not identify the actual file. Independent live and
restored copies need equal semantic state, but each must keep its own file
identities and immutable native bytes through every continuation operation.
"""
import hashlib
from pathlib import Path

from r2_cognitive_layout_outcome import native_input_receipt
from r2_cognitive_native_installation_receipt import regular_identity
from r2_cognitive_table_image import require_journal


def continuation_receipt(root, roles, natives, markers, journal, previous=None):
    root = Path(root).absolute()
    roles, natives, markers = tuple(roles), tuple(natives), tuple(markers)
    names = (*roles, *natives, *markers)
    if (not roles or not natives or not markers or len(set(names)) != len(names) or
            not root.is_dir() or any(p.is_symlink() for p in (root, *root.parents)) or
            any(type(name) is not str or Path(name).is_absolute() or
                name != Path(name).as_posix() or any(part in (".", "..") for part in Path(name).parts)
                for name in names)):
        raise ValueError("invalid detached continuation inventory")
    paths = {name: root / name for name in names}
    if any(p.is_symlink() for path in paths.values() for p in (path, *path.parents)):
        raise ValueError("continuation requires regular detached paths")
    identities = {name: regular_identity(paths[name], nonempty=name not in markers) for name in names}
    if len({tuple(value) for value in identities.values()}) != len(names):
        raise ValueError("continuation paths share file identity")
    if previous is not None and (previous["journal"] != journal or
                                 previous["identities"] != identities or
                                 set(previous["native"]) != set(natives) or
                                 set(previous["markers"]) != set(markers)):
        raise ValueError("continuation file identity or inventory changed")
    # Reopening WAL read-only may leave an empty WAL and SHM. The native
    # seal rejects any payload-bearing sidecar or changed main file.
    require_journal(root, (*roles, *natives), journal)
    native = {name: native_input_receipt(paths[name], journal,
                                        None if previous is None else previous["native"][name],
                                        allow_read_sidecars=True) for name in natives}
    sealed_markers = {}
    for name in markers:
        with paths[name].open("rb") as stream:
            sealed_markers[name] = hashlib.file_digest(stream, "sha256").hexdigest()
    if previous is not None and sealed_markers != previous["markers"]:
        raise ValueError("continuation marker bytes changed")
    if {name: regular_identity(path, nonempty=name not in markers)
            for name, path in paths.items()} != identities:
        raise ValueError("continuation file identity changed during readback")
    return {"journal": journal, "identities": identities, "native": native,
            "markers": sealed_markers}
