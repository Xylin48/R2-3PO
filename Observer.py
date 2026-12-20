#!/usr/bin/env python3
"""Read-only desktop observer for R2's factual public event summaries."""
from __future__ import annotations
import errno
import fcntl
import os
import re
import sqlite3
import time
from pathlib import Path
DATABASE = Path(os.environ.get("R2_OBSERVER_DATABASE", "/home/x/R2_Home/R2/r2_memory.db"))
ACTIVITY_FILE = Path(os.environ.get(
    "R2_ACTIVITY_FILE", "/home/x/R2_Home/R2_Log/Activity.txt"
))
POLL_MS = 900
MAX_ROWS = 250
# New event types remain hidden unless explicitly reviewed and added here.
PUBLIC_EVENT_TYPES = frozenset({
    "object_added", "object_moved", "object_removed", "creator_gift", "fridge_item_taken",
    "fridge_food_consumed", "fridge_item_stored", "food_consumed", "purchase",
    # Public, factual changes in modeled enjoyment/addiction status; private thoughts remain excluded.
    "enjoyment_changed", "addiction_status_changed",
    # Generic future hooks for verified activity sessions and location changes.
    "activity_started", "activity_progress", "activity_ended",
    "location_changed", "departure", "arrival",
    # Explicitly public Game Boy device/session facts; raw button presses stay private to the device log.
    "gameboy_device_action", "gameboy_game_started", "gameboy_console_powered_off",
    "gameboy_game_event",
    # CRT/VCR device events are public, factual world/media events.
    "tv_display_opened", "tv_display_closed", "tv_power", "tv_source_selected",
    "tv_rf_tuned", "tv_device_connected", "tv_device_disconnected",
    "vcr_tape_inserted", "vcr_transport_changed", "vcr_tape_ejected",
})
def is_observer_event(category: str, event_type: str) -> bool:
    """True only for explicitly approved factual event types/categories."""
    return event_type in PUBLIC_EVENT_TYPES and category in {"world", "media"}
# Activity.txt is separate from the authoritative SQLite Life Log.
# Keep old numeric-only records intact. New enrolled rows carry the
# native generation, and a first replay baseline may match legacy rows
# by exact public bytes only, never by numeric identity alone.
ACTIVITY_EVENT_MARKER = re.compile(rb" \(event #([1-9][0-9]*)\)\n$")
ACTIVITY_RECORD_SCOPE = re.compile(rb"^R2 Life Log event ([0-9a-f]{32}) ")
ACTIVITY_BASELINE_PREFIX = b"R2 Life Log legacy replay baseline: "
ACTIVITY_BASELINE_MARKER = re.compile(rb"^R2 Life Log legacy replay baseline: ([0-9a-f]{32})\n$")
ACTIVITY_HEADER = (
    b"R2-3PO Activity Log\n"
    b"Factual observer events only; private thoughts and notifications excluded.\n"
    + b"-" * 72 + b"\n"
)


def valid_generation(value):
    return isinstance(value, bytes) and len(value) == 16 and value != bytes(16)


