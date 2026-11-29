#!/usr/bin/env python3
"""Read-only inventory of R2's named sound assets; never opens audio payloads."""
from __future__ import annotations

import argparse
import os
import shutil
import sys
from pathlib import Path

STATE_TOKENS = {
    "curious", "curiosity", "happy", "happiness", "joy", "cheerful",
    "pleased", "confused", "confusion", "uncertain", "puzzled", "alert",
    "attention", "warning", "alarm", "sad", "sadness", "disappointed",
    "sleepy", "tired", "exhausted", "drowsy", "hungry", "hunger",
    "excited", "excitement", "enthusiastic", "thinking", "think",
    "processing", "pondering", "greeting", "greet", "hello", "welcome",
    "acknowledge", "acknowledgement", "confirm", "affirmative", "yes",
    "neutral", "default", "idle", "normal", "generic", "calm", "playful",
    "worried", "surprised", "content", "frustrated", "sleep", "resting",
}
GENERIC = {"default", "generic", "normal", "idle", "neutral"}
BEEP = {"beep", "beeps", "boop", "boops", "bleep", "bleeps"}
WHISTLE = {"whistle", "whistles", "whistling"}
STATES_TO_REPORT = ("curious", "happy", "confused", "alert", "sleepy",
                    "hungry", "excited", "thinking", "greeting")


# Linux NAME_MAX matches R2Sounds.c's compile-time filename bounds.
NAME_MAX = 255
MAX_FILENAME_TOKENS = (NAME_MAX + 1) // 2


def tokens(filename: str) -> set[str]:
    word = bytearray()
    result: set[str] = set()
    count = 0
    # Match the runtime's byte-oriented C-locale tokenization. Reject rather
    # than truncate any word or token sequence beyond the runtime's capacity.
    for byte in os.fsencode(filename) + b"\x00":
        if 48 <= byte <= 57 or 65 <= byte <= 90 or 97 <= byte <= 122:
            if len(word) >= NAME_MAX:
                return set()
            word.append(byte + 32 if 65 <= byte <= 90 else byte)
        else:
            if word:
                if count >= MAX_FILENAME_TOKENS:
                    return set()
                result.add(word.decode("ascii"))
                word.clear()
                count += 1
            if byte == 0:
                break
    return result


def state_labels(words: set[str], kind: str) -> set[str]:
    """Match filename_score's explicit state-label classification."""
    kinds = BEEP if kind == "beep" else WHISTLE
    return {word for word in words - kinds - GENERIC - {"r2", "mp3"}
            if any(char.isascii() and char.isalpha() for char in word)}


def audit_root(root: Path) -> int:
    if not root.is_dir() or not os.access(root, os.R_OK | os.X_OK):
        print(f"ERROR: sound directory is missing or unreadable: {root}")
        return 2
    try:
        files = sorted((p for p in root.iterdir()
                        if p.suffix.lower() == ".mp3" and p.is_file()
                        and os.access(p, os.R_OK)),
                       key=lambda p: p.name.casefold())
    except OSError as exc:
        print(f"ERROR: cannot list sound directory {root}: {exc}")
        return 2

    print(f"R2 sound asset inventory: {root}")
    print(f"Readable regular MP3 files: {len(files)}")
    by_kind: dict[str, list[tuple[Path, set[str]]]] = {"beep": [], "whistle": []}
    for path in files:
        words = tokens(path.name)
        if words & BEEP:
            by_kind["beep"].append((path, words))
        if words & WHISTLE:
            by_kind["whistle"].append((path, words))
    for kind, entries in by_kind.items():
        print(f"{kind.title()} candidates: {len(entries)}")
        for path, words in entries:
            states = sorted(state_labels(words, kind) | (words & GENERIC))
            labels = ", ".join(states) if states else "unlabelled fallback"
            print(f"  {path.name} [{labels}]")
        if not entries:
            print(f"  WARNING: no filename-token match for {kind}")

    aliases = {
        "curious": {"curious", "curiosity"},
        "happy": {"happy", "happiness", "joy", "cheerful", "pleased"},
        "confused": {"confused", "confusion", "uncertain", "puzzled"},
        "alert": {"alert", "attention", "warning", "alarm"},
        "sleepy": {"sleepy", "tired", "exhausted", "drowsy"},
        "hungry": {"hungry", "hunger"},
        "excited": {"excited", "excitement", "enthusiastic"},
        "thinking": {"thinking", "think", "processing", "pondering"},
        "greeting": {"greeting", "greet", "hello", "welcome", "acknowledge", "acknowledgement"},
    }
    for state in STATES_TO_REPORT:
        exact: list[str] = []
        fallback: list[str] = []
        unlabelled: list[str] = []
        for kind, entries in by_kind.items():
            if any(words & aliases[state] for _, words in entries):
                exact.append(kind)
            elif any((words & GENERIC) and
                     not state_labels(words, kind)
                     for _, words in entries):
                # A generic token cannot turn a state-labeled clip into a
                # generic fallback for an unrelated state.
                fallback.append(kind)
            elif any(not state_labels(words, kind) and not (words & GENERIC)
                     for _, words in entries):
                # Only a genuinely unlabelled kind-specific clip is eligible.
                # Unknown custom state names are explicit labels at runtime.
                unlabelled.append(kind)
        detail = []
        if exact:
            detail.append("exact=" + ", ".join(exact))
        if fallback:
            detail.append("generic fallback=" + ", ".join(fallback))
        if unlabelled:
            detail.append("unlabelled fallback=" + ", ".join(unlabelled))
        print(f"State {state}: {'; '.join(detail) if detail else 'no named match'}")

    players = [name for name in ("mpg123", "ffplay", "mpv") if shutil.which(name)]
    print("Available players: " + (", ".join(players) if players else "none found"))
    print("Note: inventory does not decode MP3s or confirm speaker output.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True,
                        help="R2 FX directory (inspected read-only)")
    return audit_root(parser.parse_args().root)


if __name__ == "__main__":
    sys.exit(main())
