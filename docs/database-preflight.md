# R2 database preflight

`tools/audit_r2_databases.py` inspects the SQLite files in R2's data directory:

- `r2_reality.db`
- `r2_fridge.db`
- `r2_memory.db`
- `r2_rewards.db`
- `r2_addictions.db`

It opens existing databases read-only, runs SQLite's `integrity_check`, reports user tables/row counts, and flags exact matches for the legacy phantom-burger description. It does not repair databases, initialize missing databases, migrate schemas, or delete flagged records.

When present, it also audits and snapshots the Game Boy cartridge database and runtime/event database:

- `Devices/GameBoyAdvance/gameboy.db`
- `Devices/GameBoyAdvance/State/console_state.db`

Those device databases are optional for installations without the Game Boy subsystem. Missing core databases fail preflight; missing optional device databases are reported separately. Corrupt or unreadable optional databases still count as integrity failures.

## Audit a stopped R2 instance

Pass the directory that contains the core databases and the installed Game Boy directory:

```sh
python3 tools/audit_r2_databases.py \
  --root /home/x/R2_Home/R2 \
  --gameboy-root /home/x/R2_Home/Devices/GameBoyAdvance
```

Add `--json` for machine-readable output. Omit `--gameboy-root` when auditing a detached snapshot. The snapshot already stores the optional databases under `Devices/GameBoyAdvance` relative to its root.

Relationship queries keep a fixed read snapshot of each database for the full traversal. Each snapshot has its own boundary, and the integrity checks are a separate pass. Stop all writers for a consistent set, or audit a detached snapshot captured with the owners stopped. With live writers, treat cross-database findings as provisional.

## Snapshot and audit

The script can use SQLite's backup API to create a per-database snapshot and audit the copies:

```sh
python3 tools/audit_r2_databases.py \
  --root /home/x/R2_Home/R2 \
  --gameboy-root /home/x/R2_Home/Devices/GameBoyAdvance \
  --snapshot-dir /home/x/R2_Home/database-preflight-snapshot
```

Existing snapshot files are never overwritten. Choose a new or empty destination directory. If any expected snapshot database or SQLite sidecar (`-wal`, `-shm`, or `-journal`) already exists, the script refuses the whole snapshot set before copying anything. Nonregular database files and sidecars without their parent database also block the audit and snapshot. A source that stays locked causes the snapshot to fail and the incomplete copies from that attempt are removed. New snapshot files are created with owner-only permissions (0600). Source database files are opened read-only; suspicious rows are reported, not altered.

Snapshots are consistent individually, but the separate databases are not captured at one atomic instant. Stop R2 before running the audit when cross-database consistency matters. Keep the snapshot directory private because these databases may contain personal memories and activity records. Do not upload the database files to public issues or logs.

A missing database is reported as missing and is not created. Because this is a deployment preflight for the five expected operational databases, any missing database, unreadable/corrupt database, integrity failure, or snapshot error yields a non-zero exit status. If you intentionally run a partial installation, treat the missing-database report as an expected limitation rather than allowing the preflight to pass silently.

## Compare the Visual archive with its index

Use the archive directory from the same stopped R2 instance as the database:

```sh
python3 tools/audit_r2_databases.py \
  --root /home/x/R2_Home/R2 \
  --visual-library /home/x/R2_Home/Visual_Library
```

Use `--visual-db` if Visual was configured with a separate database. When auditing a database snapshot, pair it with the archive from the same stopped instance. The database backup does not copy JPEGs.

The report separates missing indexed files, unindexed JPEG candidates, unresolved relative paths, and pending Life Log links. Older rows without a recovery key are listed separately. Pending archives have a saved interpretation and are listed separately from files that lack an index or pending record. The report indicates file presence. Visual verifies the complete bytes during restart recovery. While R2 is running, a candidate may be a save that has reached disk before the database commit. The comparison reads file metadata and the index, leaving archives and database records in place.

A copied archive can have the same filenames under a different directory while its database still records the original absolute paths. The archive comparison reports those outside paths and any matching local filenames. A filename match alone establishes a possible copy for review. Restoring the original configured paths keeps existing references usable.