class ActivityWriter:
    def __init__(self, path: Path):
        self.path = path
        self._identity = None
        self._offset = 0
        # Index offsets, not another in-memory copy of public summaries.
        self._saved_ids = {}
        self._legacy_scope = None
        self._has_legacy = False
        self._has_scoped = False
        self._replay_restart = False

    def _reset_index(self):
        self._identity = None
        self._offset = 0
        self._saved_ids.clear()
        self._legacy_scope = None
        self._has_legacy = False
        self._has_scoped = False

    def replay_cursor(self, cursor: int) -> int:
        """Restart authoritative replay when the indexed file no longer exists."""
        if self._identity is not None:
            try:
                stat = self.path.stat()
            except FileNotFoundError:
                self._reset_index()
                self._replay_restart = True
            else:
                if (stat.st_dev, stat.st_ino) != self._identity or stat.st_size < self._offset:
                    self._reset_index()
                    self._replay_restart = True
        return 0 if self._replay_restart else cursor

    def replay_page_completed(self):
        self._replay_restart = False

    @staticmethod
    def _append_and_sync(stream, data: bytes) -> int:
        if stream.write(data) != len(data):
            raise OSError(errno.EIO, "Activity.txt short write")
        stream.flush()
        os.fsync(stream.fileno())
        return stream.tell()

    def _matches(self, stream, key, record: bytes, *, strict: bool = True) -> bool:
        location = self._saved_ids.get(key)
        if location is None:
            return False
        position = stream.tell()
        try:
            stream.seek(location[0])
            same = stream.read(location[1]) == record
        finally:
            stream.seek(position)
        if not same and strict:
            raise OSError(errno.ESTALE, "Activity.txt has different public bytes for the same event identity")
        return same

    def _index_line(self, stream, start: int, line: bytes):
        try:
            line.decode("utf-8")
        except UnicodeDecodeError as exc:
            raise OSError(errno.EILSEQ, "Activity.txt contains invalid UTF-8") from exc
        if line.startswith(ACTIVITY_BASELINE_PREFIX):
            baseline = ACTIVITY_BASELINE_MARKER.fullmatch(line)
            if not baseline:
                raise OSError(errno.EIO, "Invalid Activity.txt legacy replay baseline")
            generation = bytes.fromhex(baseline.group(1).decode("ascii"))
            if not valid_generation(generation) or (
                    self._legacy_scope is not None and self._legacy_scope != generation):
                raise OSError(errno.ESTALE, "Conflicting Activity.txt legacy replay baseline")
            self._legacy_scope = generation
            return
        marker = ACTIVITY_EVENT_MARKER.search(line)
        if not marker:
            if line.startswith(b"R2 Life Log event "):
                raise OSError(errno.EIO, "Incomplete scoped Activity.txt record")
            return
        scope = ACTIVITY_RECORD_SCOPE.match(line)
        generation = bytes.fromhex(scope.group(1).decode("ascii")) if scope else None
        if line.startswith(b"R2 Life Log event ") and not valid_generation(generation):
            raise OSError(errno.EIO, "Invalid Activity.txt event generation")
        key = (generation, int(marker.group(1)))
        if key in self._saved_ids:
            self._matches(stream, key, line)
        else:
            self._saved_ids[key] = (start, len(line))
        if generation is None:
            self._has_legacy = True
        else:
            self._has_scoped = True

    def _legacy_eligible(self, generation) -> bool:
        return generation is None or self._legacy_scope == generation or (
            self._legacy_scope is None and not self._has_scoped
        )

    def _already_saved(self, stream, generation, event_id, record, legacy) -> bool:
        if generation is None and (self._legacy_scope is not None or self._has_scoped):
            # An unenrolled source cannot prove that it owns this enrolled
            # archive. Keep the popup live, but require archive reconciliation.
            raise OSError(errno.ESTALE, "Life Log identity unavailable for this Activity.txt")
        if self._matches(stream, (generation, event_id), record):
            return True
        return generation is not None and self._legacy_eligible(generation) and self._matches(
            stream, (None, event_id), legacy, strict=False
        )

    def append(self, local_time: str, summary: str, event_id: int, *,
               replay: bool = False, generation: bytes | None = None) -> None:
        if event_id <= 0 or (generation is not None and not valid_generation(generation)):
            raise ValueError("Invalid Activity event identity")
        clean_time = " ".join((local_time or "time unavailable").split())
        clean_summary = " ".join((summary or "").split())
        legacy = f"[{clean_time}] {clean_summary} (event #{event_id})\n".encode("utf-8")
        record = legacy if generation is None else (
            b"R2 Life Log event " + generation.hex().encode("ascii") + b" " + legacy
        )
        baseline = None if generation is None else (
            ACTIVITY_BASELINE_PREFIX + generation.hex().encode("ascii") + b"\n"
        )
        self.path.parent.mkdir(parents=True, exist_ok=True)
        with self.path.open("a+b") as stream:
            fcntl.flock(stream.fileno(), fcntl.LOCK_EX)
            stat = os.fstat(stream.fileno())
            identity = (stat.st_dev, stat.st_ino)
            if identity != self._identity or stat.st_size < self._offset:
                if replay and self._identity is not None:
                    self._replay_restart = True
                    raise OSError(errno.ESTALE, "Activity.txt changed during replay")
                self._reset_index()
                self._identity = identity

            if self._offset == 0 and 0 < stat.st_size < len(ACTIVITY_HEADER):
                stream.seek(0)
                prefix = stream.read(stat.st_size)
                if ACTIVITY_HEADER.startswith(prefix):
                    self._offset = self._append_and_sync(stream, ACTIVITY_HEADER[len(prefix):])

            stream.seek(self._offset)
            while True:
                line_start = stream.tell()
                line = stream.readline()
                if not line:
                    break
                if not line.endswith(b"\n"):
                    # A torn baseline is repairable only under the same
                    # first replay scope and exact persisted prefix.
                    if (baseline and self._has_legacy and not self._has_scoped
                            and self._legacy_scope is None and baseline.startswith(line)
                            and len(line) >= len(baseline) - 1):
                        self._offset = self._append_and_sync(stream, baseline[len(line):])
                        self._index_line(stream, line_start, baseline)
                        break
                    if self._already_saved(stream, generation, event_id, record, legacy):
                        # Let the exact later event repair its own torn bytes.
                        if line_start != self._offset:
                            os.fsync(stream.fileno())
                        self._offset = line_start
                        return
                    complete = record if record.startswith(line) else None
                    if (complete is not None and generation is not None and
                            len(line) < len(b"R2 Life Log event ") + 32):
                        # A torn generation token cannot prove which store
                        # produced the interrupted append.
                        complete = None
                    if (complete is None and generation is not None and
                            self._legacy_eligible(generation) and legacy.startswith(line)):
                        complete = legacy
                    if complete is None:
                        raise OSError(errno.EIO, "Activity.txt ends with an incomplete line")
                    self._offset = self._append_and_sync(stream, complete[len(line):])
                    self._index_line(stream, line_start, complete)
                    break
                self._index_line(stream, line_start, line)

            end = stream.tell()
            if baseline and self._has_legacy and self._legacy_scope is None and not self._has_scoped:
                # This records the first enrolled replay's compatibility
                # baseline, not a claim about the provenance of old lines.
                end = self._append_and_sync(stream, baseline)
                self._legacy_scope = generation
            if self._already_saved(stream, generation, event_id, record, legacy):
                if end != self._offset:
                    os.fsync(stream.fileno())
                self._offset = end
                return
            header = ACTIVITY_HEADER if end == 0 else b""
            self._offset = self._append_and_sync(stream, header + record)
            self._index_line(stream, end + len(header), record)


