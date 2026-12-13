"""Relocate only sealed fixture files into a new disposable core layout.

This is an executable-test adapter, not an installation or deployment tool.
The caller first uses the production detached restore and manifest verifier.
Native paths are kept separate from configured cognitive paths.
"""
import hashlib
from pathlib import Path
import shutil
import stat


NATIVE = tuple(f"r2_{name}.db" for name in ("memory", "reality", "fridge", "rewards", "addictions"))
COGNITIVE = tuple(f"Cognitive/{name}.db" for name in ("workspace", "queue", "index"))
REQUIRED = (*NATIVE, *COGNITIVE, ".r2-database-set-initialized", ".r2-cognitive-set-v1")
OPTIONAL = ("Devices/GameBoyAdvance/gameboy.db", "Devices/GameBoyAdvance/State/console_state.db")


def digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fixture_layout(detached: Path, workspace: Path, present) -> dict[str, str]:
    """Map exact established files; fail before writes for an invalid inventory."""
    names = tuple(present)
    if len(set(names)) != len(names) or not set(REQUIRED) <= set(names) <= set((*REQUIRED, *OPTIONAL)):
        raise ValueError("fixture requires a complete established native and cognitive snapshot")
    if workspace.exists() or workspace.is_symlink():
        raise FileExistsError("fixture workspace must be new")
    if detached.is_symlink() or not detached.is_dir() or detached.resolve() in workspace.resolve().parents:
        raise ValueError("fixture destination must be separate from detached source")
    mapping = {}
    for name in names:
        source = detached / name
        if any(path.is_symlink() for path in (source, *source.parents)):
            raise ValueError(f"symlink in fixture source: {name}")
        info = source.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise ValueError(f"invalid fixture source: {name}")
        if name in COGNITIVE:
            relative = "cognitive-" + source.name
        elif name in OPTIONAL:
            relative = name
        else:
            relative = "R2/" + name
        mapping[name] = relative
    before = {name: digest(detached / name) for name in names}
    workspace.mkdir(mode=0o700)
    try:
        for name, relative in mapping.items():
            target = workspace / relative
            target.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
            with (detached / name).open("rb") as source, target.open("xb") as destination:
                target.chmod(0o600)
                shutil.copyfileobj(source, destination)
            if digest(target) != before[name]:
                raise ValueError(f"relocated fixture bytes differ: {name}")
        if {name: digest(detached / name) for name in names} != before:
            raise ValueError("detached fixture changed during copy")
    except Exception:
        shutil.rmtree(workspace)
        raise
    return mapping