The archive report separates `pending_archives` from `withdrawn_archives`.
Pending records retain the original interpretation and encoded bytes after a
storage failure; startup publishes only when the complete owned file verifies.
Missing or partial files remain pending. Withdrawn records are cancelled saves
whose cleanup did not finish. Startup excludes them even if a matching JPEG is
restored later. The read-only report does not delete either kind of record.

### Migrating a memory-only installation

For a known older installation whose only core store is `r2_memory.db`,
add `--legacy-memory-only` to the snapshot command. The audit requires a
successful snapshot and a recognized structured Reality or Fridge layout.
It continues to reject partially missing multi-database sets and integrity
or relationship errors. For that layout, pass `--legacy-memory-only` to the
desktop launcher, or append it after `--activate-reviewed` when invoking the
overnight bootstrap.
For a regular update, the desktop launcher audits the existing five stores
before building or starting the core.

The core initializes the dedicated stores on startup. It imports structured
stock from `r2_fridge_items` when creating its first dedicated Fridge table,
understanding the old `qty` and `amount` names. The original stock remains in
the legacy database. An existing dedicated Fridge table keeps authority,
including when it is empty after a meal. Food mentioned in memories alone
does not create inventory. Reality, Fridge, Reward, Addiction and Memory
retain their own records and exchange evidence through their normal operations.

After initializing all five stores, the core records that the database set
exists in `R2/.r2-database-set-initialized`. Before writable opens, the
core checks file access, distinct store identities, and SQLite sidecar paths,
then opens existing
stores read-only for a SQLite quick check. Established sets must also contain
each store's expected table. A partially missing multi-store layout is
refused even if the marker is absent. Fresh workspaces and historical
memory-only layouts follow the existing provisioning path. Keep the marker
with the data directory during backup and restoration.


## Phase G: configured cognitive database sets

The cognitive integration has three explicitly configured derived stores. They
are separate from the five native owner stores and may reside outside the R2
data directory. Supply all three absolute paths when auditing or snapshotting an
installation that uses them, including when starting a legacy/disabled build
that will retain those files:

```sh
python3 tools/audit_r2_databases.py --root /home/x/R2_Home/R2 \
  --cognitive-workspace /absolute/path/to/workspace.db \
  --cognitive-queue /absolute/path/to/queue.db \
  --cognitive-index /absolute/path/to/index.db \
  --snapshot-dir /home/x/R2_Home/database-preflight-snapshot
```

These are placeholders, not new installation defaults. The desktop launcher
and overnight bootstrap pass the three configured environment paths when any
are supplied. Stop external device writers as well as the core. The snapshot
takes the core's native directory flock during capture, refuses a live core,
and copies the native initialized-set marker if present. It never overwrites an
existing snapshot file. It refuses main/sidecar aliases and keeps configured
cognitive copies under `Cognitive/workspace.db`, `Cognitive/queue.db`,
`Cognitive/index.db` in the snapshot. Audit a detached copy with
`--root SNAPSHOT_DIRECTORY --cognitive-snapshot`.

No cognitive paths are guessed from unrelated files. With explicit paths,
three absent stores represent an uninitialized optional integration; a partial
set is copied for preservation but reported as incomplete. A complete set must
have the expected application IDs and versions, valid identities, and matching
workspace/queue target and workspace journal. These binding checks are not a
complete logical restore validation or proof of native evidence coverage.
Independent writers not using the native directory lock still must be stopped.
No automatic restore, replacement, schema migration, or activation occurs in
this audit. The Visual JPEG archive remains a separate backup responsibility.

An initialized scheduler now records the workspace, queue, destination and
journal identities together in the existing index (`ci_runtime_set_v1`).
This additive witness is never replaced by ordinary startup. It prevents an
empty replacement workspace/queue from acquiring the existing index lineage,
even before a first conversation. Older complete sets without the witness
remain readable and can establish it on successful initialization. An older
set with surviving scheduler-feed or queue history but no initialized
workspace requires review instead of automatic replacement. The audit
reports whether the witness exists and verifies it against the four identities.
A witness does not establish temporal consistency between separately restored
copies with the same identities; coordinated snapshot/restore verification
remains a separate requirement.