def append_activity_line(path: Path, local_time: str, summary: str, event_id: int) -> None:
    """Standalone legacy append helper; enrolled replay supplies a generation."""
    ActivityWriter(path).append(local_time, summary, event_id)


def database_generation(connection):
    """Read optional native identity without enrolling or writing the store."""
    tables = connection.execute(
        "SELECT type FROM main.sqlite_schema WHERE name='r2_ci_store_identity' COLLATE NOCASE"
    ).fetchall()
    if not tables:
        return None
    if len(tables) != 1 or tables[0][0] != "table":
        raise sqlite3.DatabaseError("Invalid Life Log identity table")
    rows = connection.execute(
        "SELECT id,generation FROM main.r2_ci_store_identity LIMIT 2"
    ).fetchall()
    if (len(rows) != 1 or type(rows[0][0]) is not int or rows[0][0] != 1
            or not valid_generation(rows[0][1])):
        raise sqlite3.DatabaseError("Invalid Life Log generation")
    return rows[0][1]


def database_path_identity():
    stat = DATABASE.stat()
    return stat.st_dev, stat.st_ino


def open_database():
    # The window cannot create or mutate the private Life Log database.
    uri = DATABASE.resolve().as_uri() + "?mode=ro"
    connection = sqlite3.connect(uri, uri=True, timeout=2.0)
    connection.row_factory = sqlite3.Row
    connection.execute("PRAGMA query_only=ON")
    return connection
def public_event_page(connection, cursor: int, latest: int,
                      batch_size: int = MAX_ROWS):
    """Read a bounded page of approved public records after a caller's cursor."""
    if batch_size <= 0:
        raise ValueError("Public event batch size must be positive")
    allowed_types = tuple(sorted(PUBLIC_EVENT_TYPES))
    placeholders = ",".join("?" for _ in allowed_types)
    rows = connection.execute(
        "SELECT id,local_time,category,event_type,summary FROM r2_log_events "
        "WHERE id>? AND id<=? AND category IN ('world','media') "
        f"AND event_type IN ({placeholders}) ORDER BY id ASC LIMIT ?",
        (cursor, latest, *allowed_types, batch_size),
    ).fetchall()
    return (latest if len(rows) < batch_size else int(rows[-1]["id"])), rows


def persist_activity_page(writer, next_cursor, rows, generation=None):
    for row in rows:
        writer.append(row["local_time"], row["summary"], int(row["id"]),
                      replay=True, generation=generation)
    writer.replay_page_completed()
    return next_cursor, rows


def reconcile_activity_page(connection, writer: ActivityWriter, cursor: int,
                            latest: int, batch_size: int = MAX_ROWS):
    """Replay permitted records independently of the live display cursor.

    The Life Log remains query-only. A failed append never advances the
    cursor; the file index makes replay after an uncertain flush idempotent.
    The caller's existing transaction, if any, pins native identity and rows.
    """
    if batch_size <= 0:
        raise ValueError("Activity replay batch size must be positive")
    cursor = writer.replay_cursor(cursor)
    own = not connection.in_transaction
    if own:
        connection.execute("BEGIN")
    try:
        generation = database_generation(connection)
        next_cursor, rows = public_event_page(connection, cursor, latest, batch_size)
        if own:
            connection.commit()
    except BaseException:
        if own:
            connection.rollback()
        raise
    return persist_activity_page(writer, next_cursor, rows, generation)


def observer_snapshot(connection, previous_generation, previous_latest,
                      display_cutoff, archive_cursor, batch_size=MAX_ROWS):
    """Read the generation, bounds and both public pages in one snapshot.

    Release the native read transaction before any GUI or file writes.
    A generation change or visible rewind starts a new replay; an ordinary
    append never resets the two independent high-water cursors.
    """
    if connection.in_transaction or batch_size <= 0:
        raise ValueError("Observer requires its own bounded read snapshot")
    connection.execute("BEGIN")
    try:
        generation = database_generation(connection)
        latest = int(connection.execute(
            "SELECT COALESCE(MAX(id), 0) FROM main.r2_log_events"
        ).fetchone()[0])
        reset = (display_cutoff is None or generation != previous_generation
                 or (previous_latest is not None and latest < previous_latest))
        if reset:
            allowed_types = tuple(sorted(PUBLIC_EVENT_TYPES))
            placeholders = ",".join("?" for _ in allowed_types)
            rows = connection.execute(
                "SELECT id,local_time,category,event_type,summary FROM main.r2_log_events "
                "WHERE id<=? AND category IN ('world','media') "
                f"AND event_type IN ({placeholders}) ORDER BY id DESC LIMIT ?",
                (latest, *allowed_types, batch_size),
            ).fetchall()
            live_rows = list(reversed(rows))
            next_display = latest
            archive_cursor = 0
        else:
            next_display, live_rows = public_event_page(connection, display_cutoff, latest, batch_size)
        next_archive, archive_rows = public_event_page(connection, archive_cursor, latest, batch_size)
        connection.commit()
        return generation, latest, reset, next_display, live_rows, next_archive, archive_rows
    except BaseException:
        connection.rollback()
        raise