### Completed snapshot manifest and space preflight

Each newly captured set includes `r2-snapshot-manifest.v1.json` after all
copies are closed, hashed and synced. It records exact byte lengths and
SHA-256 digests for present files, explicit absent roles, and whether the
cognitive set was included. SQLite copies are finalized in standalone DELETE
journal mode; the source journal mode is not changed. An unfinished
publication or missing manifest is not a verified set.

```sh
python3 tools/audit_r2_databases.py --root SNAPSHOT_DIRECTORY --verify-snapshot
```

This verifies the manifest before the read-only integrity and binding audit
and automatically includes the captured cognitive scope. A copied file from
another snapshot can have valid SQLite identities but fail byte verification.
The manifest is a capture inventory, not a signature or proof against deliberate
tampering, and a verified manifest containing missing required stores is still
not a passing installation audit.

Before copying, the tool estimates logical SQLite page bytes (including
committed WAL state) and allows temporary space for the largest destination.
It refuses insufficient available space without creating database copies.
The provisional reserve is not a reservation and cannot prevent subsequent
disk exhaustion or failures from concurrent external writers. Snapshot
destinations must share the snapshot root filesystem. Restoring to live
paths remains manual until the staged restore procedure is implemented.


### Detached coordinated restore

Restore a sealed snapshot to a **new** directory, never an existing
installation:

```sh
python3 tools/audit_r2_databases.py --root SNAPSHOT_DIRECTORY \
  --restore-dir NEW_DETACHED_DIRECTORY --json
```

The restore verifies the original manifest, native integrity and relationships,
the initialized-set table contract, and cognitive binding. It copies exact
closed files and the original manifest into a private sibling staging directory,
verifies the staged set again, and publishes it using Linux atomic no-replace
directory rename. An existing destination (even an empty directory) is refused.
The parent must exist and have sufficient free space. A failed pre-publication
attempt removes only its own temporary directory; an interruption may leave
an unpublished `.r2-restore-*` directory for review. If the final parent sync
fails after publication, preserve and reverify the destination rather than
assuming no files were published.

The output is detached data, not a live installation or automatic path
reconfiguration. External Visual archive files and other non-database
assets remain separate. A structured memory-only legacy snapshot requires
explicit `--legacy-memory-only` to restore; absent native roles stay absent
until the existing migration code provisions them. Never use this command
to overwrite historical data or automatically activate the core.


### Detached cross-store handoff audit

Sealed snapshot verification and detached restoration additionally inspect
the scheduler's actual durable handoffs using read-only attached SQLite
files. They verify queue observations against the revision registry,
acknowledged jobs against exact turn receipts and episode anchors, the
workspace delivery cursor against real journal events, the selected native
feed against its original generation and current native high-water mark,
and current-queue gap repair and formation-result references.

An unfinished scan, pending claim with an already committed receipt, or
pending formation offer with a result is not itself corruption. Those
are valid restart states. Historical generations and older decisions
without formation-origin metadata are retained and reported, not
rewritten. Older schemas that lack optional handoff tables are reported
as not checked. A contradictory selected native feed or handoff blocks
normal detached restoration, but capture still preserves the source set.
This audit does not verify every native payload digest, semantic inference,
or all extended knowledge dependencies; it verifies the listed durable
handoff invariants. It runs on detached snapshot verification, not each
foreground or recurrent scheduler visit.


### Native cognitive-set witness and snapshot format 2

After successful preparation, before exposing the cognitive scheduler to
foreground requests, the core publishes `.r2-cognitive-set-v1` in the locked
native data directory. Its 72 bytes are the ASCII magic `R2CISET1` followed
by the workspace, queue, destination and journal tokens (16 bytes each).
This second witness remains when all three derived files are absent. An
established configured set must match it before any missing role is created.
A valid pending-only witness, or its two linked names after interruption,
can be completed with the same set. A partial or ambiguous witness is not
authorization to recreate the cognitive databases. The optional disabled
native build remains independent of this extension.