def main() -> int:
    try:
        import tkinter as tk
        from tkinter import ttk
    except ImportError:
        print("[R2 Observer] Tkinter is unavailable; install python3-tk to use the popup.")
        return 2
    root = tk.Tk()
    root.title("R2-3PO — Observer Log")
    root.geometry("760x460")
    root.minsize(520, 280)
    header = ttk.Frame(root, padding=(12, 10, 12, 6))
    header.pack(fill="x")
    ttk.Label(header, text="R2-3PO", font=("TkDefaultFont", 14, "bold")).pack(side="left")
    ttk.Label(header, text="Factual activity timeline · private thoughts excluded",
              foreground="#666666").pack(side="right")
    body = ttk.Frame(root, padding=(10, 4, 10, 10))
    body.pack(fill="both", expand=True)
    tree = ttk.Treeview(body, columns=("time", "event"), show="headings")
    tree.heading("time", text="R2 time")
    tree.heading("event", text="Observed event")
    tree.column("time", width=155, minwidth=130, stretch=False)
    tree.column("event", width=560, minwidth=250, stretch=True)
    scroll = ttk.Scrollbar(body, orient="vertical", command=tree.yview)
    tree.configure(yscrollcommand=scroll.set)
    tree.pack(side="left", fill="both", expand=True)
    scroll.pack(side="right", fill="y")
    status = tk.StringVar(value="Waiting for R2's Life Log…")
    ttk.Label(root, textvariable=status, anchor="w", padding=(12, 4)).pack(fill="x")
    last_id = None
    display_cutoff = None
    previous_generation = None
    previous_latest = None
    connection_identity = None
    activity_writer = ActivityWriter(ACTIVITY_FILE)
    connection = None
    last_open_attempt = 0.0
    activity_file_error = False

    def poll():
        nonlocal last_id, display_cutoff, connection, last_open_attempt, activity_file_error
        nonlocal previous_generation, previous_latest, connection_identity
        try:
            # A retained SQLite connection continues to read the old inode
            # after a path replacement. Reopen before querying a new store.
            if connection is not None and database_path_identity() != connection_identity:
                connection.close()
                connection = None
                last_open_attempt = 0.0
            if connection is None and time.monotonic() - last_open_attempt >= 2.0:
                last_open_attempt = time.monotonic()
                if DATABASE.exists():
                    candidate = None
                    try:
                        before = database_path_identity()
                        candidate = open_database()
                        after = database_path_identity()
                        if before != after:
                            raise OSError(errno.ESTALE, "Life Log path changed during open")
                        if after != connection_identity:
                            last_id = None
                            display_cutoff = None
                            previous_generation = None
                            previous_latest = None
                        connection_identity = after
                        connection = candidate
                        candidate = None
                    except (sqlite3.Error, OSError):
                        if candidate is not None:
                            candidate.close()
                        connection = None
            if connection is not None:
                # Archive errors must not hold the live public display back.
                archive_error = None
                archive_cursor = last_id or 0
                try:
                    archive_cursor = activity_writer.replay_cursor(archive_cursor)
                except OSError as exc:
                    archive_error = exc
                generation, latest, reset, next_display, live_rows, next_cursor, archive_rows = observer_snapshot(
                    connection, previous_generation, previous_latest, display_cutoff, archive_cursor
                )
                if database_path_identity() != connection_identity:
                    raise OSError(errno.ESTALE, "Life Log path changed during read")
                if reset:
                    children = tree.get_children()
                    if children:
                        tree.delete(*children)
                    last_id = 0
                for row in live_rows:
                    item_id = str(row["id"])
                    if not tree.exists(item_id):
                        summary = " ".join((row["summary"] or "").split())
                        tree.insert("", "end", iid=item_id,
                                    values=(row["local_time"] or "time unavailable", summary))
                display_cutoff = next_display
                previous_generation = generation
                previous_latest = latest
                try:
                    if archive_error is not None:
                        raise archive_error
                    persist_activity_page(activity_writer, next_cursor, archive_rows, generation)
                except OSError as exc:
                    # Retry only the file batch, not the live display.
                    activity_file_error = True
                    status.set(f"Live window · Activity.txt write failed: {exc}")
                else:
                    last_id = next_cursor
                    activity_file_error = False
                children = tree.get_children()
                if len(children) > MAX_ROWS:
                    for item in children[:len(children) - MAX_ROWS]:
                        tree.delete(item)
                if children:
                    tree.yview_moveto(1.0)
                if not activity_file_error:
                    status.set(f"Live · public factual events only · saving to {ACTIVITY_FILE}")
        except (sqlite3.Error, OSError):
            if connection is not None:
                try:
                    connection.close()
                except sqlite3.Error:
                    pass
                connection = None
            status.set("Life Log temporarily unavailable; retrying…")
        root.after(POLL_MS, poll)
    def close():
        if connection is not None:
            try:
                connection.close()
            except sqlite3.Error:
                pass
        root.destroy()
    root.protocol("WM_DELETE_WINDOW", close)
    root.after(100, poll)
    root.mainloop()
    return 0
if __name__ == "__main__":
    raise SystemExit(main())