New captures use manifest format 2 at the existing manifest filename and
include the native cognitive witness as an explicit present/absent role.
Format 1 snapshots remain verifiable without that new role. Capture of a
complete interrupted witness preserves its exact bytes as the canonical
published marker in the detached snapshot; the source's pending names are
not changed. A malformed witness or a retained witness without explicitly
configured cognitive backup paths refuses capture. A read-only native-only
audit reports retained state without blocking the disabled native build.
A configured audit or detached restore verifies the witness against all
four cognitive identities. No path or historical record is inferred from
the witness, and it does not detect a coordinated rollback of every copy
including both witnesses.


### Interrupted native first-install reservation

Both core builds now reserve the native database paths under the existing
native directory lock before any database owner opens them for writing.
An unmarked layout must first satisfy the original fresh, memory-only or
complete-set check. A new empty fresh/legacy intent marker records the
authorized initial layout. Empty placeholders for absent roles are created
with exclusive creation and synced before the reserved marker is published.
A restart before reservation can continue creating only those originally
absent, empty paths. After reservation, all five paths must remain present:
a missing file is no longer a request for new initialization.

The original memory-only store is never truncated or replaced. Existing
owner migrations still run in their original order, and after all five
committed schemas are verified the original initialized-set marker is
published and synced before intent/reservation cleanup. A crash during
that cleanup leaves an established set, not an authorization to recreate it.
Invalid paths, unmarked partial layouts, or nonempty unexpected files
before reservation are refused. Read-only SQLite verification still must
succeed for existing files; a database requiring external hot-journal
recovery is preserved for review, not reset. Backup/launcher handling of
the new provisional marker states is the next integration step.

### Native provisioning and backup format 3

The native reservation protocol is also recognized by the read-only audit. The
launchers explicitly permit a genuinely fresh installation or a consistent
interrupted reservation, but never an unmarked partial native set. A fresh
snapshot can seal an empty inventory. Format 3 records the three native intent
and reservation markers; formats 1 and 2 remain readable when no newer markers
are present. Zero-byte reservation placeholders are copied exactly, not turned
into initialized SQLite headers. Restoring a provisional set requires explicit
`--allow-native-provision`; it remains detached and must pass the normal native
startup checks before it could be used. Existing reserved roles cannot be
recreated if absent. No production activation is authorized by these changes.


### Shared derived-directory ownership

Production cognitive startup now retains an exclusive nonblocking flock on
each distinct configured derived parent directory, in addition to the
native directory lock. A parent equal to the native directory is borrowed,
not locked again. The existing path checks are repeated under the locks
before opening writable SQLite handles; the scheduler retains its owned
descriptors until its derived connections close. Standalone component APIs
still require a serialized caller. This prevents two cooperating cores
with different native directories from sharing one derived set.

Snapshot capture acquires the same derived-parent locks and also owns the
destination directory until manifest publication. An absent configured
parent may be captured as absent, but an appearance or changed directory
identity during capture aborts publication. Contention aborts without
creating database copies or changing source files. Independent sets in one
derived parent are deliberately serialized; use separate parent directories
for independent installations. These are cooperative Linux directory locks,
not protection against older/noncooperating processes, arbitrary external
renames, or independent device writers. Stop those writers before capture.
No native or derived ownership, schema, or database path is relocated.


### Existing append-feed source check

Before production attaches a configured set or publishes a native witness,
the native Life Log owner supplies its current generation and high-water
from one read snapshot. If the queue already selects a durable append feed,
read-only preflight requires its original generation and pinned bound to
match the native source (the current maximum may be higher). Writable
preparation repeats that derived check under the held directory locks.
A foreign generation, rewound source or unavailable selected source
cannot be accepted as a new installation. No selected feed remains a
valid earlier/un-enrolled configuration; historical generations are not
purged or rewritten. This does not detect divergent same-generation
restores at equal/high enough watermarks or certify an unselected
legacy set's entire historical lineage. Detached audit still checks
the broader handoffs. Explicit native enrollment remains unchanged.
