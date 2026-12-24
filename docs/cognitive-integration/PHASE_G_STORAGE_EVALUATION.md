# Phase G: physical topology and resource comparison

## Current implementation, not a new deployment choice

The five native databases retain their original owners. The optional cognitive
architecture has four logical responsibilities, currently three physical files:
workspace (active state and resumable threads), queue (intermediate work),
index (episodic and associative/knowledge records together). The native source
generation, exact revision/digest, workspace token, queue token, target and
journal are not interchangeable. The current topology remains unchanged.

The actual code demonstrates why CI-22 requires more than file-count changes:

| Existing source | Physical dependency |
| --- | --- |
| r2_ci_runtime.h and r2_ci_coordinator.h | Distinct workspace/queue/index connections, role-specific application IDs and per-store transactional checks. |
| r2_ci_episode_sqlite.h | ci_episode and ci_member reference shared ci_ref; exact native generation/owner/ID is retained. |
| r2_ci_relation_sqlite.h and r2_ci_association.h | ci_relation references ci_ref; ci_association references ci_relation. |
| r2_ci_candidate.h and r2_ci_concept_review.h | Candidate subject/object and evidence/root use ci_ref, including actual joins on the same index connection. |
| r2_ci_formation_result.h and r2_ci_candidate_cues.h | Formation receipt, candidate and source/anchor references share a destination transaction. |
| r2_ci_knowledge_result.h and r2_ci_extended_result.h | Knowledge results reference candidate, basis, manifest and exact source references. |
| r2_ci_history_epoch.h | Source revision, owner probe and reference changes invalidate historical/knowledge review via same-file triggers. |
| r2_ci_inventory_native_state.h | Candidate/evidence/cue/formation changes advance inventory membership epochs. |
| r2_ci_delivery.h | Owner/revision changes append durable journal records in the same index transaction; workspace acknowledges separately. |

SQLite cannot maintain ordinary foreign keys or persistent triggers across
different database files as though they were one schema. An ATTACH transaction
under WAL is not a crash-atomic distributed commit. The existing one-file and
four-file variants therefore do not yet exist with equivalent semantics. Do not
route production paths to the same file to simulate the former, or split tables
by name and call the latter complete.

## Collect concrete schema and resource evidence

After making a sealed disposable snapshot using the production backup tool:

```sh
python3 tests/r2_cognitive_topology_report.py --snapshot SNAPSHOT
```

The report reads the actual schema, per-role application IDs and versions,
page counts, free pages, foreign keys, and SQLite-compiled trigger/view table
accesses. EXPLAIN compiles statements without executing them; the connection
is read-only and query-only. Compilation failures and unresolved accesses are
retained explicitly. Repeating --knowledge-table permits evaluation of a
proposed exact index partition, not automatic selection. C-level statement
dependencies and transaction boundaries must still be reviewed separately.
Schema catalog equality and manifest verification are also checked before
relocated executable restore. The inventory component does not measure
retrieval accuracy or certify production equivalence.

Run the existing executable comparison with independent native appends,
normal reflection cadence, restart, and paired observer windows:

```sh
python3 tests/r2_cognitive_mixed_workload.py --history 4096 --turns 32 \
  --batch 4 --context 8192 --concurrent-writes --restart-before-drain \
  --drain-seconds 180 --drain-observer paired --resource-baseline-window --repeat 2
```

This compares original retrieval (compile-disabled) and the current three-file
integration, not the hypothetical one/four-file layouts. Resource sampling
uses core PID counters, RSS categories, major/minor faults, available I/O
counters, named role main/WAL/SHM/journal apparent and allocated sizes.
It performs no SQLite read itself. Foreground, restart and drain are distinct
process intervals; disabled idle windows have the same requested duration
but do not perform backfill. Observer-induced SQL polling cost is separately
reported. No host cache dropping, GPU accounting, real inference timings,
or SQLite page-cache hit claims.

## Next implementation and acceptance sequence

1. Execute the relocated restore and first-install/rollback gates on exact
   builds, preserving the original source and detached seal.
2. Collect the actual complete schema inventory on that fixture and trace
   application statements joining the proposed boundary. Define per-layer
   stable identity and version contracts before writing a topology adapter.
3. For one physical file, preserve logical role tokens and all existing
   transactions and optional disabled behavior. A single SQLite application
   ID cannot satisfy the three current role checks unchanged.
4. For four physical files, keep native ownership, retain exact reference
   identity, and define durable transfer/replay plus invalidation delivery
   for every cross-file FK, trigger, atomic publication and dependency
   read. Do not infer knowledge completion from a copied episodic row.
5. Prove equivalence against the same native corpus, duplicate IDs, corrections,
   unavailable evidence, pending operations, revision receipts, context
   selection, and model request/response boundaries. Crash each commit/ack
   boundary before comparing resource use.
6. Compare baseline, one-file and four-file variants on identical semantics,
   hardware, workload, context and model. Include current three-file layout
   as the implementation reference. Retain measured variance and negative
   results. No topology choice before equivalent functionality and measured
   resource/accuracy evidence.

All of these are Phase G research and acceptance tasks. The existing
three-file runtime, native database ownership, allocation design, startup
prompt, and deferred subsystem integration remain unchanged.


### Opt-in connection-local SQLite measurements

The mixed workload can now add `--sqlite-profile` in both compile-enabled
and compile-disabled runs. The core profiles its shared memory connection,
separate memory-retrieval readers, three scheduler connections and temporary
foreground index/queue connections. Each closes with a bounded aggregate
record: completed statements, SQLite read-only classification, approximate
statement elapsed time, VM steps, full-scan steps, sorts and connection
cache hit/miss/write/spill deltas and end cache bytes. No statement text
or payload is logged. Missing counters are not represented as zero.

This covers selected actual connections, not every native owner or model
request. It excludes schema startup preparation, does not measure lock
wait independently, and full-scan steps are not all rows read. Cache size
is an endpoint gauge, not a process RSS or system cache measurement.
Record profile trials separately from uninstrumented timing trials: the
diagnostics themselves have a cost. Report per-phase/restart records
separately; never sum end cache sizes across short-lived readers.

### Detached restore claim boundaries

Restore acquires the native source directory and distinct derived parent directory
locks before verification, holds them through staging and validates their identities
before non-replacing publication. This coordinates with current cooperating writers,
not arbitrary or older processes. The handoff report separates claimed jobs with an
exact anchored durable receipt from those lacking one. The former may replay an
acknowledgment through the runtime's original checks; the latter require ownership
reconciliation before retry across a lock-domain change. A current attempt owner
record is not proof that a process stopped. Historical owner attempts are retained.
No ownership transfer, retry, or database mutation is performed by this report.

### Schema placement and sealed-source identity

The schema inventory now distinguishes SQLite's case-insensitive ASCII
identifier matching from Unicode case folding. Tables, explicit indexes
and views share a namespace; triggers have their own. Single-file
catalogs must preserve every role's original application and schema
version identity even where physical user_version values differ.
Collision results identify the exact role and object, not only table names.

For a proposed episodic/knowledge split, view placement follows observed
transitive dependencies, including views that read other views. A view
that reaches both layers needs an explicit cross-store read contract.
Constant-only views, unresolved access, failed compilation, cyclic views,
and schema programs not observed by the EXPLAIN probes remain undecided.
A trigger attached to a view is traced using that view's resolved layer;
its owner spelling is resolved using SQLite identifier rules. Unsupported
direct view writes are separate from compilation failures in invoked
programs. The inventory never asserts that absence of a captured edge is
proof of production equivalence.

The topology report now holds the native and configured derived directory
leases for the complete observation and binds its output to the SHA-256
digest of the exact verified manifest bytes. A same-inventory reseal,
including different bytes that parse to the same JSON, cannot pass the
before/after equality check. These checks coordinate current cooperating
processes and detect ordinary external changes, not malicious concurrent
filesystem modification or forged manifests.

No runtime layout has changed. Before writing a physical-layout adapter,
also inspect the actual initializer graph: r2_ci_runtime_prepare requires
distinct serialized handles, role-specific classification and three
independent schema initialization sequences; r2_ci_coordinator_binding_snapshot
requires independent autocommit/read snapshots. The one-file variant must
retain each logical role's identity/version and transaction boundaries,
rather than bypass these contracts by passing one shared handle. The
four-file variant must implement explicit cross-layer read, reference,
receipt, invalidation and recovery semantics. A catalog report is a
prerequisite, not either equivalent production prototype.

### Confirmed shared-stage namespace conflict

The source initializer graph calls r2_ci_extended_stage_init for both
workspace and index. The identical schema definitions do not designate
one logical copy. The stage tables ci_extended_manifest_v1,
ci_extended_frame_v1, ci_extended_verify_v1 and
ci_extended_stage_epoch_v1 and their triggers represent independently
durable progress, exact payload and verification state in each role.
r2_ci_extended_stage_step stages and verifies the workspace copy;
the destination uses its own explicit publication and verification.
Passing two separate SQLite connections to a single unchanged schema
does not preserve these roles. In particular, an insert made through the
workspace handle is immediately visible through the index handle,
and mutation epochs cease to be independently owned.

tests/cognitive_stage_topology_runtime.c exercises the actual stage
schema initializer, two separate in-memory stores, and two separate
connections to one disposable physical file (including close/reopen).
The experiment reproduces the collision, not a valid new topology.
It also exercises rollback after refusal of the final additive trigger
on a fresh schema and on a synthetic legacy schema with existing rows.
A long concatenated DDL string was split into three guarded SQL groups
inside the original transaction; no trigger definition or commit
boundary changed.

The next one-file adapter design must provide independent namespaces
or equivalent explicit role keys for both stage copies, preserving
their local foreign keys, triggers, exact replay and verification
epochs. It must also adapt role-specific metadata, all same-name
objects, and contention/transaction ownership, before any resource
comparison is called equivalent. Do not use CREATE IF NOT EXISTS as
an implicit table coalescing or migration mechanism.

### Single physical file: stage subcomponent prototype (Audits 703–707)

The two role-local stage namespaces use the fixed prefixes r2w_ and
r2i_. Their four tables, local foreign keys and trigger bodies derive
from the same DDL as the production legacy namespace. All nine durable
stage SQL statements have corresponding explicit variants; existing
entry points still select the legacy namespace. The original stage
wire codec, checksum, replay, progress and verification logic is reused
rather than duplicated.

The experimental pair initializer in tests/r2_ci_stage_pair_experiment.h
creates both namespaces and an identity record in one transaction on
a blank physical file. Application ID 0x52325347 identifies the stage
experiment, not any production role. Workspace, queue, target and journal
tokens remain distinct lineage fields. Workspace and index stage
versions are recorded independently. The queue token is provenance only;
no queue schema is provided. Validation checks the exact expected
catalog and identity, plus foreign keys. Creation refuses existing
schema; validation never repairs a missing trigger or replaces lineage.

The schema fixture exercises independent rows, foreign-key boundaries,
mutation invalidation, failure rollback, reopen and shared-file writer
contention. The semantic fixture replays actual manifest wire frames
into both namespaces through the existing durable stage algorithms,
including interrupted destination progress and independent verification.
Both are regression definitions; execution on the new committed code
remains outstanding. A source comparison confirmed all nine legacy
SQL statement texts unchanged.

This is a partial CI-22 prototype, not an equivalent whole runtime.
The scheduler, independent fresh verifier, result/observation tables,
role readiness, source ownership and other direct SQL dependencies
still need explicit layout adaptation. Shared-file write locking differs
from separate-file locking. No topology selection, runtime activation
or measured resource improvement follows from this implementation.

### Downstream stage ownership and transfer boundaries (Audits 708–711)

The decision table retains its original name and references the workspace
manifest namespace. The result table and delivery observation epoch
reference the index manifest namespace; delivery source rows reference
the index frame namespace, including both source-kind triggers. Existing
candidate, reasoning, result/proof and other downstream relationships
are unchanged. The legacy DDL remains byte-identical for all three
initializers. These are alternative schema definitions for an explicitly
created experiment, not an in-place migration of an existing database.
CREATE IF NOT EXISTS alone cannot validate an already installed foreign
key; a future complete layout initializer must validate its exact catalog.

Result readback and decision append now have explicit role-aware variants.
Decision reconstruction, final source acknowledgment, delivery-time
freshness checks and result publication/replay propagate the same role.
A freshness cursor carries the destination namespace in addition to its
existing epoch and operation identity checks. Mixed legacy/namespaced
pairs are refused by the experimental freshness helper. All existing
runtime entry points retain their legacy wrappers.

The existing scheduler and top-level transfer still require the legacy
coordinator binding. This change does not bypass it, share a connection,
or create a production single-file configuration. The stage-pair
experiment's exact catalog remains separate from the downstream DDL
fixture, which uses minimal synthetic candidate/reasoning parent tables.
A later full layout initializer must install and verify actual parents,
role versions and all remaining dependencies before adapting scheduler
enrollment. Shared physical-file transaction contention and broader
data_version invalidation must be considered before runtime acceptance.

An isolated SQLite experiment using the expanded new link DDL and the
actual stage manifest/frame table definitions reproduced expected
role-specific foreign-key rejection, source-frame-kind rejection,
frozen observation/proof mutation refusal and unchanged delivery epoch.
It did not run the C regression suite or the complete R2 executable.

### Detached complete-role assembly and coordinator binding (Audits 712–720)

The experimental single-file builder is tests/r2_cognitive_single_file.py.
It takes a verified detached snapshot, not the running machine's files,
holds the existing source directory leases, checks its manifest before
and after assembly, and publishes only a new output path. It copies all
three catalogs and ordinary table rows, not just stage tables. SQLite
rewrites stage dependencies on private clones; known duplicated trigger
names receive fixed role prefixes. Unresolved collisions, unknown internal
catalogs, unsupported table kinds and missing role-local FK parents are
refused. Original views must compile. Source connection transactions must
be committed before backup. Data transfer preserves row IDs, generated
column readback, SQLite value types, AUTOINCREMENT sequences, and relative
trigger creation order. Triggers are installed only after row copy.
The resulting DDL, integrity, foreign keys and four actual lineage
tokens are checked. The source manifest and original schema hashes are
recorded alongside a physical catalog hash.

Example offline command:
  python3 tests/r2_cognitive_single_file.py --snapshot SNAPSHOT --output NEW_EXPERIMENT.db

The physical application ID 0x52324347 distinguishes this format from
both the stage-only experiment and all production roles. The original
workspace/queue/index application IDs and versions remain in logical
role metadata. The assembly report records their schema hashes, source
manifest SHA-256, physical catalog SHA-256 and the four lineage tokens
(workspace, queue, target, journal). These are the external expectations
for the C binding probe; never derive expectations from the candidate
being checked.

tests/r2_ci_single_file_binding_experiment.h validates actual role
metadata and workspace state, queue target, destination, delivery cursor,
journal and runtime-set witness in one read snapshot, against that
external report. The shared metadata hash uses SHA-256 over a domain tag
and sorted noninternal catalog text fields with unsigned eight-byte
big-endian lengths. The ordinary queue/index readiness wrappers still
enforce their original physical IDs. The new reader is experimental and
does not make a scheduler-ready connection. The read-only probe source is
tests/cognitive_single_file_binding_runtime.c. No production readiness
predicate was relaxed.

The independent fresh stage verifier now retains the chosen namespace
and performs a final physical version check after terminal extent
validation. A write to either role can invalidate the shared-file
reader even if the other role's durable epochs have not changed.
This is a conservative observed-state fence; contention and progress
effects still need measurement.

Local verification: exact reconstructed Python builder and synthetic
assembly test file matched committed blob hashes, and four tests passed
under SQLite 3.46.1 using the actual identifier helpers and a stub for
the unused snapshot-wrapper import. This exercises the builder's core,
not the sealed-directory wrapper, a prepared full R2 catalog, C probe,
scheduler, or production runtime. No actual R2 snapshot was assembled.
The C fixture changes are unexecuted. Trigger program dependency
coverage beyond FK/view checks, application-level role readiness and
transaction ownership, full scheduler integration and four-file
contracts remain open. In-memory source clones are an offline assembly
cost, not a measured runtime layout property.

### Detached shared-file transaction ownership (Audits 721–736)

Workspace checkpoint, queue admission/claim/transition, stage creation,
append/verification, decision acknowledgment and delivery observation
now expose caller-owned transaction seams. The legacy wrappers retain
their physical readiness, commit/rollback and return contracts. The
transaction helpers do not advance a caller's RAM checkpoint or publish
an output on behalf of an uncommitted outer transaction. The existing
queue admission helper still accepts a caller-owned deferred transaction;
new detached write units explicitly use BEGIN IMMEDIATE. Stage header
and frame wire validation now occurs within the wrapper's write
transaction rather than before BEGIN; the lock-duration impact remains
to be measured, and no legacy SQL text was replaced.

The single-file binding reader can validate all logical identities and
the externally expected catalog inside an already-open snapshot. The
detached operation adapter uses that binding before and after its write
units. It implements checkpoint, queue admission, owned claim and
deferral, exact historical receipt acknowledgment, and a bounded stage
transfer. Source and destination are independently addressed even on
the same handle. Historical result replay and source acknowledgment
can share a write transaction; new publication remains a separate
durable boundary before later acknowledgment, preserving restart/replay.

Registry and revision readers have explicit layout-bound variants:
validate the same logical identity in the initial read snapshot, release
the transaction before owner I/O, and check the binding inside the
subsequent write and before its commit. The legacy wrappers do not
select an alternate layout. The detached delivery step reuses the real
manifest source observer, observation append, publication and decision
receipt validators. It checks the exact pending decision, source and
destination stage epochs, verified destination seal, candidate/identity
and delivery epochs before and after source I/O. The disposable sweep
is scoped to a live connection, external catalog/source manifest and
source epoch; callers discard it on close/reopen. An observation is
checked after writes even when publication must wait. No verification
or native callback is performed while holding an unrelated connection's
transaction. A caller-provided fixture reader is required; the adapter
does not open production native files or establish a native owner lease.

The read-only C binding probe accepts optional --exercise to run defined
checkpoint rollback, stale checkpoint, duplicate admission, wrong
identity, owned deferral/reclaim, historical receipt replay, wrong
layout before owner callback and absent-decision checks on a private
SQLite backup only. The synthetic historical receipt and generation
probe are confined to that copy. This is not a full real manifest
delivery exercise. The C code remains uncompiled and unexecuted in
this workload. A separate local strict C/SQLite experiment verified
BEGIN/BEGIN IMMEDIATE transaction states, shared-file writer BUSY,
uncommitted update isolation and rollback visibility. All 57 distinct
non-transaction SQL literal groups in the modified legacy headers
remain present unchanged (source comparison, not semantic proof).

Remaining: compile the complete detached probe and exercise on an
actual prepared catalog; exercise full stage/manifest publication and
fault/restart paths; route further recurrent/scheduler lanes and
foreground readers explicitly; complete source-role dependency
inventory and other readiness predicates. The experimental adapter
revalidates the catalog repeatedly for correctness-first development;
this is not a proposed hot-path performance policy. No production
scheduler enrollment, resource improvement or topology equivalence
has been established.

### Detached recurrent and foreground extension (Audits 737–760)

The experimental single-file path now includes real episode ingestion and consolidation receipt creation under explicit layout binding; exact owned-claim checks bracket source processing and publication, with receipt commit before later acknowledgment. Foreground adapters cover turn publication/reactivation, workspace submission/retirement/resolution, and mutable-cue refresh. Attention, prospective triggers, hypothesis/association discovery, and change-journal delivery use validated shared-file transaction ownership. Thread reconciliation retains WAITING-only behavior. Source scanning, append-feed selection, gap repair, and finite queue/receipt visits reuse existing algorithms and preserve durable admission-before-checkpoint and repair-receipt boundaries.

The detached cooperative scheduler covers nine lanes (maintenance, attention, prospective, hypothesis, association, refresh, feed, gap, extended delivery), with maintenance sublanes and four independent disposable delivery sweep slots. It borrows fixture readers and an explicit fixture owner, does not acquire a native production lease or start a worker, and is not a production scheduler replacement. Concept selection, classification, ordinary knowledge intents, formation, history/inventory, foreground context assembly and production enrollment are still open.

Readback at 18744400c7fa32ecd507705d42f28aaaf237e593: 26 commits ahead of Audit 736, zero behind, 23 changed files. Source-string comparison retained all 119 SQL literals/groups counted per modified legacy header (16 headers; excludes transaction strings). A local strict C11 SQLite seam using manually transcribed queue visit helpers and scalar helper passed shared snapshot, legacy transaction refusal, arrival exclusion, disappearing tail, state rounds, idle and null-cursor cases. This is not an exact checkout build. The expanded detached binding probe includes scheduler initialization, yield, empty discovery and durable zero-range scan attachment checks; these definitions remain uncompiled/unexecuted.

Next: obtain an exact checkout, compile the actual fixtures, assemble a sealed prepared full role set and exercise the real detached probe; inspect trigger/view/statement dependencies and full native-reader, claim, gap, replay, scheduler and fault paths. In particular, review whether the boolean exact-gap helper conflates SQL failure with absence in the detached boundary. Finish all missing lanes, complete the four-file topology and compare equivalent workloads before any production decision. Repeated full catalog binding validation is an unmeasured cost. No full R2 launch, migration, main merge or resource equivalence claim.

### Prepared catalog and isolated delivery evidence (Audits 761–768)

The real scheduler initializer produces 45 workspace tables, 4 queue tables,
and 53 index tables. The three catalogs have 174 triggers, 133 foreign-key
edges, 757 compiled trigger read/write edges, and no views. The detached
assembler preserved those edges after normalization, plus two layout metadata
tables. There were no compilation failures, unresolved accesses or unobserved
programs in this catalog. The separate synthetic assembler test covers views,
generated columns, hidden rowids, trigger ordering and AUTOINCREMENT state.

The cumulative manifest header, source, page and immutable operation identity
tables are independently owned by workspace and index. So is the audit epoch
table. The assembler assigns each to the existing role namespace. SQLite
rewrites local foreign keys and trigger bodies on private clones. The three
cumulative identity trigger names are also role-local. Detached concept page
reads and adoption/result readback use explicit role bindings. Extended delivery
uses the index audit epoch, including its identity epoch at scope zero. The
workspace audit epoch is reserved for workspace traversal and attribution.

The executable fixtures exercise a populated concept page, a populated hypothesis
page, missing versus failed gap reads, and admission of the actual repaired
turn. A denied queue acknowledgment leaves the exact episode receipt available
for replay. An alternate owner cannot release or process the active claim.
A changed native turn supersedes the old attempt and cannot publish its receipt.
The real 53-root compatibility fixture supplies a pending accepted manifest
with a verified workspace stage. On a disposable assembled copy, transfer,
independent destination verification, native reobservation, resetting the
disposable sweep, result/proof publication and exact later acknowledgment all
complete. That gate does not create the exported workspace stage on a
single-file scheduler, exercise four simultaneous delivery slots, or enroll
native production ownership.

### Binding validation microbenchmark

Read-only on the same prepared schema and lineage, five alternating rounds of
500 warmed binding validations were timed with CLOCK_MONOTONIC. The detached
binding checked its independently supplied full physical catalog hash on each
iteration. The baseline called the actual three-connection binding snapshot.
Tracing was enabled on a separate 20-iteration warm-up per topology and disabled
during timings. On this executor with GCC 15.2.0, SQLite 3.46.1 and OpenSSL
3.5.5, the median round means were 183.819 microseconds for the three-connection
binding and 1293.037 microseconds for the detached binding. The ranges were
166.146–247.929 and 1134.425–1403.309 microseconds respectively. SQLite traced
17 and 19 statements per validation. These two paths validate different
physical contracts, so the figures describe current validation overhead only.
Measure end-to-end behavior and contention before changing either contract.
In particular, any proposed cache must preserve rejection of changed schemas,
role lineage, connection attachments and temporary schema changes.

### Four-file dependency probe

For a hypothesis about splitting the current index, retain the 15 tables below
on the episodic side and classify the other 38 current index tables as
knowledge. This partition is an input to the inventory probe and does not
select a production layout.

    ci_change ci_change_meta ci_consolidation_meta ci_episode ci_member
    ci_owner_probe ci_ref ci_runtime_set_v1 ci_source_revision ci_turn_feed
    ci_turn_gap_progress ci_turn_receipt ci_turn_scan ci_turn_scan_gap
    ci_turn_scan_queue

The prepared index has 15 cross-file FK edges in this split, all to ci_ref,
and 79 compiled cross-file trigger accesses. The FK sources are relation,
candidate (including evidence and cues), basis reaffirmation, history rotation,
inventory (including native inventory), and knowledge result source tables.
The trigger crossings originate in ci_ref, ci_owner_probe, and
ci_source_revision. They read knowledge membership and update knowledge
audit, history, or inventory epochs. No schema programs were unobserved in this
probe. Application statements still require tracing. Direct reference joins
include candidate, concept sources/review, formation result, history reduction,
inventory, knowledge result, and native relation paths.

The first four-file design obligation is an explicit canonical-ref projection
and invalidation receipt. Retain the episodic ref and native identity as the
authoritative anchor. Preserve complete (generation, owner, native ID) and
revision/observation evidence at the destination, with an atomic local receipt,
before acknowledging upstream delivery. Reserve a new placement and version
contract before permitting index-side SQL to consume such a projection.
Make owner/revision invalidation a durable source-ordered handoff. Candidate,
history and inventory reads need a measured behavior while an invalidation is
pending or the projection has been rewound. Verify duplicate delivery, native
generation change and process interruption at each local commit. These are
design requirements drawn from the crossing inventory. Equivalent four-file
operation and resource comparisons remain open.

### Explicit detached selection and scoped proof preparation (Audits 770–778)

The shared-file experimental selector now prepares the actual saved concept
checkpoint, both traversal cursor families, current scoped source inventory,
extended aggregate and membership/rank proof pages in one validated write
snapshot. Workspace audit epochs are read from the workspace namespace;
catalog and identity epochs come from the index namespace. New shared proof
domain tags prevent an imported legacy cached proof from being treated as
an independently checked shared-file proof merely because numeric epochs
and schema versions happen to coincide. Original public legacy functions
retain their original proof domains.

The bounded disposition rebuild and gap/root/rank pages reuse existing
ledger and canonical membership algorithms. Incomplete proofs can commit
their checked prefix, but no incomplete selection is returned. A changed
catalog after an extended plan is obtained requests retry rather than
silently substituting a nonextended plan. Exact checkpoint and workspace
epoch are revalidated on partial and complete preparation commits.

The detached explicit selection adapter in
tests/r2_ci_single_file_selection_experiment.h carries the external layout
expectation and selected checkpoint. Owner and exact revision callbacks run
outside the derived transaction; the callback-facing layout predicate
revalidates the selected checkpoint, traversal positions, workspace epoch
and applicable index membership scopes in the subsequent transaction.
Final refresh and payload delivery recheck the selected version. A terminal
thread, changed checkpoint or revision cannot authorize old content.
This is registry-only explicit selection, matching the legacy explicit
API; shared scheduler queue feedback and reasoning writes are not yet
adapted. No autonomous thread resumption is enabled.

The prepared binding probe has new regression definitions for incorrect
layout before native access, generation mismatch, terminal selection
invalidation, resolved payload retrieval from actual disposable native
records, changed-source rejection and unchanged queue count. These
definitions and the new headers have not been compiled or executed here.
The branch comparison before documentation was 14 commits ahead, zero
behind, nine changed files. Source-text comparison retained all 43
original SQL literal groups counted across the seven changed legacy
headers. Local environment inspection still found no github.com DNS
resolution and no libpulse pkg-config entry; there is no local exact
checkout. Prior Audit 769 build/fixture evidence remains historical,
not evidence for this head.

Next: compile the new exact-head fixture, exercise actual extended
selection with populated ledgers and proof restart/invalidation, adapt
r2_ci_extended_audit_begin/current and the durable cursor, then native
manifest export and detached stage creation. Selection feedback,
reasoning/classification, ordinary knowledge writes, formation,
history/inventory, foreground context and four-file parity remain
open. New proof scopes and repeated full binding validation have not
been benchmarked. Production still uses the original three-file path.

### Shared-file extended audit, manifest and offer (Audits 779–789)

A completed assessment/synthesis chain can now be audited in a caller-owned
shared snapshot using the original assessment, canonical membership,
role-mask, revision and synthesis checks. Each durable visit reconstructs
the current completed chain. The workspace audit epoch is independent of
the index candidate/identity epochs. The shared cursor uses a distinct
hashed lookup key and proof domain without modifying the semantic session
seed, so imported legacy progress is a miss rather than shared acceptance.
Cursor write, exact readback and revalidation of both logical roles are
within the same transaction.

The detached stage builder reconstructs the manifest from the completed
audit at every visit, creates the workspace-role header, emits one actual
catalog/synthesis frame, and independently replays the sealed stage.
Reconstruction after a stage write must reproduce the original manifest
identity. Fixed the empty-stage extent predicate: a position-zero stage
requires actual absence of frames; a declared nonzero tail still requires
the exact positive tail, and stray zero/negative or extra rows fail.
The existing stage/transport wire format is unchanged. Newly audited
shared manifests have a distinct transport digest; old stages and pending
decisions remain available for exact historical replay.

A detached metadata-only offer requires a completed explicit selection,
current checkpoint and review, eligible independently verified stage,
no current adoption and no pending decision ownership. The original
scheduler pending predicate is reused byte-for-byte. An already accepted
extended decision after the same synthesis tail suppresses a new offer
even if migration changed its manifest digest; this deliberately
conservative experimental policy does not alter legacy offer behavior.
No reasoning or knowledge decision is written by these new operations.

The compatibility fixture now defines a re-audit/rebuild of the actual
prepared 53-root semantic ledger with its original pending decision,
audit-write and first-frame failure injection, independent replay and
duplicate-offer refusal. Those full C fixture definitions have not been
compiled or run in this environment. Local strict C11 component seam
(manually transcribed extent function and actual extent SQL) passed nine
checks, also with ASan/UBSan and leak checking disabled. An isolated
SQLite 3.46.1 experiment passed the pending-ownership and synthesis-tail
SQL checks. These do not establish full runtime equivalence. GitHub
comparison before documentation: 12 commits ahead, zero behind, eight
changed files; all 30 original non-transaction SQL literal groups counted
across six modified legacy headers retained, including the moved query.
Local DNS and missing libpulse remain checkout/build limitations.

Next: compile current actual headers and fixtures, exercise complete
extended selection/audit/stage/offer against prepared snapshots (including
positive offer before any decision and invalidated proofs), then wire
explicit reasoning receipt/checkpoint, classification, ordinary knowledge
intent and formation/history/inventory/context paths. The detached offer
is not yet authorized for reasoning save, nor enrolled in production.
Measure binding and write contention before topology selection; four-file
parity and integrated acceptance remain open.

### Detached reasoning publication and decision delivery (Audits 790–804)

The single-file experiment now connects the selected native evidence to
an explicit reasoning decision and commits the thread CAS, review
checkpoint, reasoning receipt, ordered source slots, attention traversal,
assessment/synthesis and optional knowledge intent in one write
transaction. Native payload validation is outside that transaction.
Selection, pending decision ownership, complete review, actual cumulative
and extended plans and offered seal are rechecked before the write.
The post-write binding uses physical/logical roles rather than the old
selection version (which deliberately advances). Legacy reasoning APIs
retain their original namespace through the default append context.

Workspace disposition mutations and cumulative manifest writes now have
explicit role-local paths. Shared classification and ordinary knowledge
delivery retain the original result-before-acknowledgment boundary, even
though the two logical roles occupy one physical file. Exact pending
receipts/operations bind source observations, and terminal acknowledgment
checks the original identity before and after the state update. A
committed historical result can be acknowledged without another native
read. Cumulative delivery retains a disposable bounded dependency sweep;
a complete result still requires actual current registry/manifest checks.

The experimental cooperative scheduler has twelve lanes including
classification and ordinary knowledge. Its finite visit cursors,
pre-operation yield restoration and progressing cumulative sweep policy
reuse existing scheduling semantics. These paths deliver explicit
decisions only, not autonomous inference. Formation, history/inventory
processing, complete reasoning input/context construction, production
enrollment and four-file equivalence remain open.

The updated private-copy regression defines an actual selected native
classification, denial of receipt insertion with exact old checkpoint
preservation, denial of acknowledgment after destination publication,
and historical replay without additional native reads. The fixture and
new headers have not been compiled or executed in this workload. The
branch comparison at 67285f52e9254a9895b2dd745898c43d5148dcb7 was sixteen
commits ahead, zero behind, eleven changed files and no removals.
This is repository/source evidence, not current-head acceptance.

Engineering choices: retain separate result/acknowledgment commits in
the experimental single-file layout to preserve known replay semantics;
use role-local fixed INSERT statements for cumulative manifests;
strengthen ordinary knowledge acknowledgment to compare all persisted
operation fields before and after updating state. The last change also
applies to the legacy wrapper. The new scheduler policy remains
experimental; resource and contention costs have not been measured.
Next, compile and exercise the current exact-source fixtures, cover
ordinary/cumulative knowledge delivery failure, restart and mutation,
complete the reasoning-input and formation/history/inventory/context
paths, then implement comparable four-file delivery and resource
evaluation. No production enrollment or live machine execution.

### Detached formation and historical maintenance (Audits 805–818)

Formation offer admission and terminal acknowledgment now have
caller-owned queue transactions with an explicit identity reader.
The same original formation input and result paths accept a validated
logical index binding. Candidate creation, original endpoint receipts
and comparison-cue publication share the destination transaction.
An explicit decision requires a fresh reread of both native utterances;
a committed historical result can be acknowledged without rereading
them. No classification or learned relation follows automatically from
candidate creation. The separate result-before-acknowledgment boundary
is intentionally retained in the shared physical file.

History pages can be read within the shared snapshot. A native history
scan pins the original classification row and coverage cursor across
owner callbacks, advances one historical row and commits its counters
against the exact captured pass. The complete observation remains
coverage, not semantic acceptance. Whole-history reduction uses the
current epoch and exact window before publication. Inventory catalog
construction and native validation now use explicit logical-index
binding, retaining the original frozen catalog, membership checks,
and bounded source/validation steps.

The detached scheduler now has fifteen enumerated lanes, including
formation, history and inventory. Formation yields actual request-local
input for explicit acceptance; it does not invoke a model. History and
inventory retain independent finite candidate rounds and the original
900-second revisit rule. Remaining integration includes real reasoning
input assembly and parsing, foreground context, any outstanding cue
reconciliation and automatic formation admission, and complete
production-equivalent dispatch. No topology has been selected.

The private-copy fixture defines repeated formation admission, refusal
to acknowledge without an actual result, yield before source I/O,
candidate rollback on denied result insertion, and replay after a
failed queue acknowledgment. None of these updated C fixtures have
been compiled or run. Local getent hosts github.com returned no
address; no checkout was present at the inspected locations and
pkg-config reported libpulse missing. GitHub comparison before
documentation: 14 commits ahead, zero behind, 12 changed files, no
removed files. A source-text comparison counted 46 original
nontransaction SQL literal groups across eight modified legacy
headers; all 46 remain. This does not establish behavioral equivalence.

Next: compile the exact branch, verify the existing and new detached
fixtures against prepared real-role snapshots, finish reasoning input,
foreground context, cue maintenance and admission parity, then build
and compare the four-file alternative on identical workloads. Do not
treat these experimental adapters as production enrollment or final
acceptance. No physical R2 execution or deployment.


### Detached reasoning-input construction and comparison reconciliation (Audits 823–830)

The shared-file experiment now supplies the original bounded reasoning
utterance collector with storage-specific exact-payload and observed-gap
callbacks. The legacy entry point uses adapters to the original calls;
slot ordering, gap distinction, six-read cap, three-slot cap, synthesis
slot limit, source admissibility and the JSON encoder/parser remain
shared. The detached adapter validates the selected checkpoint and reads
the cumulative/extended plans in one derived snapshot, releases it for
native reads, and revalidates the plans and role-local adoption offers in
a second snapshot. Gap advancement has a shared workspace audit namespace
and does not create a fictitious reasoning checkpoint.

The explicit parsed-result entry point accepts the retained actual input,
checks its selected source positions, receipts and exact bytes, rechecks
the plans and offered seals, then uses the existing atomic reasoning
checkpoint/receipt save. No model invocation is introduced by this entry
point. Additional native rereads and full binding checks are conservative
experimental costs and have not been measured.

Comparison reconciliation uses the original SQL with an explicit logical
index binding at each owned transaction boundary, keeping the global
visit commit distinct from the candidate evidence commit. The new
detached cue lane is the sixteenth enumerated scheduler lane. Existing
lane numeric values are unchanged. Regression definitions use the actual
prepared-role binding fixture for yielded input, exact encoded slots,
invalid output, failed receipt write, successful explicit classification,
stale checkpoint rejection, cue lane yield and round wrap.

All new C definitions remain uncompiled and unexecuted. The local
environment still fails GitHub DNS lookup and lacks libpulse.pc; no exact
checkout is available. Source comparison at Audit 830: eight commits
ahead, zero behind, six modified source/fixture files, +400/-64; all
36 counted original cue-reconciliation SQL string fragments retained.
This is not acceptance of full single-file equivalence. Foreground
context assembly and automatic formation admission parity, populated
cue reconciliation and extended input/gap/offer runtime regression,
equivalent four-file implementation and matched resource evaluation
remain open. Production remains on the existing topology.


### Foreground context and formation admission (Audits 831–843)

The detached counted-cue path now uses the original foreground concept
selection, including role-local review/adoption and extended result
readback, both bound snapshots and fresh native source checks. The
original foreground text formatter is shared with the legacy caller
(exact formatting body retained; portable two-pass vsnprintf replaces
GNU asprintf). Native cue selection, digest freshness, committed-turn
bounds and first-delivered relation feedback also use the same helpers.
The detached admission consumes the caller's actual committed native
turn ID and observed bounds after rechecking the retained cue; the native
commit remains independent and no model inference occurs in admission.
The new prepared-role C regression definitions cover context freshness,
stale cue rejection, wrong layout, exact repeated admission, uncommitted
turn bounds and first delivered feedback. They are not compiled or run.
This advances foreground source parity, not a verified full single-file
runtime or a new production selection.

### Four-file projection foundation (Audits 844–848)

The existing ci_change journal is deliberately a notification stream:
it captures owner insert and selected status/generation changes, plus
revision insert and selected status/revision/digest changes. It is not a
replication log: ci_ref rewrites/deletes, registry deletions, observation
counter rewinds and other exact row changes required by the original
knowledge invalidation triggers are not all represented. Do not use it
as the sole source for a four-file reference projection.

The new detached Python seam captures the complete typed old/new
images of ci_ref, ci_owner_probe and ci_source_revision in an ordered
append stream in the same SQLite transaction as each source mutation.
Its stream identity is independent of workspace, queue, target and
journal. It validates exact schema definitions for the capture/guard
programs, requires recursive triggers on the owned source connection,
checks event sequence/tail and canonical row types, and rejects
malformed prefixes instead of advancing them. It is an isolated
experiment on private clones, not a change to the production journal.

The second module pins the canonical schema/row digest at an explicit
zero-event seed cut. The target must be an independently prepared clone
of those exact canonical rows with a separate experimental knowledge
application ID and token. The local target transaction verifies the
before-image, applies the exact row with its source-assigned identity,
writes a digest receipt, advances its cursor and rechecks the row after
receipt/cursor writes. Source acknowledgment occurs only after an
independently committed matching destination receipt. A one-event
destination lead is replayed without another mutation. A target rewind,
wrong identity, missing receipt, divergent before-image or dependency
constraint failure is blocked. A bracketed complete canonical row hash
comparison at an acknowledged cut is a detached observation, not a
globally atomic read.

Local test command (only the isolated source-row and two-file seams):

    python3 -m unittest -v r2_cognitive_projection_experiment_test r2_cognitive_projection_delivery_experiment_test

Result: 13/13 passed (five capture and eight delivery tests). The four
tested local files were independently matched to their GitHub blob
identities: 04805d1e3f5b361c50e3b6b4ca9a9684c96e0a50,
e82b8829c7a54e63aa4ba371d55e060b3adc2869,
9f6d3cd87fbbcbb1885e2de52865365000dda6e0,
f5ac07d309cded0d34e352d968eba76070d9a2b9.
These tests use the three canonical source row definitions transcribed
from their existing C initializers and a minimal role witness fixture.
The delivery tests use two actual private SQLite files and close/reopen
both connections across the result-before-ack boundary. They are not a
complete prepared index catalog or the full four-file acceptance suite.

Unresolved design requirements before knowledge consumers are enabled:
- Capture original source transaction groups, not just individual row
  events. A group boundary must be committed with the source changes;
  apply all members and their invalidations atomically on the knowledge
  side. A partial event prefix must not become current semantic input.
  Current per-event prototype assumes exclusive detached target ownership.
- Explicitly route all source writers through the grouped capture owner
  (including recursive-trigger contract) and prevent independent reference
  allocation in knowledge. Identity rewrite/delete and REPLACE need exact
  cross-role constraint policy; currently a destination FK failure blocks
  delivery, not a solution to the original atomic constraint requirement.
- Assemble the actual prepared 15/38 partition with canonical projections,
  assign all 79 crossing trigger accesses to local invalidation programs,
  seal each complete catalog, and preserve the 15 reference FK edges.
  Verify trigger ordering, operation grouping, epoch semantics and
  source/target initialization and restore failure windows. Retain
  independent source and knowledge role tokens and cursor digests.
- Establish a semantic current-read/write fence using source head and
  knowledge projection state; the detached caught-up observation alone
  is not a cross-role authorization. Avoid holding native owner callbacks
  under a derived write transaction.
- Then adapt actual C statements and foreground/background delivery paths,
  verify full single-file and four-file semantic equivalence, and measure
  identical workloads. Existing repeated schema validation, whole-prefix
  receipt counts and full-cut digests are conservative unmeasured costs,
  not selected production policies.

No exact repository checkout or C build was available in this workload;
GitHub DNS and libpulse.pc remain absent. Source-only C changes and all
earlier outstanding fixtures require exact-head acceptance. The original
three-file runtime remains selected by default, with no migration or
physical R2 execution.

### Grouped projection and detached prepared split (Audits 849–854)

The Audit 848 GitHub tree was reconstructed and matched in full. Both
strict C link modes built, with 4/4 assembly tests, 8/8 topology tests,
and 55/55 detached C fixtures. The actual native preparation entry
point and the populated 53-root compatibility seed furnished the
prepared binding and transfer fixtures. The full integration workload
and behavioral equivalence remain open.

The experimental split captures ordered source transactions under a
single writer, seals the boundary and member digests within the source
commit, and applies the group and receipt atomically in knowledge.
Source acknowledgment remains independent. The query-only detached
reader holds a source writer reservation while reading the matching
acknowledged knowledge snapshot. It refuses lag or divergent rows.

SQLite REPLACE needs its statement boundary. Reading only the resulting
delete and insert caused a foreign-key failure when the original
statement kept the referenced ID. Even if that intermediate FK check
were deferred, the original BEFORE INSERT trigger needs the old conflict
row to invalidate its inventory. The typed operation records and
validates its span within the group and executes one original-form
replacement. It also preserves the original cascading deletions.

Reference edits can use a rollback-only target preview on a verified
current cut before source commit. The source writer remains reserved
first, then the knowledge writer is reserved through the source commit
attempt; publication and acknowledgment remain separate. Immediate
and deferred target FK refusals reject the source group before commit.
The preview temporarily runs the original triggers with the destination
data. Its write, lock time and whole-cut verification costs require
measurement. It relies on routed writers and local transactional
SQLite effects. Future C code must enforce these same contracts.

The actual prepared 53-table index now assembles as 15 episodic tables
and 38 knowledge tables plus three knowledge mirrors. The role assembler
preserves explicit DDL, row identities, AUTOINCREMENT high water and
relative trigger order, and verifies compiled FK and trigger edges.
All 15 FK edges are local to the knowledge ci_ref mirror. All are
NO ACTION on update. On delete, ci_inventory_source.source and
ci_inventory_native_source.source cascade and the other thirteen
retain NO ACTION.

| Relocated triggers | Crossings | Original knowledge dependencies |
|---|---:|---|
| ci_hist_epoch_v2_owner_{delete,insert,update} and ci_hist_epoch_v2_ref_{delete,update} | 20 | History epoch and barrier |
| ci_hist_epoch_v2_revision_{delete,insert,update} | 18 | Candidate evidence, candidate epoch and history epoch |
| ci_inventory_revision_{delete,insert,update} | 21 | Candidate endpoints/cues, history epoch and inventory extra epoch |
| ci_ref_audit_{d,i,replace_i,u} | 14 | Extended audit epoch and inventory membership |
| ci_owner_probe_audit_observation and ci_source_revision_audit_observation | 6 | Extended audit epoch for observation rewind |

The populated prepared split matched the original index for a refused
dependent DELETE, permitted same-ID REPLACE, owner observation and
source revision updates/rewinds, five history/inventory/audit witnesses,
and reference/inventory membership. Projection tests passed 29/29.
These are detached split checks. Source writer routing is experimental,
knowledge write freshness and durable full-role identity enforcement
are open, the four-role application is not connected, and complete
matched semantic and resource evaluation has not started. The
three-file topology remains the default.

### Paired role binding, recovery and native statements (Audits 855–862)

The detached format-3 split binds an independent placement token and
each role's full physical catalog, including relative trigger order on
each table. The manifest is published after both SQLite placements
are committed and checked. Reopened operations verify the external
witness, role-local identity, cursor lineage and expected catalog.
Missing, swapped and unrelated stores, restored old target cursors,
modified DDL, and unchanged DDL reordered within a table are exercised.
Earlier detached split formats require reassembly. The live three-file
schema has no format change.

The enclosed knowledge write reserves the source before reserving
knowledge. Both canonical states and source/target receipts must name
the same acknowledged cut before and after the write. Protected mirrors
can change only during the projection apply or preview on the owned
connection. Candidate registration now has a native projected-reference
entry point that reuses the legacy idempotent SQL and verifies already
allocated endpoint IDs. Ref allocation remains source-owned. The
fixture also runs the real C owner and revision publication SQL in one
group. R2's live scheduler and subsequent classification/cue paths
retain the original topology and need split-specific orchestration.

Prepared process tests cover six interruption scenarios across DELETE
and WAL. They kill the fixture process during a source group, before
knowledge commit and after knowledge commit before source ACK. An
offline pair checkpoint closes around one acknowledged cut, hashes
both standalone images, and restores the caller-selected cut into a
new private directory. Missing ACK, a different cut or changed bytes
reject that operation. It covers the two prepared index databases.
Workspace, queue, native evidence, power-loss behavior and production
installation/rollback are separate acceptance work.

### Native evidence, formation and reasoning delivery (Audits 863–869)

The prepared knowledge writer now exercises R2's classification,
formation, cue reconciliation and retained reasoning C statements.
Classification validates the original quote's source and root receipts
and can retry a missing mirror ID without allocating it. Formation
validates both retained endpoint receipts, preserves the original
observation/quote spans, and commits the proposal (including a deliberate
no-proposal result) and original comparison cue in one knowledge
transaction. An independent queue acknowledgement requires that exact
committed receipt. Cue visits remain separate from evidence publication:
missing historical refs roll back materialization and event-cursor
progress without starving later candidates.

Owner/revision readers can prepare an observation with no derived write
held, then compare the exact prior receipt and store under the authority's
grouped writer. An intervening same-counter digest change was rejected
and an earlier owner write in the attempted group rolled back. At
equivalent cuts, the original and split indexes generate exactly the
same populated concept-review fingerprint.

Production, detached single-file and detached projected classification
now share the observed-receipt application logic. The projected path
checks the same retained ordered basis, review digest and selected cue.
A changed unclassified source makes the outcome obsolete. Workspace
acknowledgement uses the original receipt and the independently
committed classification. The prepared workspace and queue tests
exercise denied acknowledgement and exact replay without duplicate
outcomes.

These are explicit detached transaction adapters on prepared databases.
The live scheduler still owns three role connections and does not route
this split through its lanes. Coordinated restore of the workspace,
queue, episodic index, knowledge index and native evidence, equivalent
resource workloads and release acceptance remain outstanding.

### Phase G acceptance evidence ledger — 2026-12-14, Audits 870fa–870fi

The earlier eight-item source milestone count (7/8) is too coarse to
show work within the remaining milestone. Keep the original denominator
for historical comparisons, but track the following fixed acceptance
subgates individually. A scoped pass means the stated detached component
was executed, not that the whole production architecture passed.
Partial means earlier evidence exists but the complete gate is open.
No percentage of live release readiness is inferred from these rows.

| ID | Acceptance subgate | Status and evidence |
| --- | --- | --- |
| G01 | Legacy/disabled first-install and rollback on exact executable builds | Open; latest build and restart evidence required (V38/V39). |
| G02 | Complete current schema inventory and ownership/dependency analysis | Partial; earlier detached inventory and mapping exist; refresh against the exact candidate. |
| G03 | One-file role identity, namespace, transaction and disabled-mode equivalence | Partial; earlier detached adapter evidence; full executable equivalence open. |
| G04 | Four-file identity, projection, ACK and invalidation equivalence | Partial; detached prepared adapters and earlier scoped tests exist; latest complete build and semantic suite open. |
| G05 | Paired-index checkpoint publication and restoration | Scoped pass: 32/32 DELETE/WAL cases, actual SQLite backup/copy, locks where applicable, hashing and atomic no-replace publication; fixture semantic predicates substituted; additionally 870fo exercises the actual projection validators. |
| G06 | Declared four-role plus native fixture checkpoint and restoration | Scoped pass: 26/26 DELETE/WAL cases, actual backups, directory locks, exact selected seal, integrity and publication; synthetic native schemas; 870fo additionally exercises actual projection/cut/role/manifest validators without substitutes. |
| G07 | Restore original C-generated pending state, then full installed native set | Open; original C semantic restore driver committed in 870fi, unexecuted; all-five-native real-schema migration and continuation still required. |
| G08 | Matched native corpus and model-boundary semantic equivalence across layouts | Partial; prior detached exact receipt and concept-review evidence does not establish complete executable equivalence. |
| G09 | Interruption/restart at every durable handoff | Partial; prior six projection interruption scenarios and current publication refusal cases; full runtime and power-loss behavior not established. |
| G10 | Explicit physical-file resource observation | Scoped pass: 10/10 unittest methods (five existing, five new); actual one-, three- and four-file WAL fixtures, apparent/allocated bytes and alias refusal; three further identity regressions passed in 870fm. |
| G11 | Repeated matched workload, resource and accuracy comparison | Open; corpus/model-control receipts and revision-pinned V40 entry point added in 870fp–870ft, with nine focused tests passed. Actual equivalent executable results required; no topology selected. |
| G12 | Authorized layout selection and final machine acceptance | Deferred; only after preceding evidence and creator authorization (CI23); no physical deployment. |

Current subgate evidence: three scoped passes, five partial, three open,
one deferred. This is a count of this ledger's evidence statuses, not
an overall completion percentage. The three scoped passes were achieved
in Audits 870fa–870fh; G07 has a new integration driver but no pass yet.

The detached checkpoint utility retains an acknowledged projection cut,
pending workspace/queue data, independently supplied placement manifest,
explicit native database inventory and native witness. It uses the
existing cooperating directory-lock and read-only backup helpers.
A verifier must accept the private stage and leave its sealed bytes
unchanged before publication. The selected receipt includes exact
file hashes; a newly self-consistent tampered receipt does not replace
the caller's selected seal. No production backup format, live topology,
native ownership or scheduler activation changed.

The explicit physical-layout observer preserves the existing three-file
default. One-file and four-file maps are opt-in; paths and inode aliases
are rejected, and different role field sets cannot be differenced.
Callers must retain the same path map for a given measurement interval.
This is instrumentation verification, not comparative performance data.

Next executable gate: compile the original semantic seed and prepared
auxiliary binding fixtures, run
`tests/r2_cognitive_prepared_set_checkpoint_runtime.py` against them,
then execute the complete matched migration/restore and workload suite.
Full repository checkout/build and host acceptance remain unavailable
in the current environment.

### Follow-up evidence — 2026-12-14, Audits 870fl–870ft

Resource observation now identifies the exact workspace directory incarnation,
role-to-path mapping and process PID/start tick. The drain observer rejects
foreign or malformed samples before mutating accepted progress; identities
are not numeric resource peaks. Three focused regressions passed.

The coordinated checkpoint's original generic read-only connection did
not enable the foreign-key and recursive-trigger settings required by the
actual projection identity validator. The earlier synthetic predicate tests
missed this incompatibility. The corrected connection verifies query-only,
foreign-key and recursive-trigger settings before starting its snapshot.
The original adapter failed the actual validator in both journal modes.
The corrected implementation passed 20/20 scoped cases across DELETE/WAL
using real grouped projection, role enrollment, cut, receipt and manifest
validators, paired and coordinated backup/restore, exact replay and
rejection of byte-consistent but semantically inconsistent target clones.
Workspace, queue and native payload schemas remain synthetic, and this is
not the original C-generated restore gate (G07).

V40 now retains per-cohort exact content multisets (including duplicates),
separate native identity receipts, ordered actual foreground model-control
and supplied-context hashes, and executable hashes. Differences in corpus
or request controls are reported and reject a matched comparison without
discarding results. Six receipt tests passed. These checks are necessary
but insufficient for accuracy or semantic equivalence. Independent fixture
allocations need not use the same native IDs; identity receipts are never
substituted for R2's native identity or revision.

The revision-pinned V40 wrapper archives a selected local commit and runs
the driver from that archive, records its archive/driver hashes and basic
host metadata, and preserves nonzero exits and unparseable output. Three
tests using actual temporary Git repositories and synthetic child drivers
passed. For an available complete checkout, an explicit entry point is:

    python3 tests/r2_cognitive_reproducible_workload.py --candidate HEAD -- --help

Supply the actual workload options after the separator for a measured run.
The existing mixed driver is disabled/three-file only. No complete V40
workload, alternate-layout executable equivalence, current C fixture build
or installed-set restore was executed in this audit. G05/G06/G10 evidence
is stronger, but the fixed ledger counts remain three scoped passes,
five partial, three open, one deferred; G07/G11 remain open.

### Executable acceptance routing — Audits 870fw–870gh

The existing native fixture runner previously treated prepared C entry
points as standalone executables even when they required prepared files,
external placement manifests, or a semantic seed. The new explicit plan
registers every prepared driver and C argument contract, compiles shared
dependencies once, and separately records compilation failure, blocked
jobs, execution failure and pass. Unknown argument contracts or missing
drivers refuse the plan. The original single-file assembly/semantic
driver is now invoked as an isolated child. The original C-generated
coordinated restore driver and direct knowledge receipt replay are
registered; the latter adds 48 planned replay checks using bounded and
cumulative original-intent seeds. These C-dependent checks were not run.

Current tree inventory: 99 C runtime entry points, one preparation helper,
36 prepared Python drivers, 99 execution jobs (one replay entry point is
covered within its knowledge-lane job and one checkpoint job reuses
existing binaries). Inventory/dispatch verified against the exact filename
list and inspected main/driver signatures. Eleven runner regression
methods passed using actual compiler/child processes and synthetic
fixtures; the existing exact rollback C fixture was compiled and its 64
SQLite cases passed again through the runner. These are not 99 completed
execution jobs. Inherited Python optimization and C NDEBUG settings no
longer silently disable assertions in this runner. The pinned V40
wrapper also clears PYTHONOPTIMIZE; its three existing tests passed again.

An independent cut verifier corrects a second test defect: full
enrollment uses independently allocated projection tokens, whereas
previous fixture digest checks used fixed synthetic tokens. Eight
original-enrollment drivers now verify the external identity and complete
acknowledged group chain using their own manifest binding. Synthetic
fixtures retain the existing fixed-token digest wrapper. Two new
journal-mode regressions passed using actual Python enrolled group,
reference replacement, receipt and acknowledgment logic, rejecting
foreign bindings and an altered target cursor. The prior fixed tokens
do not match the real enrolled group digest. No original C full-graph
driver acceptance is inferred.

For a complete checkout, inspect and execute detached jobs explicitly:

    python3 tests/run_cognitive_runtime.py --list
    python3 tests/run_cognitive_runtime.py --compile-only
    python3 tests/run_cognitive_runtime.py --only cognitive_prepared_set_checkpoint_runtime
    python3 tests/run_cognitive_runtime.py --only cognitive_single_file_binding_runtime
    python3 tests/run_cognitive_runtime.py

These commands address fixture execution and preserve the live R2
installation. Actual installed-set migration, current complete schema
inventory, native C integration and matched executable resource
comparison remain open. Ledger counts remain three scoped passes,
five partial, three open, one deferred.

### Coordinated restore continuation — Audits 870gk–870go

The original C-generated checkpoint driver now captures four durable
extended-operation boundaries (accepted decision, partial transfer,
sealed/verified stage, committed result before independent workspace ACK)
in both DELETE and WAL modes. Each boundary retains one immutable
original-C seed and independently assembles both journal variants. The
original six-case checkpoint/refusal coverage expands to 28 planned
cases: 24 capture/restore/refusal cases and four matched post-restore
continuation cases. The latter exercise the sealed-stage and
result-before-ACK boundaries using the actual prepared extended C lane
on the retained working copy and restored working copy, never on the
sealed checkpoint. Match operation identity, result, proof, ordered
observations, acknowledged projection cut and returned native-read
counts; repeat the operation with zero native reads and no changed
result or cut. At the committed-result boundary the original proof and
result must remain unchanged even on the first ACK attempt. Compare
native logical images, placement witness and manifest; verify the
original selected checkpoint and seed bytes remain unchanged.

The runtime plan compiles the auxiliary binding, original semantic seed,
and prepared extended lane binaries for the checkpoint job. The existing
independent extended-lane job is retained; total execution job count does
not change. The driver permits explicit `--boundary 1` through
`--boundary 4` selection when invoked directly. Full suite runtime is
unmeasured; an exact-checkout runner may require a larger driver timeout.

Verified locally: exact planner blob
cfccb16dbfd714a0a7f9b21a2cecc3224d89b7ad exercised with a synthetic
fixture inventory, including exact three-binary dependency/arguments,
retained independent extended job, and refusal of the missing binary.
Exact checkpoint driver blob 8b19274e9aa47e0166c5f464cc383095d84e70b0
passed Python syntax compilation. These are not native semantic passes.
Direct GitHub checkout was attempted in the current environment and
failed DNS resolution. No original C seed or native continuation case
was executed in this workload. G07 remains open; the evidence counts
remain three scoped passes, five partial, three open, one deferred.
No installed five-native-store restore, topology selection, live R2
activation, physical deployment or main merge.

#### Continuation extension — Audits 870gr–870gt

The preceding 28-case driver scope is superseded by 32 planned cases:
24 coordinated checkpoint/restore/refusal cases and eight matched
continuation cases across all four original boundaries and both journal
modes. The original accepted-decision and partial-frame boundaries now
execute the actual prepared C stage-transfer owner through independent
verification before entering the existing native freshness path. No
direct table writes substitute for stage transfer. The fixture's new
resume mode bounds the transfer loop by the original sealed extent,
checks released role transactions and native connection ownership at
every step, and reports transfer visits separately from freshness
visits. Existing mode outputs remain unchanged.

The Python driver independently checks the retained empty or two-frame
prefix, original stage header/extent/frame payloads, completed verified
stage, exact operation receipt, result/proof and canonical acknowledged
cut. Compare the complete resumed outcome and transfer/read counts on
the retained and restored copies; repeat without another stage or
native read. Expected transfer-visit counts are derived from the
existing one-unit stage-transfer contract (begin, frame appends,
verification units, final ready recognition). All remain unexecuted
against the original C binary in this environment.

Final Python driver blob b1857fdca8ca858af1b4f23d2f440cb7067d3572
was matched locally and passed syntax compilation. C fixture blob
310e320bdc36d12d7786942eca0bb3648aeff0ed was inspected but not compiled
against the complete include graph. Scope remains detached; no
production owner logic modified. G07 remains open.


### Exact group boundaries and complete workload corpus — Audits 870gw–870haf

The detached Python projection owner and independent cut checker previously
accepted a target receipt that merged two independently committed source
groups, while retaining the final cursor and canonical row digest. The
old exact Python blobs reproduced this false acceptance in DELETE and WAL.
The prepared C current-cut owner already requires exact source group
metadata per target receipt; the Python owner now applies the same
cross-role check before publication, replay, ACK and current-cut access.
The source write reservation spans the target commit; the target read
snapshot spans the source ACK commit. Seed and final row reconciliation
are mandatory at the appropriate boundaries. Target-only structural
inspection remains distinct from authenticated paired-cut acceptance.

The independent checker validates the exact ordered receipt list, typed
canonical payloads, group/event continuity, replacement spans and stream
high-water. Five new unit methods passed in both journal modes against
real detached Python capture, enrollment, preview, delivery, replacement
and ACK owners, using small synthetic payload schemas. The new
cross-language driver runs the existing native C current-cut validator
against those same databases: 20/20 checks passed, including valid seed,
multi-event group, pending source/target ACK, merged receipts, divergent
rows and recovery of exact receipts/rows. The same 20 checks passed again
with ASan/UBSan, and through the hash-matched runtime runner. These are
reruns, not additional independent cases. The execution plan now retains
the original prepared-cut job and adds one shared-binary job
(100 planned execution jobs, still 100 distinct C dependencies, inferred
from the previous inventory plus the new registration). Synthetic
inventory verification confirmed missing-driver refusal and selection.

The V40 comparator previously omitted archived conversation rows outside
the explicitly selected cohorts. A hash-matched old implementation
returned matched for two unequal snapshots; the new receipt retains the
unassigned row count, content hash and local identity hash and makes any
unassigned rows or missing/inconsistent coverage evidence incomplete.
Initialization conversations are captured before historical insertion
and compared as a separate receipt cohort without changing the existing
scheduled drain cohorts. Nine receipt unit methods passed (three new,
six regression reruns). This covers archived conversations returned by
native_snapshot, not every native table, event, or actual R2 executable
performance.

Scoped build/run commands for a complete checkout:

    python3 -m unittest discover -s tests -p 'r2_cognitive_group_receipt_boundary_test.py'
    python3 -m unittest discover -s tests -p 'r2_cognitive_workload_receipts_test.py'
    python3 tests/run_cognitive_runtime.py --only cognitive_group_receipt_cross_language
    python3 tests/run_cognitive_runtime.py --sanitize --only cognitive_group_receipt_cross_language

Direct full checkout still fails network DNS, and libpulse development
metadata is unavailable. The exercised C component and its entire three
header dependency chain were locally reconstructed and Git-blob matched.
The Python owner modules and tests were matched; only the separately
inspected physical_catalog_digest helper was extracted from its larger
module. The full native graph, original C-generated coordinated restore,
installed migration/rollback, complete schema inventory, and actual
V40 executable comparison remain unexecuted. The mixed-driver integration
was inspected but not run. No production C owner changes, topology
selection, deployment, main merge, or live R2 execution. Ledger remains
three scoped passes, five partial, three open, one deferred; G07/G11
remain open.


### Historical reconstruction, native reopen, and incomplete workload retention — Audits 870hi–870hy

An acknowledged current cut and matching canonical rows do not establish that
the retained transitions reconstruct the enrolled state. The detached
Python audit now validates the exact ordered event/group/receipt chain,
reverses canonical transitions into an in-memory state, checks each
after-image and key collision, and compares the reconstructed seed with the
independent enrollment digest. It requires distinct owned snapshots and
active Python assertions. The actual paired and coordinated checkpoint
publication/restore path calls this audit; invalid history cannot be
accepted by resealing a matching pair. This is offline verification, not
a per-unit recurrent scan. Memory use depends on the peak reconstructed
canonical state; full history traversal and sorting costs remain unmeasured.
This detects inconsistency with the enrolled seed, not arbitrary coordinated
history rewriting that preserves both endpoints.

The native prepared opener now checks complete source group/event coverage,
each recomputed group seal and replacement span inventory, including pending
groups, once on initial open under the source reservation. Existing recurrent
open-state checks retain their prior bounded-to-current-path behavior; the
native scan is not the Python reverse reconstruction. Strict C11 builds of
the exact three-header cut and twelve-header prepared-open graphs passed
54/54 and 30/30 cross-language checks respectively, in DELETE and WAL, and
each suite passed again with ASan/UBSan. Of the cut checks, 20 are existing
reruns and 34 are additional. All 30 actual four-connection opener checks
are additional. The old exact opener header accepted an orphan span at the
zero cut; the changed opener refuses it. Current, pending and replay reopen
states remain distinct, no logical database rows are changed, and directory
locks are released on successful and failed opens. The additional opener
driver is invoked by the existing prepared-open job; no extra job or C
dependency is added. Its original toy fixture section was not rerun here.

The V40 orchestration helper retains an exact ordered trial inventory and
completed results if a subsequent trial fails. Failed stage and unstarted
trials are reported explicitly, with no automatic retry or replacement
measurement. Incomplete acceptance remains exit status 2. Infrastructure
startup/cleanup errors, identity/JSON validation and environment restoration
are covered. This handles ordinary exceptions, not hard termination.
The actual mixed workload driver delegates to the helper; actual trial
execution remains unchanged and was not run here.

New Python methods: five history, two actual checkpoint, eight workload
orchestration (15 total). Combined suite: 29/29 methods (14 prior methods
rerun). The paired and coordinated toy publication regression scripts
also passed again (32/32 and 26/26). The actual projection owner modules
and exercised checkpoint modules were matched to repository blobs; payload
schemas remain small synthetic fixtures. The larger audit, split-index
and single-file helper modules were reconstructed only for the exercised
functions, not as complete files. The native opener and cut C sources and
their complete local header graphs were blob-matched. Sanitizer reruns
are not additional unique coverage. No original C-generated native set,
actual V40 trial, installed compatibility or topology benchmark is implied.

Full checkout still fails GitHub DNS resolution; libpulse development
metadata is unavailable. All original-C coordinated restoration and
continued-operation cases (32 planned), legacy/installed migration and
rollback, complete current schema inventory and actual matched V40
resource/accuracy measurements remain open. Initial-open audit cost has
not been measured at full historical scale. No topology selection, live
robot execution, deployment or main merge. Ledger remains three scoped
passes, five partial, three open, one deferred.


### Closed single-file publication and exact data readback — Audits 870ib–870io

The detached single-file publisher previously checked only the destination
main pathname. A stale WAL, SHM, or rollback journal could remain beside a
new candidate. Publication now checks the whole pathname family before
assembly and immediately before the no-replacement link; the cooperating
destination-parent lock is retained throughout. The private stage cleanup
is anchored to the original parent inode and refuses removal of a
replacement stage. If a parent is replaced, the original identifiable
stage is removed and the unrelated replacement is preserved. A failure
to fsync the parent after successful publication continues to retain the
completed candidate and report uncertain directory durability. This is
cooperating offline ownership, not protection against arbitrary external
filesystem races.

The SQLite-resolved dependency comparison was formerly only a fixture
driver check after publication. It now belongs to the publisher. Compile
the original role programs before copying, refuse unresolved/unobserved
operations, and compare actual compiled foreign-key and trigger/view
dependencies on the closed staged file under the explicit role renames.
Identifier matching uses SQLite ASCII case semantics. The existing
runtime driver shares this comparison implementation.

The closed candidate is reopened read-only before publication. Compare
its application/version, role source schemas, external source seal,
independent original lineage, physical catalog hash, every original
table's typed values (including generated values and hidden rowids),
and original AUTOINCREMENT sequences. The assembly report is not the
authority for original source identity or row count. Verify source seal
again after final readback. Full row comparison is offline, in 256-row
batches, and its full-history performance cost remains unmeasured.
The same comparison helper is used by the precommit copy check; split
assembly callers have not been rerun.

Local verification used full Git-blob-matched single-file assembly
module 6eef966692c19ea43d0dc6967846c79baf422e7a, original assembly test
595bf8950d64aa37732c1ec7a73d4dcb2fc0fce0 and new publication test
d37feb3ff7efab618352c4862a18b774e657a839. All 17 unittest methods passed:
13 new publication methods plus four prior assembly methods. The actual
SQLite catalog scanner was reconstructed from the inventory module
93077d583e9dd1dd9c12aa71ed048516d2187d7d (ROLES through schema_catalog,
8645 characters, FNV-1a 0xa636b632); actual cooperating directory lock and
path helpers came from audit_r2_databases.py. The local harness substituted
a small synthetic snapshot-creation/seal adapter for the remaining
production audit module. Thus this is actual assembly, catalog, row
readback and filesystem verification with synthetic role schemas, not
execution against the complete native audit/snapshot implementation or
production schemas. The original exact assembly blob
3266cde6a020bf7fd14167ba3080ded120722cd2 reproduced both stale-WAL
publication and publication of a same-count changed payload in the
same local harness; the corrected module rejected both.

The original-C coordinated restore driver now requires exact completed
stage verification cursor/checksum, complete logical role-image equality
between retained and restored continuation, and no logical role changes
on receipt replay. The four boundary/two journal case count remains 32
planned. This change is source-inspected, not an executed native test.

Direct git ls-remote reproduced the GitHub DNS failure; libpulse
development metadata remains unavailable. G03 is strengthened but still
partial; full original C single-file binding and coordinated restore,
legacy/installed migration, current full schema inventory, and actual
matched resource/accuracy workloads remain open. Ledger unchanged:
three scoped passes, five partial, three open, one deferred. No topology
selection, live robot execution, deployment, or main merge.


### Split snapshot assembly and native installation evidence — Audits 870ir–870jg

Catalog inspection now executes in an explicitly owned query-only SQLite
transaction, refusing attached and temporary schema substitution. The
split assembler shares that same source snapshot for catalog inspection,
role placement and all row copying. Both closed files must pass original
DDL, compiled dependency, relative trigger creation order, typed row,
allocation sequence, identity and integrity checks after BOTH copies
finish. The complete pair is published with a no-replacement directory
rename under cooperating source and destination-parent leases. Private
staging uses the existing anchored cleanup owner. A failed second role
does not expose a partial first role; a post-publication parent sync
failure reports uncertain durability but retains the complete pair.
Independent source writers must still be stopped for migration; the WAL
fixture verifies snapshot consistency, not authorization of live migration.

Ten new split assembly methods passed against a private synthetic
53-table catalog with the existing placement constraints (15 cross-role
foreign keys, 79 compiled cross-role accesses and 17 relocated programs).
An independent WAL writer changed source data and catalog during the
copy; both staged roles retained the same earlier snapshot. The exact old
assembler reproduced partial destination publication on second-role
failure. The new assembler refuses that failure, late destination
creation, changed payloads/sequences and reordered triggers even if the
builder reseals its own catalog. All 17 existing single-file tests and
seven standalone topology inventory methods passed again. The eighth
topology method, sealed native report, requires the unavailable full
audit adapter and was not rerun.

The V38/V39 compatibility driver now requires stopped readback of all
five native owner files at every original eight-stage transition:
regular file/inode identity, required owner table, SQLite quick check,
generation identity when enrolled, initialized marker identity/content,
and no unfinished provisioning witnesses. The pinned legacy and current
core source contracts were compared. Existing schema hashes/table
inventories are retained as diagnostic evidence, not a prohibition on
legitimate schema updates. The optional memory-only legacy seed must
retain its original inode. WAL/SHM presence before and after readback
is recorded separately because even read-only SQLite access can create
transient sidecars. No native owner payload is repaired by this reader.

An explicit empty --output-dir retains the isolated builds, databases,
logs, exact build hashes and accepted/failed stage JSONL records.
Existing temporary-directory mode remains default. Disabled Python
assertions are refused; child compiler Python ignores inherited
optimization and user import overrides; runtime fixture environment is
restored. Cleanup attempts shutdown, close and join independently,
retains cleanup failures, preserves an existing transition exception and
does not turn eight completed transitions into overall acceptance when
cleanup fails.

Ten native receipt methods passed with the actual C reservation/finish
owner and synthetic five-owner SQLite schemas, including fresh,
memory-only legacy and complete modes in DELETE/WAL. All ten repeated
with ASan/UBSan C probe. The original native provisioning C fixture
also passed strict and sanitizer builds. Nine compatibility orchestration
methods passed with explicit synthetic process callbacks and actual
SQLite owner/metadata readback. No original R2 executable transition
was executed by those methods.

Total: 53 passing Python methods, 29 new and 24 existing reruns. C
sanitizer repetitions are not additive new methods. Full blob-matched
inventory and split assembly modules, split role owner, receipt helper
and regression files were used; actual directory lease/path/sync/rename
helpers were extracted from the audit module. Snapshot creation/sealing
was substituted for single-file reruns; enrollment imports were
unexercised stubs. Compatibility orchestration was reconstructed from
exact matched source sections with synthetic process/semantic callbacks,
not the complete executable harness. Full original-C catalog, native
operation restoration (32 planned), complete V38/V39 executable matrix
and V40 measurements remain unexecuted. G01 and G04 evidence strengthened
but gate status unchanged: three scoped passes, five partial, three
open, one deferred. GitHub checkout DNS and libpulse metadata remain
unavailable. No live robot, topology decision, main merge or deployment.


### Acceptance execution recovery and complete initialized-native fixture path — Audits 870jj–870jv

The previously added native provision receipt probe had an argument-driven
entry point but was missing from the explicit runtime plan. This blocked
discovery of the entire suite, including selected jobs. Its driver now
accepts the runner-built binary (standalone self-compilation is retained),
and the plan explicitly registers its source, arguments and Python driver.
The candidate tree contains 100 native runtime entry points and 38
registered driver files. Inventory names and direct-main signatures were
checked against the actual branch; the exact planner on the reconstructed
inventory resolves 101 execution jobs and 101 C source dependencies.
The actual registered native provision receipt job ran through the
blob-matched runner and passed its ten existing methods both normally and
with ASan/UBSan. This is a verified execution blocker removed, not a pass
of the entire inventory.

G07 now has a complete source-level route for the five initialized native
owner files. The revision-pinned entry point is:

    python3 tests/r2_cognitive_full_native_checkpoint.py --candidate HEAD

An optional existing empty --output-dir retains the exact archived
candidate, isolated native executable, fixture binaries, native seal and
checkpoint result. --sanitize applies sanitizer builds. The entry point
initializes an independent compile-disabled executable fixture containing
the original legacy diary and a scripted foreground conversation, checks
all five native owners and original memory inode, and seals the stopped
native-only database set. It never reads an installed user's database.
Only a private memory clone is passed to the original C semantic fixture.

The new --seed-installed mode appends 53 archived conversation events
above the maximum of retained event IDs, archived conversation IDs and
their allocation high-water. Existing event/turn/diary data, generation
identity and other owner rows must remain intact. The original accepted
operation is formed against the offset native IDs. The independent
Python reader compares complete original typed table rows (including
multiplicity and hidden row identities), catalog, generation, exact new
event and conversation payloads, sensory linkage, allocation sequences
and foreign keys. The initialized marker and the remaining four native
files are copied from the independently sealed template. Exact template
inventory, no derived ownership, and unchanged seal are required.

All four original operation boundaries (accepted, partially copied,
verified, and committed before acknowledgment) are now supported in
both DELETE and WAL modes. Actual workspace quotas are supplied to the
C auxiliary binding probe. Four checkpoint/restore/rejection/continuation
cases per boundary/mode require 32 full-native cases, in addition to the
existing 32 synthetic-owner cases. Both compare the continued restored
operation with the independently continued original fixture, preserve
the complete native logical images and markers, and require mutation-free
exact receipt replay. Compilation assertions cannot be disabled through
CC options. No production layout dispatch or live native owner changed.

Executed here: the installed append SQL and generation component,
strict-compiled from exact extracted C source, passed eight distinct
scoped cases (DELETE/WAL, identity present/absent, ordinary/high
allocation counters) against original Life Log and sensory table DDL
extracts with extra retained fixture data. All eight repeated under
ASan/UBSan. The final blob-matched independent Python verifier passed,
and rejected changed earlier archived rows. The complete semantic
fixture, auxiliary binding C file and new executable-initialization/
checkpoint integration have NOT been executed. The native seal adapter
was not invoked by the scoped append tests.

G07's missing full-owner acceptance implementation is now present, but
its execution gate remains open. Full checkout and libpulse development
dependency availability remain blockers. Neither the 32 synthetic-owner
nor 32 initialized-owner checkpoint cases is credited as passed here.
G01/G02/G03/G04/G08/G09/G11 retain their existing acceptance limitations;
G12 remains deferred. Do not use the historical 7/8 implementation
milestone as a current release-readiness percentage.


### Matched physical-layout operation measurement — Audits 870jy–870km

The earlier V40 executable driver measures disabled R2 against the
current three-file integration. It cannot answer the resource cost of
equivalent operations in the detached one- and four-file candidates.
The original single-file extended-delivery regression additionally ran
on an in-memory copy, unsuitable for a physical-file comparison.

A separate, revision-pinned detached comparison is now implemented:

    mkdir /path/to/empty-private-layout-results
    python3 tests/r2_cognitive_layout_workload.py --candidate HEAD \
        --output-dir /path/to/empty-private-layout-results

It archives the exact candidate, builds the original semantic seed
fixture and actual one/three/four-file extended-operation owner probes,
and retains binary/source hashes, original sealed cognitive images,
private working files, stdout/stderr and JSON evidence. No libpulse
or whole-core executable is needed for this narrower experiment;
the complete C include graph, SQLite, libcrypto and json-c are required.
No production path or topology activation changed.

For each of the accepted-before-transfer and verified-before-publication
boundaries, clone the SAME original C-generated accepted operation
and native input for all candidates. The one-file owner operates on
the physical private assembled database instead of an in-memory
fault-injection copy. The three-file owner completes the original
pending operation, and the four-file prepared owner resumes transfer
or freshness using its original lane, projection validation and native
directory lease. Each uses verified FULL synchronization for the
operation, and the Python driver checks the selected DELETE/WAL
journal mode before and after. Startup/exit overhead remains part of
the measured child interval; assembly, seed creation and independent
readback do not. No artificial restart or injected fault is included
in the measured single-file path. The existing fault/restart tests
remain unchanged.

The default plan contains 36 trials: two original pending boundaries,
two journal modes, three layouts, three repetitions with each layout
occupying every execution position within each boundary/journal group.
Before timing, independently require the exact pending decision and
complete original source stage, the expected empty or verified
destination stage and no already-published result/observations/proof.
Afterward require the original acknowledged decision, exact complete
source and destination headers, frames, checksums and verification
cursor, exactly one result, and all original source positions with
matching revision/digest evidence. The native C owners validate their
own publication/replay proofs; retain actual observation ordinals and
proof-chain hashes separately from common semantic equality. Verify
the four-file projection cut/history, role integrity, foreign keys,
native input bytes and original seed/seal immutability. A mismatch
invalidates the comparison; it is not discarded to compute a ranking.

Linux wait4 supplies per-child CPU times, peak RSS, faults, block
operation counts and context switches even for short-lived children.
A blocking per-PID reaper timestamps exit independently of periodic
file sampling. Timeout kills and reaps the detached process group.
The existing explicit physical-file observer records main/sidecar
apparent and allocated sizes; retain samples' observed maxima, not
an exact WAL high-water or disk-byte count. The synthetic native
input is deliberately not included in the cognitive file-size total.
No cache dropping, model/GPU measurement, process-tree accounting
or SQLite page-cache claims. Only after all planned trials complete
and match semantics does the report summarize each group by min,
median, max and sample standard deviation (null for one trial).
Individual raw measurements and failed/incomplete trial evidence
remain available.

Executed locally: nine component unittest methods passed, using
actual child processes and SQLite files with synthetic operation
schemas; three physical-file count subcases, four initial-boundary
subcases, exact typed receipt differences, changed source/frame,
missing ACK/extra result, proof shape and real process failure/
timeout/reap. The initial timeout test relied on a child-written
PID file before the deadline; corrected it to capture the real
Popen object and verify termination/reaping, then all nine passed.
Exact final measurement, outcome, test and full driver Git blobs
were reconstructed; actual storage observer prefix matched.
The full driver byte-compiled, and its actual plan/summary functions
were exercised separately with synthetic resource values: 36 jobs,
12 groups, balanced ordering, exact dispersion, incomplete inventory
refusal. These are instrumentation/receipt checks, not original
owner resource trials.

The original C measurement modes and full revision-pinned experiment
are source-reviewed but not compiled/executed here: GitHub checkout
DNS remains unavailable. No comparative performance numbers,
accuracy results, or final G11 pass are claimed. The full executable
V38/V39 and original 32+32 pending restoration cases remain open.
The ordinary V40 disabled/current-three-file workload and complete
cross-layout scheduler/model-boundary equivalence remain separate
requirements. The fixed ledger is unchanged (three scoped passes,
five partial, three open, one deferred). No topology selected,
no main merge, no physical deployment or live R2 run.


### Current native fixture execution and V40 stopped-WAL input correction — Audits 870kp–870kr

The complete dependency closure of eight existing native fixture jobs
was reconstructed locally from the exact candidate revision, rather
than using extracted implementations. All C translation units, local
headers and the three cross-language Python drivers/independent verifier
matched their Git SHA-1 blobs. System SQLite 3.46.1, libcrypto 3.5.7
and json-c 0.18 were available. Every fixture compiled with C11,
-Wall -Wextra -Werror -pedantic -UNDEBUG and executed successfully.
The same eight fixtures were rebuilt and rerun with ASan/UBSan and
leak detection enabled; all passed.

| Actual native job | Result |
| --- | --- |
| cognitive_store_locks_runtime | PASS (contention, unwind, borrowed lease, shared/moved parent, symlink refusal) |
| cognitive_prepared_store_paths_runtime | PASS (all four role paths and ownership/refusal boundaries) |
| cognitive_prepared_role_runtime | 26/26 |
| cognitive_prepared_group_runtime | 18/18 |
| cognitive_prepared_cut_runtime | 21/21 |
| native_provision_fault_runtime | 68/68 injected syscall boundaries plus surviving witness refusal |
| cognitive_prepared_rollback_fault_runtime | 64/64 actual SQLite nth-rollback cases |
| cognitive_sqlite_profile_runtime | PASS (statement and cache interval semantics) |

These are eight of the 101 registered execution jobs, not a complete
suite run. The 65 cross-language cases use the existing synthetic
detached role fixtures; the provision/rollback jobs use their existing
private fault fixtures. No original semantic seed, complete native
runtime, model or production store was substituted or invoked. The
sanitizer repetitions do not increase the distinct case count. The
actual retained native component checks strengthen G01/G04/G09/G10;
they do not establish whole-layout compatibility or pending operation
continuation.

The V40 matched driver had a concrete false refusal: it required no
native SQLite sidecars after the read-only operation. A stopped,
checkpointed WAL fixture opened with the system C SQLite library and
SQLITE_OPEN_READONLY actually left a zero-byte WAL and a 32768-byte
SHM, with unchanged main-file SHA-256. The same direct read in DELETE
mode left no sidecars. This is normal readback behavior, not a new
committed native payload. The new native_input_receipt checks exact
main-file inode, byte size, SHA-256 and SQLite header journal-mode
bytes before/after the measured child; initially no sidecars are
permitted. After WAL readback only regular single-link zero-byte WAL
and associated SHM are allowed. Any nonempty WAL, rollback journal,
unexpected mode, orphan SHM, changed main identity/bytes or
nonregular/aliased file is refused. Both receipts are retained in each
trial record. This is for stopped disposable fixtures and assumes no
external concurrent writer. Cognitive file-size observations still
exclude the synthetic native input.

The exact final outcome module, measurement module, regression test
and workload driver were locally Git-blob matched. All 12 component
test methods passed (three new, nine reruns), including actual
SQLite read-only WAL behavior, changed main bytes, byte-identical
replacement inode, stale/nonempty WAL, orphan SHM, journal and
dangling sidecar rejection. The full workload driver byte-compiled;
the actual 36 original-owner trials remain unexecuted. No comparative
latency/resource or accuracy numbers are claimed.

Complete checkout DNS failure and missing libpulse metadata were
reproduced. Full original source tree reconstruction was not possible
through the available connector; the small independently closed native
dependency sets above were transferred and verified. The G01/G04/G09
component execution gap is smaller, but the fixed 12-gate acceptance
ledger remains three scoped passes, five partial, three open and one
deferred. The original 32+32 restoration matrices, full V38/V39
executable compatibility, V40 matched resource/model/accuracy
evaluation and authorized final topology still need acceptance.
No live robot, main merge, production topology selection or deployment.


### Matched input, restoration equivalence and complete case evidence — Audits 870kx–870li

The V40 single-file measured owner no longer performs its intentional
wrong-catalog rejection control inside the timing interval. The original
unmeasured regression retains that control. Each matched workload now
copies the exact stopped native source bytes instead of independently
running a SQLite backup per layout. Native input receipts cover all four
original seed files, retain inode/size/SHA-256 and journal header evidence,
and require identical native bytes within each original boundary/journal
group after journal selection. Existing destination families, aliased
paths, unexpected source sidecars and changed original inputs are refused.

G07 restoration was previously comparing a retained WAL installation
with a restored standalone DELETE backup in its WAL continuation case.
The standalone sealed backup contract is unchanged. Following successful
exact restore verification, only the private restored continuation
installation is switched to the selected mode. All actual reopened
native and cognitive database journal modes are checked on both retained
and restored paths before and after continuation/replay. Logical
verification now uses the shared typed table-image reader: complete
catalog and creation order, application/user version, allocation
sequences, row identities, generated values, typed payloads and
multiplicity. It explicitly refuses unsupported internal catalog
objects. SQL dump equality is no longer the complete checkpoint
comparison. Existing single-file assembly helper names are preserved
as re-exports of their unchanged shared implementations.

The original checkpoint runner requires an explicit ordered plan of
four acceptance cases for each selected boundary and journal. The
default remains 32 cases per native scope (64 total across the two
scopes). Duplicate/out-of-order cases or incomplete plans cannot
produce a completed result. Optional --output-dir for the detached
runner retains boundary-specific seeds, live/snapshot/restored
directories and checkpoint-cases.jsonl, including failed/incomplete
progress. The full-native wrapper now requests this retained evidence
and records overall initialization/build/run failures in
full-native-run.jsonl. Default standalone temporary operation remains
available. No original cases have been counted as executed by these
changes.

Local verification at 8623e918: all 27 component unittest methods
passed using the complete nine-file Python import closure, every file
matched to its actual Git blob. Fourteen methods are new, 13 are
existing reruns, including the previously unexecuted deadline
regression with the actual storage observer. The new matched-clone
test exercises 12 source-mode/target-mode/layout combinations.
Actual SQLite demonstrated that iterdump could not distinguish changed
hidden rowid or an embedded-NUL suffix; the typed reader detects both.
The nine-database detached toy restoration fixture verifies matching
DELETE/WAL continuation conditions, complete logical equality and
unchanged sealed backup bytes. Five case-accounting tests establish
explicit 32-case coverage, incomplete/duplicate refusal, retained
failure evidence, ephemeral mode and output-directory refusal. These
are not original C-owner operation, executable compatibility or
matched performance cases.

The edited workload/assembly/checkpoint drivers and C timing control
were source-reviewed; their full original dependency chains were not
executed. No native performance result or full compatibility pass is
claimed. Direct checkout DNS failure and missing libpulse development
metadata were reproduced; the narrower matched C experiment does not
require libpulse but still requires the full original include graph.
G07/G11 acceptance remains open. Fixed ledger: three scoped passes,
five partial, three open and one deferred. Original 32+32 restoration
cases, V38/V39 executable compatibility, 36 matched V40 operation
trials, ordinary mixed/model workloads and authorized topology decision
remain outstanding. No production owner changes, live robot execution,
deployment or main merge.


### Mixed V40 measurement and exact native conversation continuity — Audits 870ll–870ly

The detached mixed workload previously timed the entire writer invocation
through connection close. A write blocked on SQLite's lock could therefore
satisfy the concurrent-foreground requirement without acquiring a write
transaction until after the foreground reply. The fixture now explicitly
begins each private append with BEGIN IMMEDIATE, observes acquisition
and successful commit, and records both the offered and acquired
intervals. Only positive acquired/foreground interval intersections
count for concurrent-write acceptance. Nonfinite, reversed and duplicate
receipts are refused. Exact original synthetic payload and whole-batch
rollback are retained; a missing native owner is never created by this
writer. These are client-observed boundaries, not precise SQLite internal
lock times or proof of overlapping model inference.

Paired mixed workload repetitions now rotate all three modes through
every position before reversing the cycle. Use three repetitions for a
full positional rotation (six for all six permutations); fewer repetitions
do not establish balanced ordering. This is a change to the detached
experiment, not production scheduling. The original driver now accepts an
existing empty private --output-dir to retain all trial directories and
workload-progress.json. It writes complete progress images before builds
and trials, after each result or failure, and at termination; a replacement
image is published atomically only after strict JSON serialization.
An interrupted run retains prior completed results and the interrupted
stage. Assertions cannot be disabled in this acceptance runner. Default
temporary operation remains supported. The revision-pinned wrapper can
forward an absolute --output-dir to the archived driver.

V38/V39's previous native_snapshot compared the linked Life Log event
ID/category/type/source and exact archived conversation texts, but omitted
the independent r2_log_conversations.id, other immutable event fields,
pending archives and both AUTOINCREMENT high-water values. The candidate
and pinned baseline Log.c schemas were reviewed. The original owner
commits the event and pending archive in the same transaction, then
publishes and acknowledges the archive in a second transaction. The new
read-only receipt captures all conversation event IDs, independent archive
IDs, pending membership, exact immutable metadata and payload digest,
memory_saved and allocation sequences in one SQLite snapshot. It permits
legitimate pending publication/acknowledgment and memory_saved advancement,
but rejects identity replacement, lost or changed payload/metadata,
missing archive and pending evidence, conflicting duplicate evidence,
orphans, sequence regression and reuse of previously allocated identities.
The strict complete-conversation contract is for this newly initialized
detached V38/V39 fixture; it is not a repair or policy for arbitrary
historical user databases. Existing native_snapshot API remains unchanged.
Every compatibility transition retains this receipt in its evidence.

Executed locally on exact Git-blob-matched Python files: 27 component
unittest methods, 19 new and eight previous execution-orchestration
reruns. Real SQLite lock contention in DELETE/WAL demonstrated offered
overlap without acquired overlap; positive acquired overlap and failed
batch rollback were verified. The actual orchestration helper was tested
with explicit synthetic callbacks and a real failing compiler child.
Exact baseline/candidate conversation table contracts were used in
SQLite receipt tests including unchanged text with a replaced archive ID,
embedded-NUL suffix, allocation reuse, pending replay and missing evidence.
The new full compatibility-orchestration regression and edited mixed
driver remain source-reviewed but not executed with their full import/
native dependency chains.

Additionally, the original native_provision_runtime C fixture and its
complete single-header dependency matched their Git blobs and passed
strict C11 and ASan/UBSan builds/runs. This is one original native
component job, not an executable transition or a new complete gate.

DNS resolution for direct GitHub checkout and libpulse development
metadata are still unavailable in this environment. Full original C
restoration (32+32 cases), executable V38/V39, 36 matched V40 owner
operations, mixed/model accuracy/resource evidence and authorized
topology choice remain outstanding. Fixed gate ledger is unchanged:
three scoped passes, five partial, three open, one deferred. No live
robot, main merge, production storage selection or deployment.


### Native reader continuity and cross-revision pending-operation receipts — Audits 870m1–870m6

The detached pending-operation component now opens its native evidence
database read-only in every mode. Both pinned baseline and candidate
scoped readers use read transactions. The existing five cross-revision
pending-operation scenarios are now planned in both DELETE and WAL
(ten cases, 42 planned transition children, including read replay).
Each case retains original file identities, selected journal mode,
complete typed logical images for all four files, the unchanged native
main-file receipt, and individual transition results. A committed read
replay must leave every logical image unchanged. Optional output
retention keeps the private seed and transition directories and their
logs; archive, build, interruption and case outcomes are separately
recorded. This changes the detached acceptance driver, not production
storage dispatch.

Six runner-control unittest methods passed against the exact extracted
driver and readback functions, with real SQLite files and deliberately
synthetic seed/operation callbacks and a minimal history query. These
exercised the ten-case/42-transition plan and rejected replay mutation,
native byte changes, byte-identical file replacement, seed failure
and duplicate journal selection. The full driver import/build closure
and ten original native pending-operation scenarios were not executed.

The following eleven existing native fixture families were separately
compiled from their exact original sources and complete local header
closures on the pinned baseline
d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc and the candidate:
evidence snapshot, scoped evidence, evidence identity, evidence budget,
source revision, owner registry, episode persistence, directed
relation, atomic relation bundle, activity lifecycle and atomic activity
bundle. All 22 revision/job pairs passed normally and under ASan/UBSan
(44 actual passing executions). The baseline's own budget and episode
fixtures predate later candidate regression cases. A separate deliberate
negative control compiled the current episode regression against the
baseline headers: its removed-anchor trigger exposed the older false
acceptance, while the current implementation passed its own rollback
checks. This expected baseline failure is not counted among passing
runs. All compiled source inputs were independently Git-blob matched.

A new same-file native revision/registry compatibility fixture and
receipt runner were executed using exact baseline and candidate header
closures. Baseline records revision 1; candidate records corrected
payload as revision 2; baseline records original payload as a new
revision 3; candidate reopens and reads revision 3 without mutation.
The digest of the original content returns without resetting revision
or observation identity. Both source and derived file identities,
native generation, dependency invalidation and final no-write readback
are checked independently. Both journals passed normally and under
sanitizers (four sequences, sixteen actual child executions). The
fixture and runner are committed; local raw evidence is not a repository
artifact. This is detached component compatibility on a synthetic native
schema, not complete executable V38/V39 acceptance.

No new full gate is closed. Fixed ledger remains three scoped passes,
five partial, three open and one deferred. Original 32+32 restoration,
ten pending-operation cases, full V38/V39 executable transitions,
36 matched V40 trials, mixed/model resource and accuracy evaluation,
and authorized topology decision remain outstanding. Direct checkout
DNS and missing libpulse development metadata remain limitations.
Full historical workbook/log reread is outstanding. No production
owner changes, live robot execution, topology selection, deployment
or main merge.


### Exact cognitive episode, relationship and scan publication — Audits 870m9–870mp

The existing activity and conversation episode owners previously validated
parts of a publication without verifying its exact intended identity and
revision. An activity insert or closure could succeed despite a changed
revision. A conversation replay could execute a redundant anchor INSERT;
a BEFORE INSERT trigger could remove an existing sensory member even when
the original INSERT itself did nothing. A trigger could also reassign
the freshly allocated episode ID before final lookup. These were
reproduced with the original owner headers and real SQLite transactions.

The activity owner now reads the prior episode in its owning transaction,
distinguishes first observation, genuine closure, and unchanged replay,
retains the existing episode ID, and verifies the intended revision and
boundaries before commit. Closure increments exactly once; first observation
of an already closed session starts at revision one. Maximum revision
refuses further advancement. Conversation ingestion similarly reads the
prior canonical reference and valid membership before any write, verifies
the actual allocated ID, preserves existing sensory membership when a new
notification omits it, and does not write redundant member INSERTs. A
malformed existing episode fails rather than being silently repaired.
No schema/version migration or new interpretation of source experience
is introduced. The bound transaction API retains caller-owned rollback;
a focused alternate-binding fixture covers preallocated references,
late binding refusal, revision advancement and no-write replay. It is not
a full prepared-layout consolidation experiment.

Both activity and relation historical scans now verify the complete
persisted start state, including captured bounds and excluded count,
and the exact cursor and newly recorded gap inside the checkpoint
transaction. The stale check includes the excluded count. A changed start,
skipped cursor, or removed gap refuses the transaction. The evidence
publication remains independently committed before the cursor advances,
as in the original design; failed checkpoint replay preserves identity.
Relation ingestion now selects creation, actual endpoint remapping, or
no-write replay before issuing its SQL. The previous unconditional
upsert could invoke BEFORE INSERT even for an unchanged relation.
An aborted remap leaves its original directed mapping unchanged.

All 14 original native fixture families passed the final strict C11
and separate ASan/UBSan runs (28 final passing process executions):
evidence snapshot/scoped snapshot/identity/payload budget, source
revision, owner registry, episode persistence, activity lifecycle and
atomic activity bundle, bounded activity scan, directed relation and
atomic relation bundle, historical relation/typed episode join, and
owner-backed association. Eleven separate deliberate pre-fix negative
controls reproduced the described faults; their expected failures are
not passes. Current source files and all local test dependencies were
independently matched against 38 Git blobs. Four same-file baseline/
candidate revision/registry sequences also passed again under DELETE/WAL,
ordinary/sanitizer builds, with 16 successful child executions. They
preserve source generation, file identities, correction revision and
no-write final readback. These are native component results only.

The original Git archive and durable-history helpers are extracted
unchanged into r2_cognitive_compatibility_common.py. The full executable
driver reexports the existing names. The detached pending and layout
drivers no longer import the full offline model fixture merely for
archive/history helpers. The exact eight-file pending Python import
closure now executes all nine runner-control methods: six deliberately
substitute the native operation and semantic snapshot while exercising
actual SQLite readback and case bookkeeping; three use actual Git
archives, compiler and child executions in a small disposable toy
repository. The latter prove retained archive failure, compiler
diagnostics, different immutable header revisions, actual binary seals,
and failed seed accounting without counting a case as accepted.
Per-binary build logs are retained in the pending runner output directory.
The complete full executable and layout Python/native closures remain
unexecuted. No toy result is an original R2 pending-operation pass.

The fixed acceptance ledger is unchanged: three scoped passes, five
partial, three open, one deferred. G04/G08/G09 component evidence is
strengthened but complete layout and restart acceptance is still open.
Direct checkout DNS and missing libpulse development metadata reproduced.
The original 32+32 restoration cases, ten pending-operation cases,
full V38/V39 executable transitions, 36 V40 matched trials, mixed/model
resource/accuracy evaluation and creator-authorized topology selection
remain outstanding. Relevant workbook sections and prior implementation
records were reviewed; the complete historical five-volume/all-log
reread remains outstanding. No live robot, deployment, native owner
schema changes, main merge, startup prompt or deferred subsystem changes.


### Canonical identity, restored activation continuity, and continuation receipts (870ms–870n1)

Canonical reference allocation now reads the original key before writing,
uses an explicit insert only for an absent reference, checks exactly one
direct change, and verifies that the allocated row ID is the ID returned
for the exact key. Standalone calls own their transaction; existing
transaction callers retain ownership and must roll back failure.
Association use telemetry now verifies the directed mapping before and
after incrementing the use count in the same transaction. A trigger that
replaces a newly allocated canonical ID or remaps an edge during telemetry
was reproduced against the old original owner code; both are refused
by the corrected owner. Prepared consolidation's authorizer and
transaction caller were source-reviewed, not executed as a full closure.

Workspace rebinding previously checked only observation monotonicity
against its saved activation. Two separate original-code failures were
reproduced with actual sqlite3_backup copies of the earlier native
source and index, followed by actual owner refreshes: an older content
revision after observation catch-up, and a divergent digest assigned the
same revision number. Both now refuse rebinding without changing the
workspace, while matching receipts and genuine newer revisions retain
existing behavior. This is not proof of lineage for arbitrary divergent
histories with higher revision numbers.

The original prepared-set restoration driver retains per-directory
continuation receipts: role/native/marker inode identities, sealed
native main-file bytes, marker bytes, actual journal modes, child-start
and exit evidence and verified readback, plus timeout output. The live
and restored fixtures have independent file identities; each preserves
its own identities across replay. Derived progress is allowed. An
explicit initial continuation option permits the empty WAL/SHM artifacts
of earlier stopped read-only verification, not a payload-bearing WAL;
original seed sealing remains strict. Five real SQLite continuation
tests pass, including byte-identical file replacement, native/marker
changes, legal derived progress and independent copies. The edited
original driver is source-reviewed; its full import and native closure
were not executed.

Eighteen original native standalone fixture families pass ordinary and
separate ASan/UBSan builds (36 final successful executions), extending
the previous fourteen with workspace persistence, native store locks,
prepared store paths and SQLite profiling. Four separate deliberate
old-code failures reproduced the defects above. Four same-file
baseline/candidate revision/registry sequences pass (16 children,
DELETE/WAL and ordinary/sanitizer). The original native provisioning
owner also passes all ten existing installation-receipt methods with
each build, using synthetic SQLite role schemas, covering fresh, legacy
and complete reservations and generation/file/witness preservation.
These are not full executable first-install or migration tests.
Five new continuation and nine existing pending-runner methods pass;
the latter retain their documented synthetic controls. Fifty locally
materialized current source blobs match the exact candidate tree.

The G01/G07/G08/G09 component evidence is strengthened. The fixed gate
ledger remains three scoped passes, five partial, three open and one
deferred. Full native restoration (32+32), ten original pending cases,
V38/V39 executable transitions, 36 matched V40 trials, mixed/model
resource and accuracy comparison, and topology authorization remain
outstanding. Direct checkout DNS and missing libpulse development
metadata remain blockers; the additional consolidation header transfer
failed exact hash verification and no handoff execution was counted.
Full historical workbook/log reread remains outstanding. No live robot,
deployment, main merge, topology selection, native owner schema change,
startup/model change or deferred subsystem integration.


### Forward revision continuity and selected activation (870n4–870nb)

The shared revision continuation predicate requires resolved/present
receipts, the same valid scoped key, nondecreasing observation and
content-revision counters, and exact digest equality at the same
revision. A higher revision must be supported by at least as many
additional observations as additional content revisions. This is a
necessary continuity condition, not a proof against every divergent
higher-revision history. Exact historical receipt matching remains
distinct from observation progress; source owners remain authoritative.

Explicit workspace rebinding and both original single-index and
prepared-split cue refresh paths use the same predicate. Automatic
correction admission additionally requires a strictly higher content
revision, so older receipts, same-revision digest conflicts and
impossible revision advances cannot be treated as forward corrections.
The legacy cue-refresh path compares the selected bounded workspace
snapshot as well as coordinator identities after the owner callback
and after queue admission. A changed selection is a global failure,
not a local cursor skip. An already committed native observation or
queue job remains durable; these independent stores have not become
one cross-store atomic transaction. Prepared cue refresh already had
its own selected-workspace check.

The original native revision fixture and original persisted-workspace
fixture pass strict C11 ordinary and separate ASan/UBSan builds,
including the additional restored-fork test. The latter constructs
real SQLite backup copies of the source and index, changes content on
the fork, and advances observations to the saved count. The old
workspace header (exact pinned blob) fails the new assertion with
exit 134, while the current header refuses the conflicting rebind
without changing the workspace. The isolated extracted predicate
also passes 2,606 counter/digest/key/status/boundary cases per build;
these are predicate cases, not original native acceptance cases.
Ten exact current source blobs were verified for the two native
fixture closures. The legacy cue refresh component fixture was
extended for lower/same-revision forks and suspension during the
native read, but its complete dependency closure and the prepared
cue-refresh closure were not built or executed in this workload.

The G08/G09 source and component evidence is strengthened without
upgrading an acceptance gate. Fixed ledger: three scoped passes,
five partial, three open, one deferred. Original 32+32 restore
cases, ten original pending operations, V38/V39 executable transitions,
36 matched V40 trials, mixed/model resource and accuracy comparison,
and topology authorization remain outstanding. Direct checkout DNS
and libpulse development metadata remain unavailable. Relevant
workbook excerpts and READ_FIRST reviewed; full historical five-volume
and all-log reread remains outstanding. No schema migration, topology
selection, live robot execution, main merge, deployment or deferred
subsystem integration.


### Restored workspace publication and queued-work continuity (870ne–870nm)

A workspace generation is a progress counter, not an exact description of
the selected checkpoint. Two independent backups can advance to the same
generation with different active selections. The persisted workspace
owner now captures a canonical SHA-256 digest of the loaded checkpoint
in RAM, including store token, generation, next ID, quota and ordered
activation identities, source receipts and states. Publication checks
that base inside the same write transaction before replacing any rows.
Only a successful commit advances the saved RAM base. Exact stopped
copies remain usable; an incompatible same-generation copy refuses
publication, and commit denial preserves the old base for retry.
This adds 32 bytes to the workspace object and bounded hashing over
at most 64 activations; actual whole-model cost is not benchmarked.
There is no new database column, format migration or general proof
of arbitrary history lineage. First activation also validates both
resolved receipt counters, rather than applying order checks only to
rebinding existing activations.

The shared queue admission owner now rejects an existing operation
receipt newer in observation order than the replaying input. Equal or
later observation of identical content reuses the original immutable
job receipt; this aligns legacy admission with the prepared wrapper's
existing check. Consolidation disposition requires compatible content
history for resolved or missing observations before changing a claim.
Lower revisions, equal-revision digest forks, impossible revision
advances and missing at the admitted present revision cannot discard
claimed work. A successor must have strictly higher content revision
and a valid continuation from the admitted input. The prepared
disposition and processing path uses the same condition, retaining
the original owner-only negative observation and historical receipt
semantics. This is a necessary continuity condition, not proof against
all divergent histories with higher counters. No cross-store atomic
commit or new recovery policy is asserted.

The original workspace and consolidation fixtures now include actual
SQLite backup forks, exact-copy publication, commit denial/retry,
malformed initial receipt, earlier observation replay and retained
claims. Their complete native include closures were not executed in
this workload. Instead, three independently compiled component
probes exercise the exact extracted workspace persistence, queue
admission and queue claim/transition owners with real SQLite
transactions, synthetic evidence receipts and narrow supporting
definitions. All three pass ordinary and separate ASan/UBSan builds
(six final executions). Four deliberate old-owner negative controls
reproduce cross-fork checkpoint overwrite, malformed first activation,
earlier replay admission and impossible successor transition; all exit
134 at the new refusal assertion. The current and previous complete
workspace header reconstructions match their Git blob hashes. Current
and earlier consolidation prefixes match pinned lengths/FNV32; the
complete consolidation header and prepared/native adapter closures
were not locally compiled. The prepared integration changes are
source-reviewed only. Repeated runs do not inflate unique counts.

G08/G09 component evidence is strengthened; no full acceptance gate is
upgraded. The fixed ledger remains three scoped passes, five partial,
three open and one deferred. Direct checkout DNS, missing libpulse
development metadata and incomplete dependency materialization remain
limitations; a failed manual compressed transfer was discarded.
Full original 32+32 restoration, ten original pending operations,
V38/V39 executable transitions, 36 matched V40 trials, mixed/model
accuracy and resource comparison, topology authorization and complete
historical workbook/log reread remain outstanding. No production
topology selection, schema migration, live R2 execution, deployment,
main merge, startup/model routing change or deferred subsystem
integration.

### Exact durable thread checkpoint base (870nq)

The continuation thread owner now distinguishes an exact loaded checkpoint
from its numeric version. Independently restored copies may commit different
notes, stages or dependency receipts at the same version. A canonical
RAM-only SHA-256 base is captured on load/readback and compared within the
existing checkpoint write transaction. Creation, prior terminal-state rules,
caller-owned rollback, exact saved-row validation and successful-commit
publication are preserved. No persisted field or database version changes.
The original thread fixture includes independent SQLite backup copies and
commit-denial/retry coverage. A focused original-owner SQLite probe
reproduced the former overwrite (one expected old-code failure) and passed
ordinary plus sanitizer builds with the corrected exact source slices.
The probe uses a narrow workspace-token adapter and synthetic dependency
receipts, not the complete original native fixture. The full fixture and
dependent runtime closures remain to execute. G08/G09 evidence strengthened;
the acceptance ledger and topology decision are unchanged.

### Revision-pinned workload completion receipt (870ns)

The outer V40 archive runner no longer equates a nominal zero child exit
and arbitrary JSON dictionary with a successful workload. It checks the
inner completion status, configuration and trial cardinality, unique
repetition/mode identities, corresponding completed result and binary
receipt, matched controls and absence of incomplete or failed stages.
Negative structured evidence and original exit code remain visible;
non-finite JSON constants are rejected. This is a receipt-consistency
check for the reported disabled/three-file workload configuration, not
evidence that a requested larger matrix or any alternate layout ran.
Five runner test methods passed on exact source and real Git archives,
using synthetic child report producers, including six old-wrapper false
success controls. No actual V40 workload result or acceptance gate
upgrade is counted. G11 remains open and the fixed ledger is unchanged.

### Atomic concept thread and review readback (870nu)

Initial concept-thread creation and legacy continuation now verify the
exact persisted thread and latest associated review receipt together in
the owning transaction, after receipt insertion and after an optional
metadata append. The alternate-layout owned continuation uses the same
pair verification and retains its existing independent index review and
binding checks. This addresses a demonstrated false successful publication
in the legacy path, without changing persisted schemas or callback
ownership. Four focused SQLite cases pass ordinary and sanitizer builds
after four expected old-code failures. Synthetic coordinator and review
support makes this component evidence only; the extended original native
fixture and full prepared closure are still unexecuted. G08/G09 evidence
is strengthened but no full gate is upgraded.

### Exact selected continuation and model-return identity (870nw–870nx)

The exact thread checkpoint base introduced in 870nq now also fences
selected concept work and its associated saved review receipt. Legacy,
prepared-split and single-file selection paths retain the exact
persisted pair instead of relying on equal version numbers alone.
Legacy selected writes validate that pair inside the original
checkpoint transaction. Disposable reasoning input and parsed decision
retain the selected identity through model return. Existing persisted
schemas, historical receipt reading, model JSON and explicit
unselected checkpoint API remain unchanged.

Two same-version fork scenarios (thread note and saved-review digest)
were exercised through exact original SQL owner slices with actual
SQLite backup copies and focused supporting definitions. Both final
ordinary and sanitizer builds pass (four final executions); three
old-path negative controls demonstrate prior acceptance of a divergent
selection or write. Full original selection/reasoning fixture closures
are extended but not executed. No original restore or measured V40
trial is credited. G08/G09 component evidence strengthened; acceptance
ledger unchanged, topology selection deferred.

### Exact matched-trial receipts and current source schema inventory (870nz–870oa)

The existing 36-operation layout driver now verifies the exact requested
matrix and retained initial/final semantic, native input, resource and
build receipts before either the archived child or its parent accepts
completion. Eleven focused receipt tests pass; eleven old-path
false-success cases were reproduced across summary and archived-parent
controls. Synthetic reports and dummy build bytes were used, including
real temporary Git archives and file hashes. No original C owner trial
has been measured.

The current source-declared original runtime inventory contains 102
role/table instances: 45 workspace, four queue, 53 index (93 distinct
names). Nine names are intentionally role-local to both workspace and
index, matching the existing single-file map; the existing proposed
index split contains 15 episodic and 38 knowledge tables. All 41
table-owning headers were checked against their declaration sets.
The read-only topology report can now compare an actual detached catalog
against that reviewed declaration inventory. The matched workload
retains the actual C-generated sealed seed catalog and proposed partition
before timing; a mismatch is retained rather than silently accepted.
Six tests pass against actual SQLite synthetic schema shells using the
original catalog code, not the full native DDL. Full original schema
collection remains unexecuted. G02 remains partial and G11 remains open.
No acceptance status or topology choice changes.

### Original stage topology and link schema scoped execution (870oc)

The full original stage-topology test body and four original schema/query
headers were transferred and matched to their Git blob identities.
With a reduced dependency header containing exact original scalar,
transaction finish and evidence-generation definitions, the complete
test body passed ordinary strict C11 and ASan/UBSan builds against
SQLite. Atomic initialization, explicit stage ownership, named-role
isolation, reopen/catalog validation, write contention and downstream
delivery proof/link constraints were exercised. This is not a full
original include-graph build, codec test, production enrollment or
measured native owner trial. G03/G04/G08/G09 evidence is strengthened;
the acceptance ledger and topology authorization remain unchanged.


### Requirement-directed closure reset — 2026-12-15 (870od–870of)

The creator explicitly corrected priorities: no further indefinite
component-audit expansion; close documented workbook requirements in
dependency order, isolate validation blockers, and continue independent
implementation. The historical 7/8 (87.5%) rough source milestone is
retired as the active completion measure, not erased from history.
The twelve-row evidence ledger above remains fixed.

**Accounting:** G01–G11 are currently eligible. G05/G06/G10 have their
documented detached scoped passes (3/11 = 27.3%); G02/G03/G04/G08/G09
have partial evidence (5/11 = 45.5%); G01/G07/G11 are open
(3/11 = 27.3%). G12 is separately deferred. No full exact-candidate
executable acceptance is newly established here. These percentages
describe requirement evidence status, not the fraction of source code
written, not release readiness, and not a weighted estimate of effort.

| Gate | Source / scoped evidence at 870of | Actual completion criteria / next dependency |
| --- | --- | --- |
| G01 (CI-21, V38/V39) | Eight-transition exact executable compatibility driver; cross-revision pending fixture; open. | Run original disabled/enabled and legacy first-install/upgrade/supported rollback matrix on pinned baseline and candidate, preserve exact native IDs/text/order, all five domain owners, existing actions and linked diaries, ordinary shutdown and pending operations; run ten original C pending cases; retain actual binaries/rows/logs. Exercise supported version pairs and malformed/unavailable native data without deleting or resetting originals. |
| G02 (CI-22) | 102 original role/table instances mapped across 41 owning headers, synthetic catalog and original C-seed collection path; partial. | Collect actual complete original initializer catalog on exact candidate; reconcile all table/index/trigger/FK owners, role-local duplicate namespaces, source identity and C-level cross-boundary SQL/transaction dependencies. Retain real schema hashes and declared/actual differences before timing. |
| G03 (CI-22) | Detached one-file namespace/receipt/foreground/recurrent/formation/reasoning/delivery owners, scoped stage tests; partial. | Execute full original owner graph in one-file experiment, preserve logical identities/epochs, independent rollback and disabled behavior; compare foreground recall, source revisions, model inputs/returns, action/diary behavior and workload with equivalent executable baseline. Detached test integration is not host routing. |
| G04 (CI-22) | Detached four-file projection/cut/ACK, prepared scheduler and model owners; new explicit foreground consumer; partial. | Execute exact original initialized four-role placement, verify source projection/cut, revision invalidation, lossless original row attribution, destination commit/ACK retry, pending and restore behavior, and equivalent executable/foreground semantics. No automatic selection or live enrollment. |
| G05 | 32/32 scoped actual SQLite paired-index checkpoint cases plus actual projection validators. | Preserve the scoped pass; integrate original semantic owner/verifier with full native restore under G07, rather than repeating the same synthetic component matrix. |
| G06 | 26/26 scoped actual SQLite declared four-role/native-set checkpoint cases plus actual projection/cut validators. | Preserve scoped pass; verify real initialized five-owner source set and original pending-operation semantics in G07. Do not infer whole R2 from synthetic native schemas. |
| G07 (CI-21/22, V39) | Exact executable-created native-template driver and original C restore harness; open. | Complete 32 ordinary and 32 ASan/UBSan original restore cases with actual five initialized native owners, exact sealed bytes, selected cut, original pending state, readback, failed publication and restart continuation. Retain source seal and all outputs. |
| G08 (CI-01–20/22, V01–37) | Original single/split semantic adapters; new matched 53-root reasoning and recall source; partial. | Same exact corpus (including repeated text/distinct IDs, malformed/missing/changed evidence), original model request/response semantics, 53 assessments + 27 synthesis pages + explicit adoption, native attribution and result consumption; V37 genuinely new contradictory turn through formation/comparison/classification and durable revision, no original mutation; match actual one/three/four layout outcomes, then full offline host path and real-model quality separately. |
| G09 (CI-13/14, V39) | Existing six projection interruption cases, scoped publication/restart cases, new per-response reopen fixture; partial. | Exercise every actual durable source/queue/episode/workspace/formation/classification/knowledge/projection handoff and separate destination commit/ACK cut, including failed commit, changed input, interruption, reopen, idempotent replay and terminal state; preserve original rows, no duplicate outcome or fabricated acknowledgment; actual shutdown/restart and storage failure evidence. |
| G10 | Scoped resource observer and storage map passes. | Retain existing instrumentation; use it for G11 actual workloads, record scope/units and exact physical files. Observer tests do not establish resource improvement. |
| G11 (III section 12, V40) | 36 matched original delivery trial driver, pinned disabled/current mixed V40 driver, scripted matched reasoning/recall; open. | Complete equivalent repeated warm/cold and restart workloads with fixed corpus/model IDs/quantization/context/hardware; ordinary greetings/follow-ups, exact archive recall, ambiguous cues, live state, ongoing foreground/backfill/consolidation; measure latency distribution and inference phases, model request/token counts, source lookup/verified recall and attribution, CPU/RSS/WAL/disk/lock/queue/coverage/fairness/shutdown, report variability and failures. Run actual 36 native trials plus mixed original baseline/current and equivalent one/four executable workloads; retain actual measurements and accuracy. Do not fabricate target thresholds or speedups. |
| G12 (CI-23) | Deferred. | Only after G01–G11 evidence and separate creator authorization: compare supported topology rationale, then actual host/model, consecutive messages, reflection persistence, device I/O, GPU routing, ordinary shutdown/restart, safe backup and rollback. No physical deployment or selection now. |

Dependency order: preserve exact candidate and source contracts;
G01 legacy/disabled/pending compatibility and G02 original catalog;
G03/G04 detached owners in parallel with G07 original restore using
G05/G06; G08 semantic parity and G09 durable interruption with restored
original sources; G10 instrumentation supports G11 matched executable
measurements. G12 remains unauthorized. Source implementation may
continue while earlier executable tests are environment-blocked, but no
dependent acceptance pass is inferred from that work.

870od c5fab5ccf19095b32c5f4e585167e26f5ac6142c adds the original-owner
matched reasoning fixture/driver. 870oe 44678be44cd29e50115bf6ac925553fa757c38f6
connects seed boundary 6 to the actual installed-native template and
supports the original three-file delivery owner with explicit installed
quota/native path. 870of d51bb000fc7daa5a21c0b2779a1aaa291f831031
adds a prepared foreground consumer. The shared original context
algorithm accepts explicit names and projected target/journal tokens;
old signatures/defaults preserved. Prepared foreground pins a verified
projection cut before/after, checks that cut in both knowledge snapshots,
and releases all DB transactions before native I/O. This currently uses
the existing full projection verification, not a measured low-cost
foreground fast path. No production scheduler routing changes.

The matched workload now uses the same original unassessed 53-root
concept seed for one/three/four files, each DELETE/WAL, 82 model exchanges
per case (81 accepted, one rejected), audit/build, actual delivery and
two foreground reads. It records exact original request/response,
source generation/ID/revision/digest, checkpoint/ledger, delivery and
formatted adopted relation. A deliberate correction of one private
native endpoint must suppress stale synthesis without altering the
persisted adoption or unrelated native owners; this is a correction
fixture, not a new contradictory experience (V37 remains outstanding).
The old source seal remains unchanged. All three exact Python driver
versions matched Git blob and passed py_compile; complete native C
compilation/execution remains unverified. No new gate pass, no timing
claim. Source-level gaps remain: full alternate-layout host routing,
V37 new-experience parity and equivalent resource/accuracy measurements.

Current environment: full Git checkout/raw transfer and required
PulseAudio development pkg-config metadata unavailable, as documented
in earlier audits; no live machine permission. Do not repeatedly
diagnose DNS or simulate a successful whole build. Execute the existing
original test entry points in a complete build environment. The new
driver accepts --native-template from the full-native run's
run/native-sealed directory and otherwise uses the original synthetic
seed only. It is not a real Llama response test.


### Matched later-experience, interruption and measured-owner workload (870oh–870oj)

870oh `2bb2ee23024784d42c50be262c94253cc72bbdfe`: the matched
V37 fixture now forks the accepted cognitive/native case before deliberately
correcting an existing endpoint. The separate original accepted case receives
a new native conversation event instead, with all previous event and turn
rows preserved. The actual older-root foreground feedback anchor is carried
into the original formation owner. A parsed null proposal creates a
comparison cue, not a manufactured vote. The original reconciliation and
reasoning input selects the exact new native source and persists an explicit
negative classification response. Separate executable invocations reopen
the pending operation; the original classification owner delivers it and
the original foreground consumer must report the prior adoption as disputed.
The existing adoption decision, manifest stage, result, delivery proof and
all earlier reasoning and classification rows are checked for equality.
Native source identity remains stable, new classification is checked
against the exact later native revision/digest, and unrelated initialized
native owners remain byte-identical. No derived reasoning/classification
rows are directly inserted by the driver.

The strict original native seed clone contract is unchanged by default.
A stopped continuation fork may explicitly permit the verified empty WAL
and read-only SHM, copying only the sealed main file. A real SQLite scoped
check exercised strict rejection, explicit fork equality and separate inode,
unchanged original content and refusal of a nonempty WAL. The exact
870oh Python driver blob 42ac5f4277563d30a552250f227fe626333878b9
was transferred and py_compile passed.

870oi `644f81d0b990b9ba74a9aaa46bd9c0e07282d9dd`: reuse the actual
Linux wait4/resource and named physical-file observer for every complete
matched reasoning, build, delivery, recall and later-experience operation.
Exclusive case-local phase logs are added without changing the existing
one-operation default filenames. Each phase records actual child exit,
elapsed time, CPU user/system, max child RSS, faults, block operations,
sampled cognitive apparent and allocated bytes, exact log hashes and
executable identity. Optional --repeat creates independently assembled
cases for each repetition and both journals, rotates the layout order
by phase/trial, and reports phase-specific totals/peak values with
min/median/max/sample standard deviation across complete repeated cases.
The parent independently rechecks the exact trial and phase matrix,
summary arithmetic, original archived source and executable hashes and
retained stdout/stderr. Host cache temperature is uncontrolled; these
fresh-process scripted measurements are not real LLM inference timing,
full host/device/GPU resource accounting or demonstrated speedups.
Exact Python driver blob 182c6b4315202b4492438393f59e038867624685
and measurement blob 45c228d05b41562158f8e444b75d4d58ffa9857a
verified; syntax passed. Actual two independent SQLite child runs
validated exclusive phase logs and external-path refusal. Resource
aggregation exercised synthetic receipts only, not measured R2 trials.

870oj `17a41b112889ddca17d014c9b6f2aaa39402a4bb`: the matched V37
sequence now denies the exact workspace classification ACK commit after
the separate destination commit, without changing a layout-bound schema.
A receipt-specific SQLite update/commit hook arms only the selected
pending reasoning row. The original destination classification must be
durable and unique while the original workspace receipt remains pending.
Foreground must already show disputed adoption. A fresh executable reopens
and replays the committed classification with a native reader that
returns unavailable if called, requiring zero native callbacks, exactly
one applied receipt and no duplicate evidence. Original result/proof
remains immutable. The hook primitive passed strict C11 and ASan/UBSan
against actual SQLite with a minimal fixture: unrelated commit succeeds,
selected ACK fails, prior committed evidence survives, retry succeeds.
This is not an execution of the full three layout owner paths. Final
exact Python blob 088dcc4166b2a161c035adf9bc9172bdf880180e matched Git
and passed py_compile. The exact final summary function was exercised
with 18 synthetic cases x 93 phase receipts (1,674 reused test receipts),
90 phase-summary groups and incomplete case/phase rejection; not 1,674
actual R2 executions.

One default repeat is six layout/journal cases, 84 scripted model
exchanges per case (82 original plus formation and contradictory
comparison), 93 measured owner invocations per case. Three repeats
request 18 independently assembled cases, 1,512 model exchanges and
1,674 owner invocations. All of these are planned executable workloads,
not passed counts. No original C build or actual layout timing trial
was completed in this block. G03/G04/G08/G09 gain source coverage;
G11 gains full matched scripted-owner measurement source, not actual
real-model/executable acceptance. Full original include graph and the
native application build are still blocked by unavailable checkout and
development dependencies in this environment. The current eligible
ledger remains 3 scoped passes / 5 partial / 3 open (27.3% scoped-pass
coverage), G12 deferred. Full alternate-layout host dispatch and mixed
real-model quality/resource acceptance remain outstanding; do not
choose a production topology or deploy.

#### Existing exact-candidate execution order when build access is available

Use the branch HEAD as the candidate, an actual complete Git checkout,
the existing pinned compatibility baseline and empty private output
directories outside the checkout. Preserve all artifacts. From repository
root, with output root set to an absolute new private directory:

```sh
candidate=$(git rev-parse HEAD)
mkdir -p "$out/compat" "$out/pending" "$out/native" "$out/native-san" \
         "$out/layout" "$out/matched"
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" \
    --native-owners --output-dir "$out/compat"
python3 tests/r2_cognitive_pending_compatibility.py --candidate "$candidate" \
    --output-dir "$out/pending"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" \
    --output-dir "$out/native"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" \
    --sanitize --output-dir "$out/native-san"
python3 tests/r2_cognitive_layout_workload.py --candidate "$candidate" \
    --repeat 3 --output-dir "$out/layout"
python3 tests/r2_cognitive_matched_reasoning.py --candidate "$candidate" \
    --native-template "$out/native/run/native-sealed" --repeat 3 \
    --output-dir "$out/matched"
```

Require actual 8 transition / 10 pending / 32+32 restore / 36 layout
trial receipts as appropriate, actual catalog and complete matched
reasoning/foreground/V37 evidence, not merely process exit or planned
counts. Existing mixed disabled/current executable driver still must run
with the workload and model settings prescribed by workbook V40.
No production machine operations are authorized by these detached tests.


### G08/G09/G11 closure block 870ol: original mixed host workload

The existing mixed-adoption executable driver called the original native
writer but unpacked its obsolete three-tuple return. The writer now returns
NativeWrite (IDs and offered/acquired/committed times); the old call raises
TypeError before the first mixed phase can finish. The existing driver
now consumes that receipt and the shared actual transaction-window
summarizer, counting only acquired write intervals overlapping observed
foreground send/reply windows. No new production scheduler path is added.

The driver also has an opt-in --installed-native source path. The detached
candidate core first runs an ordinary native foreground turn with cognitive
enrollment disabled. All five initialized owners and the prior turn are
read back; the existing snapshot tool seals the native-only installation.
The original C --seed-installed boundary 3/4 appends the 53-root semantic
fixture on a clone, with the existing installed-seed verifier checking all
earlier rows, schema and allocation high-water. SQLite backup copies the
verified seed into the stopped private memory owner without replacing its
inode. Other native owners and the marker must be byte-identical during
seeding; original generation, owner identities and seal are checked.
The prior native conversation survives the subsequent mixed run; the
correction case targets the first actual seeded root (base+1), not event
ID 1. The original schema-only mode remains the default. --output-dir
retains successful or failed private evidence, including the source seal,
seed receipt, binary hashes, logs, stores and final result. The accelerated
feedback experiment is separate from normal-cadence V40 measurement.

Focused local evidence: exact updated talk_while_appending slice
168df2e3f2e66c01d30286ba0f0608573cf529d6 and exact original writer blob
715ee681af50483d2f3874d23adb39ecc71ca03b. Two regression methods from
94de515b4b58242d8fb10eb0210dae45b9e55cb2 passed against the slice in a
minimal import shim: actual two SQLite native writes with scripted
foreground observations; deterministic offered-only interval refused.
Old tuple unpacking reproduced TypeError. Separate real SQLite DELETE/WAL
backup primitive checks preserved destination inode, original rows/IDs and
independent sealed bytes. These are scoped tests, not execution of the full
installed-native driver, C seeder, real model or host workload. The new
installed-native source path was source-reviewed against the existing C
seed/verification contracts; full module/native execution remains unverified.

When the complete detached build is available, add the existing mixed
adoption driver to the G08/G09/G11 executable matrix, for example:

```sh
mkdir -p "$out/mixed-adoption"
python3 tests/r2_cognitive_mixed_extended.py --installed-native \
    --boundary 3 --crowd-recall --feedback-revision --history 4096 \
    --turns 32 --output-dir "$out/mixed-adoption"
```

Use independent private directories for boundary 4 and correction trials.
The existing normal-cadence V40 driver and equivalent alternate-layout
host workloads still require actual measurements. No full gate upgraded:
3/11 scoped passes, five partial, three open, G12 deferred. No topology
selection, live R2 run, main merge, or deferred subsystem integration.


### 870om — G11 mixed-scenario input coverage (source and scoped component evidence)

The existing V40 normal-cadence mixed workload now accepts opt-in `--scenario-mix`. It cycles greeting, new experience, exact consecutive follow-up, historical recall, ambiguous historical cue and modeled pocket state; two distinct historical text pairs replace two generic rows inside the same native historical cohort. All planned turns, exact native IDs and content, actual model messages, context checks, resource measurements and failures remain part of the original paired disabled/enabled comparison. Missing context makes the scenario comparison fail after trials, rather than being reported as successful coverage. The generic workload remains the default. Native fixture IDs do not establish model-bound attribution; this is scripted request-context evidence, not real-model answer accuracy or physical-device verification.

Scoped verification: exact scenario module and regression file passed four local unittest cases; exact updated writer passed real SQLite fixture override, invalid-override/no-write and original default append checks. Driver/execution integration was source reviewed; no full core build or executable trial ran. G11 remains open and no eligible gate changes status. Full mixed executable, real-model and alternate-layout acceptance remain required.


### 870on — G01/G02 original initialized installation closure path

The eight original successful compatibility transitions did not include
candidate refusal of a missing or malformed established native role.
The existing compatibility runner now has opt-in `--migration-closure`
(requires `--native-owners` and retained output). After its eighth
successful transition, it seals the candidate's actual stopped five-owner
native installation and three derived roles using the production snapshot
tool. The existing verified topology inventory and explicit partition
report consume that exact seal; schema hashes and mismatches are retained.
A catalog failure on an unchanged verified seal does not skip independent
native refusal trials.

The refusal matrix is fixed: five native owner files, three faults per
owner (missing, non-database bytes, healthy SQLite with wrong owner table),
two candidate compile modes = 30 executable refusal cases. Each starts
from an independent sealed copy at the private compiled workspace path;
the original directory is moved aside unchanged and returned. The actual
candidate binary must exit 1, never announce ONLINE, and emit the exact
native preflight failure for the selected role. Main bytes and inodes,
other native/derived owners, the displaced original, and absence of
durable WAL/journal writes or new provisioning witnesses are checked.
The original role is reinstalled in its private clone; one actual
positive recovery per mode runs the original foreground owner and checks
prior native rows, linked diaries/actions, generation, derived tokens,
durable history and normal shutdown. These are disposable fixtures only.

Three local unittest methods passed against exact new module/test blobs
38fe3d525a084bb1d0d68c188e4e4e6aa4436c53 and
014bf8dbf4562b80cf14311335adbb8904a3e7d0, using actual SQLite shell
fixtures and a mocked launch/recovery callback. The local import shim
contains the unchanged native owner constants and append_receipt helper.
The complete 30-case local orchestration preserves original and sealed
main identities; unrelated exit and unexpected write controls refuse and
retain the failed private clone. This is not 30 R2 runs. The compatibility
integration was source reviewed, not executed. No G01/G02 acceptance
upgrade, no change to production schema or host routing.

Use the existing pinned compatibility runner with `--migration-closure`
when full build access is available. G07's independent initialized-native
restore and ten pending compatibility trials remain required.


### 870oo — G07 original relocated executable restoration

The existing original three-role relocated executable driver could not
reach snapshot capture: source_case requested two separate
`detached-pending` native observations, but the shared native writer
accepted only historical/appended cohort names. Extend that explicit
allowlist by the one existing restore caller's cohort; do not relax
other invalid input checks or change default text/identity semantics.

The existing relocated restore driver now runs from an exact archived
candidate with a private sibling artifact directory. The optional
`--output-dir` retains source and relocated builds, sealed and detached
manifests, actual backup/restore receipt, native installation identities
and schema hashes for all five owners, complete native conversation
receipts before and after relocation/disabled/re-enabled runs, original
binary hashes and runtime logs. Independent relocated native file inodes
are expected; subsequent same-installation transitions must preserve
them. Exact old event and archive identities, allocation high-water,
generation, prior action/diary history, duplicate-text distinct events,
and original derived token/receipt preservation remain required. The
existing disabled then enabled original core continuation is unchanged.
This is a separate actual three-role host fixture, not a substitute for
the 32 ordinary and 32 sanitizer prepared four-role restore cases.

The original exact writer blob 39e1da69c8dd6dbba9c5ab93317ae59573d1f84c
reproduced rejection of detached-pending. The updated exact writer
63615dd120b3152444637c198dd5687c6adcc162 and regression
0c7af405865ffe47a3cd2bb4d591ed7b5b4aa8b8 passed one real SQLite
test: two identical text pairs allocated distinct events 9 and 10
after prior high-water 8; original row and FK integrity retained,
unrecognized cohort still refused. Full original relocated driver
6dceb11b719b950a037f95758ce780c5a703ce94 source reviewed only; no full
native executable, 64-case matrix, or gate upgrade credited.

Retained actual execution in the full build environment:

```sh
mkdir -p "$out/relocated"
python3 tests/r2_cognitive_restore_runtime.py --candidate "$candidate" \
    --output-dir "$out/relocated"
```

The same runner supports an independent sanitizer trial. Keep the G07
full-native checkpoint ordinary/sanitizer commands and ten pending
component compatibility cases as separate required evidence.


### 870op — G01 original native preflight component execution

Isolate the actual shared C startup preflight from the unavailable
full-core/audio build. New standalone fixture extracts the exact native
owner mapping and check_existing_store/verify_initialized_database_set
from r2.c and compiles against the unchanged full provisioning header.
The wrapper supplies the disposable native directory, ordinary exclusive
flock, and central failure diagnostic; it does not launch the R2 core.
It reuses the 870on refusal/recovery fixture orchestration and real SQLite
shells. The compile-mode labels are repeats of the same original shared
preflight, not separately built original core modes.

Exact local Git identities:
  mapping af3c8313439d5fd569f9963626422efec2c477be
  preflight 66c9f3991f8f5c8ca27e0a2efbf00f4bae7d694a
  r2_native_provision.h 6aeb5ce4df5d6af72ee9738aee2fc1c510e2082c
  new standalone driver f5c542496aa59c4e0067b89191af30d9e3e5792c

Strict C11 -Wall -Wextra -Werror -O2 and separate ASan/UBSan builds
passed the complete shared preflight matrix: 15 distinct refusal paths
(two repeats per build, 30 actual executions per build), two restored
preflight acceptances per build, exact original and seed bytes/inodes
preserved. 60 refusal executions and four restored preflight acceptances
in final standalone runs; earlier equivalent direct wrapper executions
overlap these and are not added. Local source reconstructed from exact
Git-verified slices/full header and minimal original owner constants/
append_receipt import shim. Actual SQLite validation rejects non-database
and wrong-table files. No full candidate startup, foreground, production
catalog, or full-core sanitizer result credited.

Reproduce in full source checkout or with the exact extracted source:
```sh
mkdir -p "$out/preflight" "$out/preflight-san"
python3 tests/r2_cognitive_native_preflight_runtime.py --output-dir "$out/preflight"
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
python3 tests/r2_cognitive_native_preflight_runtime.py --sanitize --output-dir "$out/preflight-san"
```

G01 source and original-owner component evidence strengthened; actual
8 transitions, 30 original-core refusals + 2 recoveries, ten pending
cases and full original initialized catalog remain unexecuted. G07
ordinary/sanitizer and mixed-layout acceptance still depend on complete
build access. Fixed ledger remains three scoped passes, five partial,
three open; G12 deferred.


2026-12-16 UTC — P5 Phase G 870oq (G04 host integration source)
Original host was still restricted to three-file recurrent, context and
formation paths. Added explicit compile-only R2_TEST_PREPARED_LAYOUT
fixture adapter with existing-only four-owner startup, exact manifest and
native witness, original worker and yield/cadence budget, actual native
reader and shared model gate, formation/reasoning acceptance, original
foreground context formatting and queue admission, four-owner profiling
and shutdown. Shared original model prompt literals without text change.
Default production routes remain legacy; no layout selection, migration,
new worker, or production execution. Host-policy reasoning honors stable
waiting and model cadence; concept-disabled routing skips concept lane.
Offline compiler and compatibility driver opt in explicitly and validate
actual episodic destination receipts and prepared attachment/close logs.
Source reviewed against owner signatures, full-core compilation and
matched host execution outstanding. This closes a host routing source
prerequisite, not G04 acceptance. G03 single-file host, G08 matched
semantic and G11 resource acceptance remain outstanding. Ledger unchanged.


2026-12-16 UTC — P5 Phase G 870or (G04 matched original host acceptance source)
Added archived-candidate matched host driver: actual source core initializes
five native/three derived owners; duplicate pending events appended by the
original writer; sealed native/derived snapshot restored without activation.
Independent three-role and prepared four-role clones retain original native
identity/generation/catalog/ordered history and original derived receipt
history. The split clone uses existing partition/enrollment and retains the
unused legacy index outside its workspace. Each clone runs disabled,
enabled (foreground plus original native action and diary), and enabled
restart; checks exact pending source IDs/current queue/destination receipts,
distinct duplicate episodes, original antecedent in actual restart model
request, ordered new conversation text/replies, no disabled derived writes,
and source seal preservation. Four-role path must report actual scheduler
units and foreground reads. Exact paired source/target group boundary and
legal pending/replay cut checked after shutdown; pending is not reported
as current. Per-run source, binary hashes, native installation/conversation
receipts, model requests, original logs and result retained. Helpers use
explicit prepared index/knowledge paths only in the opt-in comparison;
legacy callers unchanged. Verified extracted original reasoning and
formation prompt literals exactly equal shared header source literals.
No full executable or sanitizer execution performed in this environment;
no acceptance or percentage upgrade. G03 host and G08/G11 remain open.
Run from complete checkout:
  mkdir -p "$out/prepared-host"
  python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --output-dir "$out/prepared-host"
Repeat in an independent empty output with --sanitize. Not a substitute
for separate adopted semantic/fault matrices or real-model/resource runs.


### 870os — G03 original-host single-file fixture route (source integration)

- Added explicit mutually exclusive offline one-file build routing to the original native worker and foreground callbacks. Existing-only merged owner; independently supplied source-manifest/catalog/schema/lineage expectation; original native witness, directory lease, physical path checks, no create/migration/production selection. Original production and four-role routes remain separate.
- Reused one-file scheduler, source readers, exact foreground context, formation admission and parsed decision acceptance, bounded concept selection/refresh, extended audit/staging and original shared model prompts/gate. Formation input is not discarded by maintenance visits. Shared model interval and priority yield checks remain; separate recent-turn priority and measured cadence equivalence still need closure.
- Extended the archived matched original-host driver from two layouts to three (three-role, prepared four-role, one-file) with an independently assembled merged file, separately retained original files, logical identity checks distinct from physical application ID, explicit role-local stage history, pending receipts and disabled/restart foreground comparison. The driver is not real-model acceptance.
- Status: source changes only. No complete native executable compilation, ordinary/sanitized host acceptance, measured cadence parity, or gate upgrade claimed. G03/G04/G08/G09/G11 remain gated by their original workbook evidence; G01–G11 ledger unchanged (3 scoped passes, 5 partial, 3 open). Existing production selection and deployment untouched.


### 870ot — G03/G04/G11 original-host supplemental recent work

The detached one-file bounded recent helper only permitted visits within
an existing durable historical range. The host requires independently
observed appended native work while that history is still in progress.
Added opt-in host feed/supplemental dispatch using the original shared
recent-anchor reconciliation, a single identity-bound selected-scan
snapshot, exact native reader, generation/rewind rejection, pre/post
unchanged scan checks, no historical checkpoint or gap mutation, and
original bounded paired-maintenance boost. Direct detached callers retain
their bounded helper and lane rotation. Both alternative host routes pin
startup history before accepting foreground input when native bounds and
placement are available; four-role uses its existing prepared owner.
Both emit actual recent-visit/admission counters, and one-file includes
recent backlog and active extended delivery in its bounded idle slice.
Added real-schema regression source to existing single-file exercise:
pin 4, append 5, yield preserves cursor, supplemental admission of 5
precedes history, exact durable cursor unchanged, rewind refused, later
historical replay finds same job. Full C integration regression not run
in this environment. No production routing change or gate pass credited.

### 870ou — G11 matched original-host resource workload matrix (implementation)
- Added opt-in V40 `--layout-matrix` with disabled, three-file, four-file, and one-file original-host trials. Paired observation plans retain seven independent trial identities per repetition (four with a single observer mode); rotate order rather than treating distinct physical layouts as one enabled mode.
- Build and stop the original candidate host once, seal/restore its actual initialized native owner set including duplicate pending turns, native actions and diary history. Each timed trial gets an independently relocated copy, verifies native owner/generation/schema/history and original action preservation, then appends identical historical corpus. Record exact common initialized seed digest; disabled trials retain the derived originals outside the timed workspace without opening them.
- Reuse the same private layout assembly helper for G03/G04 original-host and G11 matrix, with retained original files and explicit physical paths. Original V40 default remains unchanged. Retain model-input/scenario evidence, foreground and writer timing, live drain, restart, shutdown and per-placement process/SQLite file resource observations. Record a checked closed split projection cut, including whether current; a pending cut is not semantic equivalence.
- Added per-placement SQLite profile role handling and pinned report verification of the complete inventory, layout identity and common source. Added receipt-level regression source.
- Source implementation only; matrix and new receipt regressions not yet executed here. Full checkout/native build environment remains unavailable. G11 not accepted; no change to fixed G01–G11 scoped coverage or production layout/host behavior.
- From a complete checkout: `python3 tests/r2_cognitive_mixed_workload.py --layout-matrix --scenario-mix --history 4096 --turns 32 --batch 4 --context 8192 --concurrent-writes --restart-before-drain --drain-seconds 180 --drain-observer paired --resource-baseline-window --repeat 2 --output-dir "$out"` (14 planned trials; scripted model; no actual model-quality claim).

### 870ov — G11 repeated measurement evidence and scoped execution
- Added per-layout/per-observer descriptive measurement summaries, keeping the seven paired modes distinct. Preserve completed and failed/not-started trial inventory, median/range/sample standard deviation of measured foreground, archival, lookup, writer wait, resource, restart, shutdown, and live-drain observations. Report per-cohort sampled pending duration, progress/complete visibility and acknowledgement regression. Missing measurements remain null, not zero; no cross-restart counter subtraction, pooled percentiles, cold-cache assertion, or topology recommendation.
- Executed seven scoped Python unittest methods successfully: four receipt/planner cases and three descriptive summary cases. The two exact committed planner/validator function extracts were Git-blob verified (df7026334914179e75a289cb0d1dd74d22a032b9 and 078a766670c9b3c7427c6848038dfad2f27869cf), with exact receipt test blob 004509e6a1b1b114c424640c36d5f4c558319c03; the complete summary module and test matched e6bd9f21ebff08dc19d6f3df089614966d98c4d1 and 926dd465c960b87464de41db86ef054e45a493bd. The extracted-function run does not verify the full executor or compiled original host. The summary tests use constructed measurement receipts and are not real performance measurements.
- G11 has the matched workload implementation and report aggregation; exact native workload execution, baseline/current measurements, real-model quality and full acceptance still outstanding. No gate upgrade; no deployment or physical selection.

### Audits 870ow–870pf — original-host closure and sampled recent-priority evidence

Source checkpoint: `502ad038977931a4aa42e586826d98d297697679`, 16 commits ahead of
`5e0977f11a39619f976a5fe1f671e362bbcc7cfb`, zero behind. No production
topology, native ownership, deployment or deferred integration changes.

- G03: propagate the actual single-file placement through pending-progress
  acceptance; remove inherited legacy storage path overrides only for the
  alternate experimental hosts.
- G03/G04: rotate optional-lane priority after the actual used lane (including
  fallback), matching the original scheduler. Count slices, fast slices and
  foreground skips in both experimental hosts. Keep process-specific cadence
  summaries distinct across restart; missing observations remain null.
- G08/G09: perform the owner action/diary before the final conversation marker
  in the matched restart fixture (legacy default order unchanged). Require the
  actual new reply, exact prior dialogue at retrieval and answer request
  boundaries, preserved owner rows after restart, equivalent model controls,
  and exact current native revision/digest and receipt stages for common
  pending events. Do not require equal dynamic context hashes.
- G11: in the matched V40 matrix, trace the independently appended cohort
  alongside foreground turns. An observed witness requires an unfinished
  selected historical scan containing remaining historical IDs and an admitted
  current revision of an independent append beyond both the scan bound and
  original historical cohort. Queue/index snapshots remain ordered and
  conservative. Retain the first live-drain witness with sample bounds and
  retain foreground/restart witnesses; do not use stopped observations.
  Report witnessed trial counts by physical layout. A missing witness is
  inconclusive, not evidence of starvation or a passing priority check.
  No extra polls are inserted into paired observer modes.

Scoped component evidence: nine methods passed locally (four original-host
closure and five recent-priority interpretation). The former includes a
strict C11 -Wall -Wextra -Werror dispatch comparison of the original helper
and both experimental branches with stub callbacks; Python tests exercise
selected functions with mocks. The latter uses constructed observations,
not actual runtime activity. Both committed test file blobs and the tested
source extracts were matched by Git object hash. Test blobs:
`9e870699301ef1c5df005e886373a9995937de3c` (host closure),
`48f70acec974d277f5d8b87b76360402133bc4db` (recent priority).
Recent-priority function extract:
`9f8ad567ad37173aef878b05d46ef60833bb7d28`.
Full host-closure source extract receipts: original dispatch
`b7ddd89be40fc43d5f61db03a06aaa772e3c4f3d`, single dispatch
`53ae11dd01ed7152169521adf27d865db212b031`, prepared dispatch
`1b139ab7869e494afa2fc0c82c0f561ecb675bb4`, run_case
`13aaf9d3dc602d1494c08921581670001d8774d8`, matched request/controls
`014c18ee461f429134041caae949a0373da4fbfe`, workload receipts
`d4930ec007c630b6b31cb01b03927ac93cb08ac4`, cadence parser
`320f190da3e8c51a07eacaaf18a6a12cfb913d31`.

Re-run these scoped tests from a complete exact candidate checkout:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_host_closure_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_recent_priority_test.py -v
```

The full checkout/native build environment remains unavailable (no local
complete checkout or libpulse development metadata/header). No original
native executable run, actual priority observation, actual latency/resource
measurement, or sanitizer pass is claimed here. The V40 integration changes
were source-reviewed; their full execution remains pending. Do not promote
any workbook gate based on these component passes.

Reproducible remaining acceptance sequence, from an exact complete checkout
with development dependencies and a fresh output root outside the repository:

```sh
candidate=$(git rev-parse HEAD)
mkdir -p "$out"/{compat,pending,native,native-san,relocated,relocated-san,prepared-host,prepared-host-san,layout,matched,v40}
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --output-dir "$out/compat"
python3 tests/r2_cognitive_pending_compatibility.py --candidate "$candidate" --output-dir "$out/pending"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --output-dir "$out/native"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --sanitize --output-dir "$out/native-san"
python3 tests/r2_cognitive_restore_runtime.py --candidate "$candidate" --output-dir "$out/relocated"
python3 tests/r2_cognitive_restore_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/relocated-san"
python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --output-dir "$out/prepared-host"
python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/prepared-host-san"
python3 tests/r2_cognitive_layout_workload.py --candidate "$candidate" --repeat 3 --output-dir "$out/layout"
python3 tests/r2_cognitive_matched_reasoning.py --candidate "$candidate" --native-template "$out/native/run/native-sealed" --repeat 3 --output-dir "$out/matched"
python3 tests/r2_cognitive_reproducible_workload.py --candidate "$candidate" -- --layout-matrix --scenario-mix --history 4096 --turns 32 --batch 4 --context 8192 --concurrent-writes --restart-before-drain --drain-seconds 180 --drain-observer paired --resource-baseline-window --repeat 2 --output-dir "$out/v40" > "$out/v40-pinned.json"
```

Keep existing real-model, mixed adoption, ordinary/sanitized, failure and
rollback criteria; scripted V40 alone does not satisfy real-model accuracy or
all durable interruption coverage. Review the sampled priority comparison
separately from execution completion. Use absolute output paths for pinned
archive runs. Preserve every retained failure receipt.

Ledger unchanged: G05/G06/G10 scoped passes (3/11, 27.3%); G02/G03/G04/G08/G09
partial (5/11, 45.5%); G01/G07/G11 open (3/11, 27.3%); G12 deferred.
These are documented gate categories, not weighted source-completion
percentages. The four source-change groups above are implemented, and all
nine scoped test methods passed, but a whole-phase source percentage cannot
be established by simply counting audits or substituting component passes.

### Audits 870ph–870pn — original-host projection and model measurement closure

Source checkpoint: `1dfd3fb0cc9e417dd62b85e9354b511d92b23dad`, 16 commits
ahead of 870pg, zero behind; 15 changed files (+790/-7), before documentation.
No production host routes, native ownership, model defaults, deployment,
main merge, or deferred functionality changed.

- Corrected a misplaced restart-process assertion introduced in 870pe.
  It was at the wrong indentation in the foreground checkpoint block and
  made the mixed driver syntactically invalid. The restart assertion now
  follows the actual restart checkpoint; the foreground assertion stays
  in its original checkpoint block. Full driver execution remains open.
- G11 now observes every actual scripted-fixture model request and
  successfully written response in each private trial, including exact
  payloads and an independently hashed transcript. Initialization, initial
  process, and restarted process traffic are distinct. Foreground answer,
  retrieval planner, formation, concept reasoning and other requests
  are counted separately. Missing response and token counters are not
  treated as zero; text-byte observations are not tokenizer estimates.
  The opt-in observer leaves the ordinary fixture replies unchanged.
- G11 fixed-context real-model replay source is implemented separately:
  require complete matched scenario trial inventory, common source
  identity, exact request/control/context receipts and transcript hash.
  Replay original foreground payloads without reconstructing or changing
  them against an explicitly pinned loopback Ollama model tag/digest,
  record quantization, server version, actual reported prompt/output
  token counts, durations, raw replies, and failed/in-flight identities.
  Record scenario-specific human-review expectations without inventing
  quality scores. A resource failure does not erase independently valid
  matched contexts. Replay is not interactive real-model R2 acceptance,
  does not control the server's cache, and never executes model actions.
- G04/G08/G11: fixed the shared matched-host projection reader's
  connection contract. The original generic read-only connection omitted
  foreign_keys and recursive_triggers required by actual source_identity
  and target_identity. Set and verify these plus query_only before the
  transactions. Retain mode=ro. Both original layout assembly and stopped
  projection observation now use the correct contract.
- G11: native turn drain and projection completion remain separate.
  The existing closed split projection must be current to credit complete
  V40 acceptance. Pending/missing cuts are retained by result index and
  reject complete acceptance without discarding valid performance results.
  The pinned wrapper independently recomputes this receipt rather than
  trusting a nominal pass. This is the existing equivalent-functionality
  requirement, not a new numerical performance threshold.

Actual local component execution: 23 unittest methods passed. Full tested
model observation, replay and receipt modules and new test files were
matched against the committed Git blob identities. The five recent-priority
methods from 870pf were independently rerun on the exact witness extract
and test file. The updated five layout receipt methods used the exact
planner and pinned validator extracts. Two actual SQLite DELETE/WAL
reader-connection methods used the exact ro/projection_ro extracts:
correct settings, read-only refusal, unchanged main database bytes.
The five replay tests used a controlled actual loopback HTTP server,
including 24 matching request payloads and a foreign-model failure.
No real Ollama model was invoked. The 870pc four-method host regression
was not independently rerun in this workload; retain its earlier claim
as historical rather than new execution evidence.

Evidence (Git blob SHA-1):
- model observation: 8db23fec29520419519bb5275d8f7aee745b747e
- model observation tests: 3b79ccc54a25a874ecc505ab5b0c3bee0cc88942
- model replay: 48f10aba92bd23916e3d630fec1b9b65ad799681
- model replay tests: 07100ebcbfa1f55b40792017861c7a8b29f7e9e6
- workload receipts: c7baa882e90dbd0bb57349d8462b09c7d58741dd
- projection completion tests: 74e0e00cda638644275eeb452cb83788ac6664d0
- projection reader tests: 458f3e083840c85e52fb6784952474db13fa124c
- updated layout receipt tests: fef870cdef260ea6617edadb69bbc605a7e3a1ee
- ro/projection_ro extract: c93df25a8af8766c4c6ad9202e29b914bdb18171
- acceptance_errors extract: e3e9711467345bca64c36ffb4d22f79fe1496715
- layout_trial_plan extract: caa647bac723caa60f4b6f2721856a1effd8fd68
- recent-priority witness extract: 9f8ad567ad37173aef878b05d46ef60833bb7d28
- recent-priority tests: 48f70acec974d277f5d8b87b76360402133bc4db
- unchanged scenario source: eff1c61c2628f47f1149d694fd1146a7e4b70a80

Reproduce these scoped methods in an exact complete candidate checkout:
```sh
for test in recent_priority model_observation model_replay projection_completion projection_reader layout_matrix_receipt; do
  python3 -B -m unittest discover -s tests -p "r2_cognitive_${test}_test.py" -v
done
```
After the existing exact pinned V40 scenario layout matrix has retained
its complete trial inventory in an absolute private output directory,
the offline replay entry point is:
```sh
mkdir -p "$out/model-replay"
python3 tests/r2_cognitive_model_replay.py --workload-root "$out/v40" \
  --output-dir "$out/model-replay" --model "$model_tag" --digest "$model_digest" \
  --port 11434
```
Use the actual recorded model tag and independently established installed
model digest, never a guessed digest or an automatic model substitution.
Run only in a separately authorized local model environment. Actual model
quality/attribution review and full interactive acceptance remain open.

Environment inspection in this workload confirmed no complete checkout
or libpulse pkg-config metadata in the local container; compiler and
Python SQLite are available. No unchanged DNS retry was made. The complete
mixed driver and fixture server integration were source-reviewed, not
imported/executed together locally; isolated source tests do not certify
the full executable. Remaining G01/G02 original compatibility/catalog,
G03/G04/G08/G09 native host semantics and interruption/restart, G07
64 restore and ten pending compatibility cases, G11 36 delivery trials,
mixed native measurement and real-model acceptance remain required.
Do not merge, deploy, select a topology, or promote a gate based on
these scoped tests. Fixed ledger: 3 scoped passes, 5 partial, 3 open,
G12 deferred. Whole-phase source percentage remains unestablished.


## 870pp–870pt — return to G01/G02 dependency-order closure

G01 (CI21, V38–V39): preserve the original eight-transition matrix.
Explicit migration closure now adds two equal-text conversations through
the actual legacy disabled executable, retains their separate native IDs,
and tracks all disabled-transition conversations until the next attached
transition has drained their exact current revision/digest receipts. A
distinct current episode and original anchored receipt are required for each
event; text equality is not an identity rule. All prior native file/generation,
conversation, action/diary, derived token and immutable-history checks remain.
The closure also still performs its 30 detached native startup refusals and
two independent recoveries. The ten old/new pending compatibility cases are
separate existing requirements, not replaced by this change.

G02 (CI22): the former table-only declaration comparison did not establish
explicit index, trigger and foreign-key ownership. The original initializer
inventory is expanded using the actual 41 owning source headers, including
generated trigger families, role-local stage/manifest/audit names and grouped
composite FK column order/actions. The expected role-local instance counts
are:

| Role | Tables | Explicit indexes | Triggers | Grouped FKs |
|---|---:|---:|---:|---:|
| Workspace | 45 | 13 | 101 | 54 |
| Queue | 4 | 2 | 0 | 1 |
| Index | 53 | 20 | 73 | 51 |
| Total | 102 | 35 | 174 | 106 |

The strict comparison is used by the original topology report. It binds
the declaration inventory to the actual archived candidate's source blobs,
checks missing/extra objects and owning tables, checks actual grouped foreign
keys, and retains observed schema hashes and role namespace collisions.
It does not infer matching SQL bodies solely from matching names. The G01
closure also collects all five native owner catalogs under the same verified
seal; these actual native observations are separate from the derived source
declaration match. Unresolved native trigger/view compilation is retained,
not silently equated with runtime parity. The old table-only comparator
remains available for existing scoped fixture callers.

### G02 original application boundary trace (source review)

Reviewed original physical role dependencies, not SQL ATTACH assumptions.
N = original native owners; W = workspace; Q = queue; I = index. The
following are original-runtime durable handoffs feeding the G03/G04
equivalence and G09 interruption requirements. A cross-role arrow is
not a claim of an atomic transaction across independent files.

| Boundary | Source function / header | Read/write and commit order |
|---|---|---|
| Runtime enrollment | r2_ci_runtime_prepare, r2_ci_runtime_set_publish / r2_ci_runtime.h; scheduler open / r2_ci_scheduler_runtime.h | Preflight distinct physical owners. Initialize I, Q bound to I target, W bound to target/journal; recurrent binding checked; scheduler publishes runtime-set identity. |
| Original historical source admission | r2_ci_turn_publish_checked / r2_ci_turn_bridge.h; r2_ci_turn_queue_scan_step_readers / r2_ci_turn_queue_scan.h | Native scoped reader resolves N; I refresh commits exact revision; Q admits revision receipt after binding check. I scan checkpoint follows successful visit in r2_ci_turn_scan_step_mode. |
| Deferred historical repair | r2_ci_turn_gap_repair / r2_ci_turn_feed.h | I selected scan and generation checked against native bounds; N resolved; same I revision then Q admission; I gap repair saved only after successful admission. |
| Consolidation and ACK | r2_ci_coordinator_tick / r2_ci_coordinator.h; r2_ci_job_process_revised_checked, r2_ci_job_replay_ack_checked / r2_ci_consolidation.h | Q exact claim commits; N verified outside I writer; I commits anchored episode/member/receipt; exact I receipt re-read before Q ACK. On failure, no false ACK; defer/supersede or replay retained claim. |
| Change journal delivery | r2_ci_delivery_step_using / r2_ci_delivery.h | W cursor and I target/journal validated; I exact event read; W dependent thread reconciled against I; W cursor compare-and-checkpoint after successful reconcile, not before. |
| Foreground read and formation admission | r2_cognitive_turn_metadata, r2_cognitive_formation_publish / r2.c | Existing native retrieval provides selected IDs and exact cue; read-only bound I supplies metadata; N authoritative conversation commit precedes optional Q offer. Failure cannot undo original native turn. |
| Formation result and ACK | r2_ci_scheduler_formation_next_mode, r2_ci_scheduler_formation_accept / r2_ci_scheduler_runtime.h | Q exact pending offer; I result replay or model input preparation; checked native source and I candidate/result commit; Q finish only after success and binding recheck. |
| Concept checkpoint / reasoning acceptance | r2_cognitive_reasoning_tick / r2.c; r2_ci_concept_thread.h | W current thread/checkpoint and I source review; Q/I binding; exact model input prepared through native reader and shared model gate. Selected checkpoint transition commits W after exact review. |
| Classification delivery | r2_ci_reasoning_pending_step_range / r2_ci_reasoning_pending.h | W receipt read; I exact replay check; otherwise all considered N revisions refreshed, I classification transaction finishes or rolls back capacity refusal, then W terminal ACK after binding recheck. |
| Knowledge delivery | r2_ci_knowledge_pending_step_sweep_range / r2_ci_knowledge_pending.h | W intent read; I existing result check; native-source freshness checked; I result commits before W terminal acknowledgment. Changed input obsolete; unavailable input remains pending. |
| Extended staged delivery | r2_ci_extended_transfer_step_range / r2_ci_extended_transfer.h | W pending decision + sealed source; I replay or header/frame commits, durable verify and native freshness; I publication transaction finishes before W terminal finish. Separate frame and publication cuts must be tested. |

This trace covers the principal original cross-file commit/ack boundaries
and foreground owner callbacks. It is not an exhaustive SQL call graph,
proof of all same-role writes, or proof that the alternate host adapters
preserve every source behavior. Remaining actual complete initializer
catalog and executable boundary acceptance are not waived.

### Verification and remaining gates

- Source commits: 3479e8a8f405e28eed6b0e6e94b1444b95bf891e through
  ba3eb04124051c889ddb04904b849797b4c9cbe7 (nine commits).
- Reviewed table/index/trigger and FK declarations were checked for role
  assignment, duplicate role-local object names and FK target/column
  arity using the committed declaration text; no inconsistency in that
  scoped static check. Counts above are expected declarations, not actual
  initialized database observations.
- Three scoped local checks passed. Actual committed function extracts
  were compared by exact ASCII length and FNV-1a: ownership comparator
  and grouped FK helpers 4358 bytes / e7a68f0f (source blob
  2827c4f081d26c1ad1377857d294ca62d63748f5); migration helpers
  2735 bytes / 4c82ed63 (source blob
  3f3433be6abb6169b4908464b840f7e4bf38ed4c). The local ownership check
  used real SQLite schema rows and PRAGMA foreign_key_list with controlled
  expected declarations; migration checks used controlled native and
  progress callbacks, including stale revision, collapsed episode identity
  and missing ACK rejection. No full candidate import/build or original
  initializer execution was performed by these scoped tests.
- Retained repeatable regression entry point for a complete checkout:
  `python3 -B -m unittest discover -s tests -p r2_cognitive_migration_inventory_test.py -v`.
  The complete committed entry point, including the actual full-header
  source receipts and catalog integration, remains unexecuted here.
- G01/G02 executable acceptance remains outstanding. Do not promote
  either from scoped source checks. The existing ordered gates remain:
  G01 open; G02/G03/G04/G08/G09 partial; G05/G06/G10 scoped passes;
  G07/G11 open; G12 deferred. Continue independent source gaps in
  workbook dependency order, with G03/G04 native layout parity next,
  not an expansion of G11.


## 870pv–870pw — G03/G04 independent original-placement rollback

The previous matched original-host executable driver tested disabled startup,
alternate activation and same-placement restart, but did not actually return
to the retained original three-role placement after alternate execution.

The existing archived driver now adds an independent original-core rollback
for each one-file and four-file result. It captures the stopped alternate
host's current authoritative native owners with the three original derived
owners from the single verified saved cut. The derived files are never
assembled from a newer workspace/queue and an older index. The production
detached snapshot/restore checks the complete source seal and handoff
lineage; the fixture relocates the resulting set and compiles the original
three-role runtime for this separate workspace. It requires:

- all original native generations, exact ordered conversations, action and
  diary ownership, schema identities and current native main bytes retained;
- exact original derived token set and durable history at the restored cut;
- the original core's real retrieval planner and answer receiving the exact
  previous dialogue after rollback, with model/control parity between the
  two independent rollback cases;
- recovery of original pending and all newly appended native conversations
  through current-revision exact anchored receipts and distinct episodes,
  preserving saved terminal history;
- unchanged alternate source native main files, physical derived bytes,
  action contents, and unchanged original/restored snapshot seals.

The original derived cut intentionally predates the alternate execution.
This is an explicitly detached saved-cut rollback/backfill experiment, not
a claim that later alternate derived-only decisions have been migrated to
the old cut. The alternate placement remains intact for inspection.
Transient native SQLite WAL/SHM observations are not durable identity.

Source commits ecc416de8a0def586f450d9b4419a7d0927bc8ff and
e048ad63cecb0330d2cfb60cc025564bf50249d3. The updated archived driver
blob is 861026271fdd9e590c069bb1f383140243bd9efc. Its new orchestration
was reviewed against the actual snapshot/restore and compatibility APIs;
no original-core rollback execution or sanitizer result was obtained
here. G03/G04 remain partial. To execute from an exact complete candidate
checkout, separately for normal and sanitizer builds, retain a new empty
absolute output directory:

```sh
python3 -B tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --output-dir "$out/host"
python3 -B tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/host-asan"
```

The full original executable, its independent rollback and four-file
projection/invalidation semantics, G07 original restore, G08/G09 semantic
and durable interruption gates, G11 actual trials and G12 authorization
remain distinct. No gate status or whole-phase percentage is promoted by
these source changes. No deployment or topology selection.


## 870pz–870qd — G04 actual-host projection restart acceptance source

The 870py checkpoint already contains both independent original-placement
saved-cut rollback paths; do not reimplement them. The remaining G04
projection prerequisite is distinguished from native-turn delivery. A
stopped current projection must have equal source ACK, destination receipt
and source group head AND identical typed canonical/projected row digests.
Live polling uses only a single source snapshot as a readiness hint, not
an assertion about an independently sampled target. Existing optional
receipt readers continue to report legitimate pending cuts.

The matched prepared-host runner now includes two independent additional
restore cases: source group committed / destination absent, and destination
committed / source ACK absent. Each starts from the common original sealed
input, selects the two actual distinct pending native conversation IDs and
stages their canonical reference allocations using the existing private
group writer. No native record, revision, episode, model result or queue
ACK is fabricated. The independent destination commit is made only in the
second case. All four derived databases, five native owners, native
witnesses, projection manifest and original action file are copied as
standalone exact bytes into a new private fixture path. No live installation
or production restore feature is introduced.

The original prepared-layout compiled host must recover the selected
group, retain the exact immutable group seal and one destination receipt,
preserve both original reference IDs as their actual native episode
anchors, consolidate the pending conversations, retain earlier durable
history and original native owners, accept a subsequent foreground turn,
and shut down with a current exact projection. The saved source cut and
original seal must remain unchanged. This is a protocol-staged interruption
fixture, not a claim to have interrupted an executing C host at the commit
instruction. No changes to production routing, runtime cadence or schemas.

Scoped verification: four new committed regression tests executed locally
with real SQLite files, controlled group writer/cursor callbacks and
actual restoration and receipt-check helpers. All four passed, including
pending source-only restoration, destination commit without ACK rejection,
corrupted destination receipt / equal cursor but different row rejection,
and nonstandalone/existing destination refusal. Exact module Git blob:
b68f3be092957461587aceeff141a3cb1b68bdaf; exact regression test:
857c509dd7a50f4e9ff99a18dae62375c1ba5761. Extracted layout functions:
3732 ASCII bytes, FNV-1a f73ef4e7, source blob
2a4e7da6096325a3d84140f046d5848d6ea5f2b2. The full Python projection
protocol and native C executable were not executed by these controlled
component tests. Source changes through bc27adb4116b7bf5762e86d61d4a4c64c2a1b9d9.

Reproduce in a complete archived candidate checkout:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_projection_restart_test.py -v
python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --output-dir "$out/prepared-host"
python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/prepared-host-san"
```
Both executable suites remain unexecuted locally. A live readiness hint
may be superseded by a later recurrent source write before shutdown;
only the final stopped row/receipt check credits current acceptance.
G04 remains partial. Neither the existing rollback paths nor the new
protocol-staged restart path substitutes for G07 ordinary/sanitized full
native restore or G09 original-owner failure/restart acceptance.


## 870qf–870qk — G09 original-owner delivery identity fencing

The original three-role delayed knowledge and classification paths must not
authorize a terminal decision against a different coordinator after native
owner I/O. The original extended-transfer path must not report a terminal
receipt until the independent workspace ACK has actually succeeded.

Implemented target and journal binding through the legacy native observation
callbacks, coordinator revalidation before destination publication and before
terminal knowledge ACK, and original extended freshness/publication/replay
binding checks. Extended delivery starts with zero receipt and PENDING output;
only successful independent ACK publishes terminal output. A rejected ACK
leaves the committed destination available for exact replay without repeating
native evidence I/O. Extended source observation append additionally checks
the same stage epoch and index binding inside its transaction. Existing named
and layout-specific entry points remain compatible; no new namespace,
schema, model, production routing, or topology selection.

Source commits:
- 0a2de0b0d57c12c64c93c5b3bc8414f6cda02b70 (knowledge)
- dbf18e81898c8237c06058d9477be77eedd5e86e (classification)
- 7a1de1cf956dd5baa891b89e36bb833a89f8d606 (extended delivery)
- b15d8bc73bf65d9c88c777a596cbf6cb6752d58a (knowledge regression)
- 4dd4e4567ad5fe0dbc89396654cd4a56afc7a9f6 (classification regression)
- a41f2e7c11ccb509f05fdb8a1cfbfa2072a519f0 (extended regression)

Native integration fixtures now contain target/journal/queue replacement
during actual native callback and independent failed-ACK output assertions.
Files: tests/cognitive_knowledge_learning_runtime.c,
tests/cognitive_reasoning_runtime.c, tests/cognitive_extended_semantic_runtime.c.
Their full original-header compile and execution remain required.

Local scoped verification: exact committed knowledge and extended range-step
function extracts (4272 bytes FNV-1a 1c3dc82a, and 3717 bytes FNV-1a 6d7946d1)
compiled with C11 -Wall -Wextra -Werror -pedantic against real SQLite and
controlled dependency callbacks. Source header blobs respectively
27bcdf8a4053bde7563f2766b207b470079bba14 and
20b54b6a206fb310de02885499f1778fcff4d42c. Nine distinct orchestration scenarios
passed both ordinary and address/undefined sanitizer builds (18 executions):
normal knowledge completion; queue replacement before result and before obsolete
ACK; journal replacement through controlled bound callback; rejected knowledge
ACK and exact no-read replay; bounded cumulative sweep; extended queue
replacement before publication; journal replacement inside publication
transaction (rollback); rejected extended ACK and no-read replay. These were
controlled component probes with SQLite tables and triggers, not the full
original native readers, schemas, lower-level freshness functions or C host.
The classification change is source-reviewed and integration test source
added, not locally executed. No additional complete gate is claimed.

G09 remains partial; G04 stopped-current host recovery also remains unexecuted.
A complete candidate checkout, native dependencies, and archived acceptance
runs are still required. Continue the existing workbook rather than opening
additional speculative audit lanes.


## 870qn–870qs — G08 installed host semantic acceptance across physical layouts

The existing matched reasoning driver covers original 53 assessment roots,
27 synthesis pages and adoption through the detached original owners. The
existing mixed adoption/feedback driver previously addressed only the
three-file original host. Reuse that actual model-bound foreground,
formation, comparison, classification and disputed-followup path across
all three layouts, instead of defining a second semantic protocol.

New tests/r2_cognitive_mixed_adoption_matrix.py pins the candidate archive
and prepares one actual installed native/derived source per seed boundary.
The existing native core bootstrap creates all five native owners, and
the existing original C semantic seeder creates the accepted operation.
The new private C witness helper holds the original native/derived locks,
requires existing owner files and a matching original runtime-set binding,
and calls the original native witness publisher without a scheduler step
or SQLite write. Python verifies unchanged native/derived main bytes
around that publication. The original detached snapshot/restore
procedures seal the full installed source. Each layout starts from an
independent clone of the same source, with matching native generation,
initial conversation IDs/content, original semantic receipts and role
tokens. The original source and seal remain unchanged.

Matrix scenarios: accepted decision before publication (boundary 3);
destination published before ACK (boundary 4); corrected native basis
before publication (boundary 3). In positive cases require actual mixed
host adoption recall under topic pressure, real later foreground
contradiction, exact original formation and reasoning input,
classification/delivery, and disputed follow-up with the original result
retained but no longer described as current. Corrected case must not
publish. All cases drain the actual final foreground turn. Compare
complete native corpus, common initial identity and model controls,
preserve exact observed model request/response transcript, and require
current verified canonical projection in the split case. An operation
that completes before the second host process is not falsely reported
as pending across that restart: the common seed itself establishes the
selected prior stopped interruption cut. Legacy standalone mixed
fixture retains its existing stricter live restart boundary assertion.
Default layout, native prompts/models and production dispatch unchanged.

Six source/test commits from 294bcbdf34ebf34b0272e436e2aab5a87e3252ae
through 6b8bfff0bf7c2cc95f906f518223df08b27e6ca8.
Four focused unit methods executed locally: actual SQLite owner
routing and exact feedback readback in three physical placements,
invalid role/layout refusal, matched corpus/control/identity/projection
and terminal delivery refusal, corrected-basis refusal. Initial run
found unknown layout raised KeyError before intended validation;
870qs corrected source and all four methods passed on rerun. Exact
regression test blob 1bb7eaa5861c4f6ebb63f7e866caec4231d5f8be;
full workload receipt module c7baa882e90dbd0bb57349d8462b09c7d58741dd.
Verified ASCII function extracts by length/FNV-1a:
layout definitions 974 / 687b2c14; semantic routing/status 1370 /
3d1d8b0c; feedback delivery 4275 / fbf72acb; matrix comparator
2270 / a23b48eb. These tests use real SQLite fixture rows, not the
original C initialization/semantic owner graph. Full mixed driver,
witness helper, common seal/restore orchestration, original native
host and actual real-model inference have NOT been executed locally.

Reproduce from complete candidate checkout with separate empty
private output directories:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_mixed_adoption_matrix_test.py -v
python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --output-dir "$out/adoption-matrix"
python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --sanitize --output-dir "$out/adoption-matrix-san"
```
Nine ordinary and nine sanitizer host trials are defined, not credited
as completed. G08/G09 remain partial pending actual executable results.
The existing matched full assessment/synthesis C driver, original
compatibility, native restore and V40 acceptance still apply separately.

## 870qu–870rc — Actual row proof and full host learning sequence

G04/G11: stopped V40 projection observations now opt into canonical typed
row-image validation within the same source/target transactions. Current
cursor equality without actual row verification is missing acceptance
evidence, even when the native queue is fully drained. Valid pending cuts
remain reportable, and a pending cut cannot claim current row verification.
The existing strict projection receipt mode and ordinary runtime are
unchanged. Workload completion and pinned matrix acceptance now require
this evidence. Earlier cursor-only receipts cannot be promoted.

G08: extend the installed host matrix with the original C seed boundary 6
(initial unassessed concept, no accepted decision). Use the existing host
reasoning request callback and only offer a scripted choice when the actual
serialized native root, utterance, revision and slot match, or the actual
synthesis page and prior interpretation are present, or a complete synthesis
advertises a valid layout-local adoption seal. No SQL inserts advance the
learning state. The host must persist 53 distinct native assessment receipts,
27 ordered synthesis ranges, and one explicit applied adoption matching the
observed request/response records before subsequent contradictory foreground
experience. The receipt validator joins actual persisted source/assessment
rows and checks the reasoning receipt, exact source revision, digest equality,
synthesis page input receipts, and final adoption seal. Each placement starts
from the same independently restored native and derived seed. Compare native
root/revision sequences and synthesis ranges, not layout-local seal bytes.
The initial no-decision state is permitted only for this fixture boundary;
existing pending-operation tests retain their checks. The second process may
resume unstarted, pending, or already applied work without a false claim of
an interrupted pending decision.

The installed host matrix now defines four scenarios across three layouts:
adopt, ack-replay, corrected, full-review. Twelve ordinary and twelve
sanitized host trials are defined, not executed. The full-review scenario is
scripted transport/ownership acceptance, not Llama semantic quality.

Verification: local scoped Python checks: 14 projection completion/matrix/
restart methods, 5 host review methods, and 5 final semantic matrix methods
passed (24 distinct methods; the previous four semantic methods were rerun).
Actual committed workload receipt blob 8dc956cc798997c863622deeebe2842013ce6c56;
completion test 8c814bcbfc04497e17ab531308ffa0db14f5c46e; layout matrix test
821f887fcc1aa059425a2915f020bbef703b5c59; restart test
f18272a8839af9254f72824f35bf29871cee89fb; host-review helper
7a701e78d4effe46d67721d87341e7a3f839fe30; host-review test
8d0b067c369a21ed464c1997c4936713f4998d20; final semantic matrix test
f549327577b744dc9268475435367bfbd8ce6ea4. Local helper extracts matched
source length/FNV-1a: projection_receipt 1680/65d112f6; semantic role/status
1525/86fa5732; compare_trials 3046/455059c2. The pinned workload acceptance
checks and stopped-store restart tests use controlled callbacks and SQLite;
review tests use controlled model traffic and persisted fixture rows. They
are not full original host execution or full native dependency compilation.

Reproduce added full review specifically with a complete candidate checkout:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_host_review_test.py -v
python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --scenario full-review --output-dir "$out/full-review"
python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --scenario full-review --sanitize --output-dir "$out/full-review-san"
```
Full matrix commands in 870qn–870qs remain valid (now include full-review).
Actual core checkout and libpulse build metadata remain absent in the local
execution environment; full mixed drivers and C witness not executed here.
Gate ledger remains 3 scoped passes, 5 partial, 3 open; G12 deferred. Do not
claim full executable acceptance from the scoped test results. Continue
existing required native compatibility/catalog/restore/parity/measurement
runs in a suitable environment; no new speculative component-audit lanes.

## 870rf–870rr: runtime plan compatibility and post-restart V40 foreground

Restored the detached C runtime runner's exact fixture ownership inventory.
The newly introduced matched reasoning and mixed seed witness helpers are
archive-owned, not no-argument component executables. The prepared host
driver is explicitly archive-owned as well. Unknown files or missing
owner references still fail closed. The runner reports archive-only
helpers separately and does not claim their execution. Verified current
repository inventory: 102 runtime C fixture sources, 100 assigned to
101 detached jobs and two separately owned archive helpers.

Corrected an enabled-layout V40 report failure: recent-priority witness
collection formerly replaced the numeric foreground latency samples with
phase/observation tuples. Kept latency and witness samples separate.
Both initial and restarted process shutdown logs now require correct
attachment and absence of preparation/close failures.

Added opt-in --restart-foreground (requires --scenario-mix and
--restart-before-drain). The common initial experience includes a unique
cabinet repair. After restarting the actual candidate executable, the
driver sends three foreground turns: recall of seeded historical evidence,
recall of the unique pre-restart archived experience, and immediate
follow-up. It preserves original native rows and generation, requires
unique new event IDs matching native archive timing, records exact model
requests with restart_process phase, includes the new rows in matched
corpus/drain cohorts, and separates first process-cold reply latency
from subsequent reply latency and initial concurrent-writer measurements.
This is process restart, not an asserted cold OS or model cache. Scenario
context checks confirm supplied source text and fixture-native identity,
not actual semantic attribution or model answer quality. Pinned replay
joins the correct phase without rebuilding requests. Legacy configurations
retain their prior plan. No production layout or inference configuration
changes.

Local verification: 15 complete committed runner/planner unit methods
passed, including real C compiler invocations for controlled fixture
programs; 102-source inventory checked using actual branch entry-point
contracts and a local inventory skeleton. 24 additional methods passed:
6 scenario, 12 replay (real loopback fixture HTTP), 6 pinned matrix receipt
tests (exact acceptance/planner function extracts with controlled receipts).
Two controlled local driver probe methods passed on exact extracted
validate_shutdown_log/restart_foreground_probe source
(3197 bytes, FNV-1a ed694018), including refusal of changed generation,
changed prior row, duplicate new turn, wrong archive event and process
exit. These are 41 scoped method executions in this block, not full native
acceptance. Full C suite and post-restart native matrix remain unexecuted.
The complete exact scenario/replay/test blobs were verified against
6063d2d9ec8869a8397b7b85b65e40efdc162663,
5d242a7daa25f24927db5db8b06b0f8ea208c1ca,
9d5355b5101e51c6f36861e6180616765036bb94,
4a6be5f2eb50c541ae85be94ad78d117a094efaa;
pinned receipt tests 1381b101db21fe024318482180204a7d42a02c09.
Runner/plan/test blobs: 31b561ae639fe45c3d8a61e9f2686e529b00ef87,
0203852ac0b843873f523afab474dab096749972,
9524d0da9749d87d120d7f1f76147492a2b8da25.

Reproduce in a complete candidate checkout with native dependencies:
```sh
python3 tests/r2_cognitive_reproducible_workload.py --candidate "$candidate" -- --layout-matrix --scenario-mix --history 4096 --turns 32 --batch 4 --context 8192 --concurrent-writes --restart-before-drain --restart-foreground --drain-seconds 180 --drain-observer paired --resource-baseline-window --repeat 2 --output-dir "$out/v40-restart" > "$out/v40-restart-pinned.json"
```
Create the empty output directory first. This adds three foreground
requests per trial (35 rather than 32); the existing paired inventory
remains 14 trials. Use the retained transcripts with the pinned replay
driver only after the matched run supplies the evidence. No full native
acceptance, measured resource superiority, or real-model quality is
established here. The current environment lacks the complete native
checkout and libpulse build metadata. Gate ledger unchanged: G01/G07/G11
open, G02/G03/G04/G08/G09 partial, G05/G06/G10 scoped passes, G12 deferred.


## 870rt–870ru — G01 derived-store compatibility and independent G02 catalog

G01 source implementation f99c9242e2f02a2020871c331555ce5078fd705a:
extend the existing explicit migration-closure fixture, not the production
scheduler. The original r2_ci_scheduler_open_native_bound reads the native
identity witness and r2_ci_scheduler_path_preflight checks original bindings
before writable opens. An absent role is represented only by an in-memory
preflight handle. The original core reports stage 2 (R2_CI_PREPARE_PREFLIGHT)
and retains native operation without cognitive attachment. The new acceptance
case requires that exact diagnostic only for enabled refusal; compile-disabled
and runtime-disabled cases must not report a failed preparation.

The fixed 24-case plan covers all seven nonempty missing-role subsets in
each of the three startup configurations, plus three empty replacement
cases in enabled mode. From the same sealed initialized native/derived
installation, each private clone captures original identity, native rows,
actions/diaries and derived durable history; retains original role files
(including any existing sidecars) away from the active fixture path; requires
native conversation, original write action and linked diary; rejects any
recreated/mutated derived main, changed witness, new pending witness or
nonempty derived journal/WAL payload. Missing roles may not acquire
sidecars. After normal shutdown, reinstall the same original main/sidecar
files (inode and digest checked), retain the native changes, run attached
candidate again, and require exact current revision/digest anchored receipts
for all intervening conversations, distinct episode identities, original
durable history/tokens, and preserved action/diary/native installation.
Retain each private workspace and evidence, including failed cases. The
original workspace and selected seal remain unchanged. Existing native
refusal/rollback cases and production code are unchanged.

G01 scoped verification: three committed derived orchestration regression
methods passed with real SQLite native shell writes and controlled startup
and reconciliation callbacks. The positive matrix exercised all 24 planned
cases; negative controls refused recreation, witness change, durable WAL
and pending-witness publication, retaining failed private artifacts.
Exact local source extract length/FNV-1a: new orchestration 5641/8b5070b1,
existing helpers 3682/1f2d65b7, append_receipt 274/4dd87b3a; test setup
3102/83c60ea5 and new methods 3899/6ae8f16d. Committed blobs
ada7447171d162a3b64034d4c7ccf960546dde7f (closure),
238f4ab678a875faaa1eb207889aa77ebc183345 (compatibility integration),
df0eb5ba645428a921d6e81497cc7ee8f1740fc9 (tests).
The full 24 refusal/24 recovery executable launches remain unexecuted.
The retained original eight compatibility transitions, 30 native startup
refusal/two recovery cases and ten cross-revision pending cases remain
required; no gate promotion.

G02 source implementation 7cf6620e0edacdf2b36b338dd104b56304caf817:
the sealed catalog report can now independently inspect an existing exact
candidate artifact, with explicit --source-root and --include-native.
This avoids rerunning G01 merely to collect G02. Preserve all actual
schema hashes and per-native-owner unresolved FK targets, EXPLAIN
compilation failures, unresolved accesses and unobserved schema programs.
Native catalog completeness is separate from the original derived
declaration match; incomplete requested scope returns status 2, not a
successful complete-catalog claim. The combined G01/G02 closure preserves
both statuses and requires both for a successful combined exit.
The catalog is read-only and the existing seal/lease checks are retained.
Independent tree comparison found all 41 reviewed initializer header
blob IDs match the actual candidate. This verifies source provenance,
not actual database initialization.

G02 verification: two committed new test methods passed against real
SQLite shell catalogs and a controlled CLI collection callback: all five
owners with complete observed dependencies; then missing FK target and
invalid view correctly reported as incomplete in the affected owner,
without contaminating the other four. Explicit source root/native scope
forwarding and exit 2 verified. Exact source extracts: schema catalog
9532/622ac8a9, completeness/exit helper 1672/211ba41c, CLI
1668/03ee3710, new test methods 3117/9957c7c5. Blobs
49a540d305dc7a52146dbf4710faeba3e674cf7a (inventory),
36d089b125cfeb5aa5a6468802333b4f058a594f (report),
8df0aa0239c285bdb8f9f6e460c7cd3732b63ca9 (tests).
The original sealed-catalog integration and actual initializer catalog
remain unexecuted here. Reproduce in a complete pinned checkout:

```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_migration_closure_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_topology_inventory_test.py -v
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --output-dir "$out/compat"
python3 tests/r2_cognitive_topology_report.py --snapshot "$out/compat/initialized-catalog-sealed" --compare-original-runtime --source-root "$out/compat/new" --include-native > "$out/original-catalog.json"
```

Local git ls-remote returned DNS resolution failure; pkg-config found no
libpulse entry (SQLite and C compiler are available). GitHub connector
reads and non-forced commits are functional. Component verification used
exact source extracts and controlled callbacks, not full builds. Fixed
acceptance ledger unchanged: G05/G06/G10 scoped passes (3/11); G02/G03/
G04/G08/G09 partial (5/11); G01/G07/G11 open (3/11); G12 deferred.
Do not repeat G01/G02 source work without a material gap; next independent
closure dependencies G03/G04 and G07. No main merge, deployment, storage
selection or deferred subsystem integration.


## 870rv–870rx — G03/G04 archive parity and G07 native restore publication

G03/G04 implementation 099ed3ff1a7f293fbb5f2baa24bce745f1a5b371:
the matched prepared-host driver now seeds two known original historical
rows through the existing native writer before sealing the shared
installation. Specific and ambiguous archive recall follow the existing
immediate follow-up. All three physical layouts must supply the exact
source text pairs in the actual system context of the answer request;
retain original source event IDs and compare model controls, without
treating context presence as model-quality or semantic attribution proof.
Drain the new historical and foreground rows with the original duplicate
pending identities. Rollback reconciliation includes those rows and the
actual final recall prompt; projection interruption retains its original
duplicate pair and includes the common historical pending IDs.

Two focused methods passed locally using exact source/test extracts,
constructed model messages and controlled native append. Reject absent
second source, evidence outside the system context, duplicate answer
and mutated prior row. Committed helper blob
51a19d16f0ee9646777de232cdcfc4b3aa5d64f6; test blob
e52abe607a23f5805d4dae6fb7c925b01b85905f. Extracts length/FNV-1a:
matched_request, matched_archive_request and seed_archive_sources
2230/05ba8a14; two test methods 3640/7d4d2bd1; original historical
constants 259/223168d7, historical_sources 380/b80de90a,
scenario_receipt 1509/9e003d5e, digest 257/53a46f51,
foreground_request 1220/9b6ff297. Full host runs and model quality unverified.

G07 implementation 748ccd904aa70c0c989af540fbefbb36718f04be:
before creating the detached native template, the actual compile-disabled
candidate must execute the original write action and linked diary using
the existing compatibility owner case. Require the original tool-result
model trace, write event and reflection link. Retain action-file SHA256,
all five native main-file hashes and native installation evidence.
After the matrix, require unchanged original native rows, generation,
durable owner identity/catalog, owner history, action bytes and the seal;
transient read-only SQLite sidecar observations are diagnostic, not durable
identity. The existing installed-seed additive row checks, restored row
image comparison and continuation native invariants remain in force.

Each of the four original C boundaries in both DELETE and WAL modes
now also attempts actual prepared-set restoration with a late destination
inserted at the original atomic rename boundary. Require that boundary
was reached once, real no-replace refusal, preserved destination sentinel,
removed private stage, unchanged original cut and live rows; retain a
separate publication receipt. This is eight additional publication probes
within the existing 32-case plan per build, not eight extra credited
acceptance cases. No change to the production backup protocol or storage
layout. It tests publication collision, not physical power loss.

Two scoped local regression methods passed with real filesystem operations,
actual extracted staged_split and Linux renameat2 no-replace helper,
and a controlled restore callback: late arrival preserves sentinel and
source, removes stage; unrelated early FileExistsError cannot pass.
Helper extract 995/50cf51bc, atomic rename 756/7bc47697,
sync_directory 190/6cb21b1e, fail 246/3425035c. Source native driver
and actual prepared restore with all original C owners remain unexecuted.
No native matrix cases are credited.

Reproduce in complete pinned checkout, separate new output directories:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_host_closure_test.py -v
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --output-dir "$out/full-native"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --sanitize --output-dir "$out/full-native-san"
```
G03/G04 use existing prepared host pinned acceptance commands, including
ordinary and sanitized runs. G07 still requires all 32 ordinary and 32
sanitized original restore cases, plus relocated executable acceptance.
G01/G02 previous full compatibility/catalog gates remain required.
Current tool environment can edit GitHub source and execute isolated
components but cannot obtain the complete local Git checkout (DNS) or
libpulse development metadata. Nine new scoped methods passed across
870rt–870rx; 41 initializer blob identities checked, not a native catalog.
Ledger unchanged: G05/G06/G10 scoped pass, G02/G03/G04/G08/G09 partial,
G01/G07/G11 open, G12 deferred. No whole-workbook percentage is inferred
from source modifications. Continue existing acceptance dependencies;
no main merge, physical deployment, layout authorization or deferred
subsystem integration.

### 870ry–870s0: G11 pinned configuration, G08/G09 native source faults, G11 quality review

16 December 2026. Candidate continuation from f01fac4; three source commits:
- a78203905bc544517609ec7748daa1682b703925: extract the actual V40
  argument parser into r2_cognitive_workload_args.py and independently
  parse the requested workload before launching the archived driver.
  The returned configuration must match the requested values and types
  for all 16 controls; a reduced workload cannot qualify as the original
  request. Retain requested_configuration separately. Preserve the
  original parser defaults, validation and direct-driver entry point.
- 64b4edfb1aec899782a2aeaad81c347c66907d07: extend the installed native
  adoption matrix with missing and malformed source cases at boundary 3.
  In each independently restored private layout, remove the exact first
  root or inject an embedded NUL into its utterance; preserve all
  unrelated native rows and the common source. The deletion uses one
  transaction, exact counts and foreign-key checking; unintended
  cascades cause rollback. Read canonical source revision from the
  appropriate layout owner. A missing source must acquire missing
  status/known state, null digest and no current receipt; a malformed
  source must acquire a changed digest and must not leak the sentinel
  into answer system context. Stale adoption must not publish. Compare
  fault evidence across layouts. Existing corrected source case uses
  the same source fault machinery. Six scenarios x three layouts x
  two build modes define 36 host cases (12 additional), not executions.
- b95ba7be8aed73af5e1e2a714fa90b3af137093c: evidence-bound real-model
  quality review module and regression suite. Prepare immutable evidence
  identities from the actual replay summary, replies and workload;
  explicitly review task correctness, grounding, native attribution and
  continuity. Separate pass/fail/uncertain/unassessed, require notes for
  failure/uncertainty, and calculate rates only on assessed answers.
  Review cannot alter evidence, fabricate missing responses or authorize
  topology selection. Explicit review is an implementation choice,
  not a claim of an already completed human assessment.

Local execution evidence (11 scoped unittest methods, all passed):
* G11 controls: four methods using exact argument module blob
  0d3b4885412cee99376071c26e498df9374f52ff and configuration guard
  extract 535/71f49e1a. Cover defaults/explicit values and JSON round
  trip, reduced matrix, missing/changed controls/type mismatch and
  invalid CLI. Pinned runner blob fa11dcbfbeee568b28c17961ecde54bfcff14d38;
  committed suite ea873a22423b9fb909e56b74d5b022f1cd59e270 is not
  independently executed in its full archived-driver integration here.
* Native source fault: three methods using real SQLite shell schemas
  and exact helper extracts 5242/7ecb6e9c (fault helpers),
  921/07f2449d (native snapshot), 976/4fc75490 (layout).
  Covers three mutations, rollback for unintended cascade and canonical
  role revision reads. Mixed source blob
  60a69e27c63b6a2af817e5576df89888ea2fedd2, test blob
  831a03cbe45f0939e1b75fd85b1206e6e529749b. Comparator extract
  4230/a76156b9 inspected, not executed. Actual original C scheduler,
  host binaries and full matrix remain unexecuted.
* Quality review: four committed unittest methods with exact module
  4b99c506bd4d34118f2c8b3bd2cb2e41b82402a5 and test
  3705a0c38028e07a294315da5efffeb5c714741d, replay helper extract
  1989/9078ad27 from 5d242a7daa25f24927db5db8b06b0f8ea208c1ca.
  Covers no automatic score, uncertainty denominator, tampering and
  unmatched replay identity. Full matrix loader was not invoked; a
  fail-on-call stub was supplied for it. No actual model inference or
  reviewed answer quality has been measured.

Reproduce committed suites in exact complete candidate:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_reproducible_workload_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_mixed_adoption_matrix_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_model_quality_test.py -v
```
After real matched workload and real replay outputs exist:
```sh
python3 tests/r2_cognitive_model_quality.py --workload-root "$out/v40-restart" --replay-root "$out/replay" --output "$out/review.json"
# Review exact evidence and save assessed ratings to review-edited.json.
python3 tests/r2_cognitive_model_quality.py --workload-root "$out/v40-restart" --replay-root "$out/replay" --review "$out/review-edited.json" --output "$out/quality.json"
```
Local Git DNS and libpulse pkg-config checks remain blocked; GitHub
source commits and isolated Python/SQLite tests work. All acceptance
gates remain unchanged: 3 scoped passes (G05/G06/G10), 5 partial
(G02/G03/G04/G08/G09), 3 open (G01/G07/G11), G12 deferred. No
whole-phase implementation percentage, actual native acceptance or
topology selection inferred. Continue the existing G07/G09 initialized
native checkpoint integration of durable publication/ACK failure cuts
and the remaining exact native, V40 and actual model acceptance.
No main merge, deployment or deferred subsystem integration.

### 870s1–870s2: G07/G09 initialized native restore failure chain

34b1c0e0df71c72af3a4b903d892933d8e1dfe7c integrates the existing actual C
prepared extended delivery failure modes into the five-initialized-native
checkpoint continuation driver. At boundary 3 in each journal mode,
restore another independent copy of the original seal after the ordinary
uninterrupted/restored comparison. Require exact restored record and
logical image, then exercise unavailable source, disposable prefix,
denied result publication, denied workspace acknowledgment, successful
acknowledgment and idempotent replay as separate child invocations.
Do not compare faulted observation epochs to ordinary continuation:
the failures deliberately advance source observations. Check pending
state until acknowledgment, no result/proof after denied publication,
exactly one committed result and proof before acknowledgment, advancing
canonical source observations with unchanged revision/digest, unchanged
verified stage and exact publication cut/proof through acknowledgment.
Reuse the continuation receipt for each child, checking all native
main bytes, identities, marker bytes, journal and logical rows.
Retain fault-receipts.jsonl per journal. Require unchanged original seal
after the fault chain. Existing synthetic-native path and ordinary
live/restored comparison remain intact. Two additional chains per
initialized build are defined, not executed, and do not increase
the existing 32-case acceptance denominator.

Three committed contract-test methods passed locally, with one positive
controlled callback chain and six negative-control subtests (unavailable
publication, denied publication, early ACK, changed proof/cut, stale
observation). Exact helper extract 1696/805aa74a from
d68bccc5ec17e6264c33df570a6843931ea28014, test file blob
481ca1fe83a0df8e5879860f9b5ef1b4bbff8bbc (2795/46a6f16c).
This does not execute the actual original C process or integrated
restore/SQLite stage checks. Reproduce full regression and actual
ordinary/sanitized native restore in exact complete candidate:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_restored_fault_chain_test.py -v
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --output-dir "$out/full-native"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --sanitize --output-dir "$out/full-native-san"
```
14 scoped local methods passed across 870ry–870s2. No original native
matrix case, actual model score or resource gate newly credited.
Fixed ledger remains G05/G06/G10 scoped pass; G02/G03/G04/G08/G09
partial; G01/G07/G11 open; G12 deferred. Exact native build, all pending
compatibility/restore/host and matched workload gates remain blocked
locally by complete-checkout DNS/libpulse availability; actual model
replay/review also requires a real model and real workload outputs.
Continue remaining existing gate prerequisites without inferring a
whole-phase source completion percentage. No main merge, physical
deployment, topology authorization or deferred subsystem integration.

### 870s3–870s6 — fresh installation and exact historical/candidate workload evidence

* 870s3 (1013e4c4d79cf61ddd17fbf61bcab579ad3fedd2): G01 fresh
  installation matrix adds five independent empty-directory configurations
  (historical compile-off/on, candidate compile-off, candidate compile-on
  runtime-off/on), two starts each. Check native owner writes/diary,
  conversation identity, restart persistence, enabled cognitive receipts
  and native witness where applicable. Preserve the existing legacy matrix,
  its original installation and failure artifacts. Two controlled local
  filesystem regression methods passed with exact helper/test extracts
  (2622 chars/FNV 1b0000dc and 2169 chars/FNV 633f5717), local dependency
  extracts and controlled installation receipt module; not actual native
  starts. Helper blob 709f142efd12a8f9ad7d14f2747621d85a3dca66;
  test ba094ec126ae2f2f1e07e8e7c2189a2ef34d779e;
  compatibility integration 55a7031b2a43981722874ac3abdc3d0296dd70bb.
* 870s4 (d18db3ed4aeccfde4fe6cdfa508519c152de7542): G11 exact
  cross-revision workload driver with historical baseline
  d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc, independently archived
  candidate, source-specific native build identity, common sealed initialized
  candidate input, and rotating matched execution order. Historical
  disabled/three-file and candidate disabled/one-/three-/four-file
  define ten modes per paired repetition (six for one observer mode).
  Preserve independent failure results; stop on source seal violation.
  This compares revisions against common initialized input (rollback
  compatibility), not a clean historical installation comparison.
  Historical source lacks current topic and scheduler timing instrumentation;
  those observations are unavailable, not zero or inferred. No native
  cross-revision trial executed locally.
* 870s5 (72fd8703bfd8bbdb6252d88badc9c765520aaaa5): Retain source
  role/revision/binary identity through request transcript, replay,
  in-flight receipt and answer quality review. Recheck actual retained
  executable digest. Reject substitution of source identity, binary
  content or matched inventory. Preserve prior candidate-only replay.
  Complete matched transcript inventories from failed resource/context
  runs may be replayed for diagnosis; failure remains recorded and does
  not constitute acceptance. Separate source/layout/observer answer
  quality groups; no actual model inference or answer score claimed.
* 870s6 (db3b844013b5464723cf550e56ad435ef0368b41): Reuse full existing
  per-layout summary by source revision, preserving writer lock wait,
  drain/cohort measurements and failure statuses with original global
  plan indices. Add host environment and compiler-fixture digest receipts.
  Full 22-method suite rerun passed (four cross-revision plan tests,
  fourteen replay tests, four quality review tests), including 54
  controlled cross-revision HTTP replay requests. Exact complete local
  module bytes checked against Git blob IDs at candidate:
  cross_revision_plan b19d81c5fe8e9c73d4be26b13c5faca6861425fd;
  cross_revision_plan_test bc5b2b1c21fd32147263bcf60fef1b69ca7c0767;
  model_replay 58884da4f9c4e30a31ecd4410f9ea452c76a1670;
  model_observation 8db23fec29520419519bb5275d8f7aee745b747e;
  model_quality c1a2606f285e1d00e145d03dcf60fcbd045784b2;
  model_replay_test ee75a377f0eb6c5efa148c4ab22741d77c07d63e;
  model_quality_test 3705a0c38028e07a294315da5efffeb5c714741d;
  compatibility_common 80a31bfc6ef7f4a8c1886804cb8c4e70fe705422;
  workload_receipts 8dc956cc798997c863622deeebe2842013ce6c56;
  workload_scenarios 6063d2d9ec8869a8397b7b85b65e40efdc162663;
  layout_matrix_summary 438fc2fda3b744828fed0276d8ac54ebd8ddec81.
  Controlled Python/HTTP fixtures are not actual R2 execution.
  Count 24 distinct scoped regression methods this continuation (2 + 22);
  earlier four-test subset and reruns are not additional methods.

Reproduce complete committed regression and cross-revision driver on
an exact complete checkout with native dependencies:
```sh
python3 -B -m unittest discover -s tests -p r2_cognitive_cross_revision_plan_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_model_replay_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_model_quality_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_migration_closure_test.py -v
mkdir -p "$out/cross-revision"
python3 tests/r2_cognitive_cross_revision_workload.py --candidate "$candidate" --output-dir "$out/cross-revision" -- --layout-matrix --scenario-mix --restart-before-drain --restart-foreground --concurrent-writes --resource-baseline-window --repeat 2 --drain-observer paired --history 4096 --turns 32 --batch 4 --context 8192 --drain-seconds 180
```
The example 180-second drain is a requested trial budget, not an
accepted performance target. Retain failures if that budget is exceeded.
Full fresh installation, historical/candidate native build, host and
workload execution, real-model review and measured resource acceptance
remain outstanding. Local complete Git checkout blocked by DNS;
libpulse pkg-config unavailable; real model unavailable. No topology
authorization or physical deployment. Fixed G01–G11 gate ledger remains
3 scoped passes, 5 partial, 3 open (27.27% scoped passes); G12 deferred.
No source-completion percentage inferred. Continue actual remaining
native acceptance prerequisites without additional speculative audit scope.

### 870s7–870s9 — original provisioning execution and retained acceptance evidence

870s7: Executed the exact candidate's original detached native provisioning
owner and fault fixtures, without the full core or a production installation.
Local complete-file Git blob checks:
- r2_native_provision.h: 6aeb5ce4df5d6af72ee9738aee2fc1c510e2082c
- native_provision_runtime.c: 8a8ab31cc0bea0d0a02407ef372e46d301a1cf4f
- native_provision_fault_runtime.c: 21e8ab97948e66ef59e4f950c52d6b0b9b2ed122

GCC 14.2.0, C11, -Wall -Wextra -Werror -O1; fault fixture linked
with --wrap=openat,--wrap=fsync,--wrap=unlinkat. Ordinary and
address/undefined-behavior-sanitized builds both passed both fixtures
(4 executable runs). Sanitized builds additionally used
-fsanitize=address,undefined -fno-omit-frame-pointer -no-pie,
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 and UBSAN_OPTIONS=halt_on_error=1.
Each mode verified 27 fresh reservation, 23 legacy reservation, 9 fresh
finalization and 9 legacy finalization injected syscall failure boundaries,
68 per mode (136 total boundary executions). Witness refusal and original
inode/payload retention passed. Binary SHA-256:
  provision ordinary 3978c29f1f797d68071ba4cfbdd8eb9e63f17c13c9d4b043eb9628aefb13cd72
  provision sanitized 3d5efdd13254e2028252c29b59296fc853479e6bc60ca0bec05d82052af3aa63
  fault ordinary 89b03675a005cf94181d09e5c2f3be94492eb4ca3f8d5479ab5015a1867566e8
  fault sanitized cc6f11370515fc1b3b66303ab772447325044b78af877b419f0bb68bebf72145
The payloads in these original C fixtures are file bytes, not actual
core-initialized SQLite schemas. This is component verification.

870s8: a8e713dec7273cfd40b4d4d5c31a5d1e88fb10f5 corrects V40
archive output retention and G01 combined migration evidence. The shared
argument parser now validates an existing empty non-symlink output
directory and normalizes it in the caller's cwd. The archive launcher
retains the original requested arguments and forwards the absolute
destination explicitly, so the child cannot interpret a relative
destination inside the disposable source archive. The mixed driver uses
the same parser instead of referring to an undefined local parser.
The migration closure receives completed first-installation and legacy
duplicate evidence before serializing its report, rather than appending
that evidence only to the in-memory return value after writing JSON.
Existing native-only callers retain their earlier behavior.

All eight committed pinned-workload regression methods passed against
five complete exact Git blob-matched modules, with real local Git archive
and child-process execution using scripted reports, not R2 inference.
  workload_args f41bb137e5d2cd90cef624461fba33c5671bb115
  reproducible_workload cc989029200ff275f94f3591aed3a13e06dac3fa
  reproducible_workload_test 099037a6d10c917f9087109ec8d0f4b40ee440e9
  workload_receipts 8dc956cc798997c863622deeebe2842013ce6c56
  workload_scenarios 6063d2d9ec8869a8397b7b85b65e40efdc162663
The new relative output regression proves the retained report survives
archive cleanup in the requested directory. Missing, nonempty and
symlink destinations are rejected before running the archived child.

870s9: b966b4082291c0e9984262a92e55a9a62ed99e01 adds the two
migration receipt regressions. Both passed using exact committed
run_closure extract (3813 chars/FNV-1a 66278686 from
291b469fc81eded34f7c709cbba39fac97a059e4), exact new methods
(2505 chars/FNV-1a 0b93fd0c), earlier local helper extracts and
controlled catalog/refusal callbacks. The complete report matches its
retained JSON and incomplete first-install/legacy duplicate inputs
are refused before snapshot collection. Actual native refusal,
catalog and startup execution remain separate requirements.

Also ran the existing complete native installation receipt suite using
the exact original C provisioning binary and real SQLite with synthetic
five-owner payload tables. All ten methods passed independently in
ordinary and sanitized C builds (20 method executions); this includes
fresh/legacy/complete reservation in DELETE and WAL journal modes,
schema evolution, enrolled generation continuity, missing reserved
owner refusal, unchanged original file bytes and owner/marker/sidecar
identity rejection. Local complete-file Git blob matches:
  native_provision_receipt_runtime.c 48b98d5f5a0caf893eb646f4fe2ebabd0c6187d5
  native_installation_receipt d1e6b4d8c7209a3f2f12c54e3407a51a586be579
  native_installation_receipt_test 3d680c5d3ab2226ea7fe56d822bea78030975a98
Receipt binary SHA-256:
  ordinary 7e67ee1b4829be5bbb8e50e588fef5b91fa3b732d00653ef279dfa1adf11bcef
  sanitized 48a3cb4ca18255d4f51df2b639054c477147bb3b5c69d00507b6f6991224df73
Only C code was sanitizer-instrumented; SQLite and Python used the
local installed libraries. The test suite does not run actual R2 or
the full legacy/candidate startup matrix.

Reproduce on the complete candidate checkout using an isolated build
directory; no production stores:
```sh
cc -std=c11 -Wall -Wextra -Werror -O1 -I. tests/native_provision_runtime.c -o "$out/provision"
cc -std=c11 -Wall -Wextra -Werror -O1 -I. tests/native_provision_fault_runtime.c -Wl,--wrap=openat,--wrap=fsync,--wrap=unlinkat -o "$out/provision-fault"
cc -std=c11 -Wall -Wextra -Werror -O1 -I. tests/native_provision_receipt_runtime.c -o "$out/provision-receipt"
"$out/provision"
"$out/provision-fault"
python3 -B tests/r2_cognitive_native_installation_receipt_test.py --binary "$out/provision-receipt" -v
python3 -B -m unittest discover -s tests -p r2_cognitive_reproducible_workload_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_migration_closure_test.py -v
```
Repeat the three C builds with the sanitizer flags above and separate
output binaries. 4 direct C fixture runs, 20 native receipt methods,
8 full pinned-workload methods and 2 controlled migration receipt
methods passed in this continuation. Subcases and sanitized repetitions
are not new workbook gates. No claim of a passing actual core, native
startup matrix, initialized catalog, host restore, resource comparison
or model quality. Complete Git checkout DNS and libpulse development
metadata remain unavailable locally; real-model execution is not available.
Fixed ledger unchanged: 3 scoped passes, 5 partial, 3 open (27.27%
scoped passes), G12 deferred. No source-completion percentage inferred.
Continue the actual remaining native and host acceptance prerequisites.
No main merge, deployment, storage selection or deferred integration.


### 870sa–870sh — Independent source-deliverable closure

Creator clarification after 870s9: reconcile the source obligations independently of the unchanged acceptance ledger. See PHASE_G_SOURCE_CLOSURE.md for the explicit G01–G11 source deliverable, missing route, unverified acceptance, blocker, eight source commits, actual scoped tests, and reproduction sequence. Identified source-route coverage 7/11 at 870s9 to 11/11 at 870sh; this is not proof of source correctness or passing original executable acceptance. G01 partial unpublished original initialization, G02 retained cross-owner catalog, G09 native acceptance refusal/forced restart/capacity, and G11 measured database warm/cold plus query plans/retrieval/lookup accounting now have concrete source routes. Acceptance ledger remains 3 scoped passes, 5 partial, 3 open, G12 deferred. No new gate accepted. Complete native checkout/build and real model remain unavailable. Keep all existing source identities and authorization limits.

### 870si — G01 original-core build prerequisite and sanitizer verdict integrity

Source commit: `fdefb4c12616e65dedf275bcfd01214758b6c566`.

The original shared core compiler used -fsanitize=address,undefined and
-fno-omit-frame-pointer without disabling sanitizer recovery. The actual
G01 compatibility main did not pin ASAN_OPTIONS or UBSAN_OPTIONS, unlike
the native checkpoint wrapper. GCC 14.2.0 on this Linux environment
demonstrated the defect: an isolated signed-overflow diagnostic was emitted
with exit 0 under the previous flags; adding -fno-sanitize-recover=all
produced exit 1. A recovering diagnostic could otherwise escape an
exit-code-based verdict. The shared fixture now adds the fatal flag only
for sanitized builds. G01 pins leak/fatal options during matrix execution
and restores prior caller settings even on failure.

G01 originally retained its build-evidence JSON only after all four
compilations. The actual shared build helper now retains named compiler
logs, and G01 retains the exact successful binary digests, current build
stage and failure before starting its matrix. No change to original owner
code, migration case plan, layout choice or test corpus. Regression
callbacks now accept actual pending_ids/layout arguments; controlled
synthetic transitions refuse to claim pending-operation acceptance.

Local verification on exact source extracts from the above commit:
  compile_core 1943 characters / FNV-1a be72b4eb
  build 1637 characters / FNV-1a 27037bf8
  main 5359 characters / FNV-1a 7ab05f09
Original extracts executed with a single independent C probe substituted
for the large R2 source inventory; actual compiler subprocess and build
wrapper, not original R2. Ordinary probe exited 0, sanitized probe exited
1 with the expected overflow diagnostic. An invalid C source caused
a real compiler failure with retained compiler error in failed.build.log.
Three controlled main orchestration cases passed: second build failure
retained first exact binary and failed stage; matrix failure retained all
four build receipts; sanitized matrix failure enforced sanitizer options
and restored inherited options. Probe binary SHA-256:
  ordinary eb5fefe2e17ce96595144ff1a4be5f4b6cd9bafe26f97c52d000d0b3ab499427
  sanitized 155be1e3f3b92dd9aff78144821682f38c3aab6fededf5e0fdfca3eee7219bcf
Complete new Python regression suite not executed. These are targeted
compiler and orchestration results, not whole-core acceptance.

Environment observed this session: git 2.47.3 available; getent hosts
github.com/api.github.com returned no addresses; pkg-config could not
find libpulse or libpulse-simple; no local Git checkout found in the
inspected scratch paths. Connector exact tree inventory is 678 entries,
669 blobs, approximately 12.6 MB. Connector fetch supports text/blob
retrieval but not binary archive download; public GitHub archive and
codeload/raw alternative web fetches were inaccessible. Do not count
partial source extraction as complete immutable Git checkout.

Resume G01/G02 original compatibility and pending-operation suites,
G07 32 ordinary plus 32 sanitized restoration cases, original prepared
host and mixed adoption, then fixed 36 matched delivery trials and
cross-revision real workload/quality evidence. Existing commands require
each output directory to be created empty before invocation. Preserve
all native refusal and recovery requirements. No acceptance gate closed;
3/11 scoped passes, 5 partial, 3 open; G12 deferred. Source-route coverage
11/11 remains coverage, not proven correctness. No main merge, physical
deployment, production stores, topology selection or deferred integration.

### 870sj — G09 immutable candidate acceptance-harness execution

The prior pending compatibility main archived the requested old and new
C sources, but imported compile_fixture, cases, durable history readers,
logical-image readers and other Python helpers from the invoking checkout.
A dirty or different launcher checkout could therefore produce a mixed
revision verdict. This correction does not alter any original owner,
schema, migration data, pending scenario or expected semantic transition.

The launcher still creates the two immutable Git archives and retains
their resolved commit identities in pending-compatibility-build.jsonl.
It now runs the selected candidate's execute_archived entry point in an
isolated Python child (-I -B), explicitly placing only the archived tests
directory ahead of the normal isolated import paths. The child checks
the archive location, directory safety, distinct resolved commit IDs and
the preceding archive receipt. It retains the C driver and Python harness
SHA-256, exact binary receipts and existing case evidence. Compiler and
seed subprocess failures preserve their nonzero exit status and first
failed stage; missing child entry points and a zero exit without the
expected final case-count receipt fail the outer launcher. Candidates
predating this entry point must use their matching historical runner;
the new runner refuses to silently mix historical and current helpers.
The five pending scenarios across DELETE and WAL remain ten cases.

Verification: seven local controlled tests passed in 12.304 seconds on
the exact added last_build_receipt/execute_archived/launch_archived block
(5145 characters, FNV-1a 1a071228), using real Git archives and GCC builds
of small independent C programs. Both ordinary and sanitizer builds
ran. Tested candidate import isolation with dirty worktree/PYTHONPATH
and PYTHONOPTIMIZE, actual compiler failure and log, actual seed exit 17
and single retained failure, incomplete count, missing entry point,
and zero exit without verdict. The local semantic case callback was a
controlled test double; no original R2 owner or model was exercised.
The repository regression fixture is updated to archive the real Python
dependency set and test the import and failure boundary. The complete
repository regression suite and ten-case original C pending matrix have
not run here. No acceptance gate credited.

Continue the existing G01/G02/G09 dependency sequence with the complete
candidate/baseline checkout; pending component compilation itself does
not require PulseAudio. Full native core acceptance still requires the
missing development dependencies and original source checkout. Preserve
G07's 64 restoration cases and G11's 36 matched trials. G09 partial,
3/11 scoped acceptance, 5 partial, 3 open, G12 deferred; source-route
coverage 11/11 is not verified source correctness. No production stores,
main merge, deployment, topology selection or deferred integration.

### 870sk — G01/G02 original compatibility acceptance-harness provenance

The original G01 compatibility main also used the invoking checkout's
Python fixture compiler, model fixture and transition/observation code
even when --candidate identified a different archive. The new launcher
archives old/new exactly as before, retains archive-evidence.json with
the resolved request (or failed archive stage), and executes the candidate
compatibility module using isolated Python (-I -B). The child checks its
own path and the offline conversation fixture path in the new archive,
distinct commit identities, directory and request validity, and the
retained request. Original four build commands, eight runtime transitions,
legacy diary and migration paths and sanitizer options are unchanged.
The original build receipt adds the harness SHA-256; existing binary and
compiler-log receipts remain intact.

A requested migration closure returning no result previously fell through
to success; this is now rejected before any overall verdict. A legitimate
incomplete catalog remains exit 2. Both 0 and 2 must have an exact matching
child compatibility-verdict.json, with separate compatibility-launch.json
retaining launcher completion or failure. Nonzero compiler failure and
matrix exceptions retain prior build evidence. Older candidate revisions
without this protocol must be run using their matching historical driver,
rather than combining their C sources with the current Python verdict code.

Verification: twelve distinct controlled local tests passed on the exact
new helper block (7306 characters, FNV-1a 0de9af98) and parent main (3140
characters, FNV-1a 78368a54, excluding trailing newline). Real Git archives
and actual GCC builds of four small independent C probes exercised the
existing build wrapper and archived launch, including ordinary and
nonrecoverable sanitizer flags, dirty worktree/PYTHONPATH isolation,
missing closure result, partial closure exit 2, compiler failure retaining
two previous binaries, matrix failure retaining four, missing child
protocol, zero/2 exit without verdict, no requested migration, parent
archive request and failed archive retention. Initial combined run timed
out after three completed tests; remaining tests ran in smaller groups.
The parent-only run completed two tests in 2.680 seconds. These are
controlled orchestration tests with synthetic compiler input and matrix
outcomes, not original R2, migration, owner or model acceptance. Updated
existing repository regression callbacks and added parent archive controls;
the full repository test suite was not run here.

The dependency sequence remains original G01/G02 compatibility and
native-owner migration, G09 pending operations, G07 restoration and
dependent layout/host/workload acceptance. No original gate credited:
G01 open, G02 partial, G09 partial, 3/11 scoped passes, 5 partial, 3 open;
G12 deferred; 11/11 identified source-route coverage only. Preserve
complete baseline/candidate checkout requirement, actual 64 restoration
cases, ten pending cases, 36 matched deliveries, and all restrictions.

### 870sl — G11 scheduler lane measurement in all original-host placements

Volume V §09 explicitly requires scheduler attempts and useful units per
lane. Manual trace of r2.c, r2_ci_scheduler_runtime.h, the prepared
scheduler and both experimental original-host adapters, the gap repair
owner, and r2_cognitive_mixed_workload.py found a concrete source
obligation beyond previous source-route accounting. The three-file
summary counted recurrent lane visits but did not distinguish progress;
one- and four-file summaries only counted aggregate progress.

Implement a bounded returned-dispatch observation alongside the existing
scheduler summaries. The legacy/three-file report identifies feed,
recent, gap, resumed extended delivery, six intent opportunities and the
eight recurrent lanes. The prepared host maps its actual returned
recurrent/outer/intent/projection report; the single host retains all
seventeen of its native lane IDs. An unclassified slot retains calls
without a reported lane. Each returned dispatch increments attempts;
blocked/yielded take priority over reported progress. These disjoint
counts deliberately do not claim that a logical unit equals a durable
row mutation, or that all partial progress before an interruption was
measured. The existing aggregate telemetry is preserved.

Manual transaction trace: r2_ci_turn_gap_repair historically returned
zero both on a successful repair and when original native evidence was
still unavailable. The new observed helper preserves the old return
contract and wrapper; it sets repaired only after the checked existing
gap-save transaction returns success. Legacy lane-4 knowledge/extended
outage can consume a scheduler unit even with no destination progress;
capture the original return before the consumed-visit conversion.
No alteration to SQLite placement, transaction sequencing, retry,
foreground policy, original source data, or inference cadence.

The workload parser retains a named layout-specific inventory for each
process, separately before/after restart; verifies all lanes exactly
once, nonnegative disjoint outcomes, and sum(attempts) == scheduler
units. Cross-revision acceptance rejects missing candidate lane evidence
and fabricated historical/disabled evidence. Original baseline remains
uninstrumented. No pooling of semantically different lane IDs. G02
reviewed source blob identities and the observed gap symbol are updated.

Added C source assertions for the unresolved/failed/repaired gap and
nominal-versus-reported progress, and Python receipt/plan regression
controls. Verification this workload was manual trace and exact
source-anchored edits only. No new tests run, compilation or full host
execution claimed. No measured progress/fairness claim until real
workload evidence exists. The current source covers returned dispatches;
internal empty fall-through probes and optional formation/reasoning
operation attempts/useful outcomes are not yet separately measured.
Reopen G11 independent source closure for that remaining granularity,
so 10/11 identified packages have no current named source gap; G11 is
partial on source as well as open on acceptance. Scoped acceptance
remains 3/11; 5 partial, 3 open; G12 deferred.

Creator instruction: continue manual source development, no requirement
to retrieve or execute complete R2, no repeated download-only workload.
Trace next independent G11 optional/inner observation obligations and
G03/G04/G08/G09 native ownership and failure paths in dependency order.
No main merge, deployment, production stores, CI/PR reliance, topology
selection or deferred integration.

### 870sm — G11 optional opportunities and actual fall-through observations

Complete the explicitly remaining 870sl source granularity. All three
original-host placements now observe each formation and reasoning
callback at its existing entry/return wrapper. Preserve the original
consumed boolean and interleave/cooldown behavior. At actual owner
boundaries, count preparation progress (including committed gap,
bounded audit/stage, and owner-reported formation progress), model
invocation attempts, and successful formation acknowledgement or
reasoning checkpoint save. A generated reply, canceled model request,
invalid model output, or consumed waiting visit is not an accepted
decision. Preparation status is not a count of committed rows.
The previous aggregate optional and experimental model_attempts totals
remain unchanged and reconcile to these separated per-operation counts.

Trace actual scheduler fall-throughs: three-file empty recent visit,
gap probe, inactive resumed-flight check, shared knowledge/extended
empty first lane and empty extended discovery preceding active-flight
resume; four-file equivalents plus outer and inner current-projection
checks and optional reasoning projection preflight; one-file empty
recent and empty discovery preceding active-flight resume. Counters
record observed fall-through even when a subsequent operation fails or
yields. They do not replace or advance a restored cursor, record every
SQL statement, or represent all inner owner operations as separate
scheduler units. No new persistent storage, inference, scheduling
decision, native owner or topology selection.

The comparison receipt now includes both optional operation rows and
the named probe inventory, separately per process including the
pre-restart process. Require exact identities, nonnegative integer
counts, sum(consumed)==existing optional count, preparation plus model
attempts bounded by consumed, successful owner acceptance bounded by
attempts, and experimental model-attempt reconciliation. Check bounded
probe counts and layout applicability. Historical baseline and disabled
trials retain missing telemetry; do not invent comparable observations.
No previous aggregate scheduler field removed.

Manually traced include visibility, original/experimental callback
paths, actual owner return codes, first/second intent restoration and
prepared extended pool recovery. Two existing C recovery fixtures
compare complete scheduler or pool state byte-for-byte: after an actual
empty first probe, only the expected diagnostic counter increment is
added to the comparison copy. Cursor, lane, identity and flight
equality checks remain intact. Added Python receipt and cross-revision
regression cases and C optional-count control. Updated G02 exact
source-blob ledger and reasoning callback implementation symbol.
No executable tests or compilation performed in this workload.

The specific independent source gap identified at 870sl is now
implemented and connected. Restore 11/11 identified package route
coverage under the source reconciliation's stated definition; this
does not prove all source correct, all observations exhaustive or
workbook acceptance. Scoped acceptance remains 3/11, five partial,
three open; G12 deferred. No runtime acceptance or performance result.
Creator requires continued manual development; do not condition
independent implementation on Work Mode or full native execution.

### 870sn — G03/G08 foreground priority at the one-file concept selection boundary

Manual comparison of original r2_ci_scheduler_step_select, prepared
r2_ci_prepared_recurrent_step and one-file original-host scheduler
found a material parity defect. A read-only concept page advanced the
single-file finite discovery cursor and next lane. The host then
checked foreground priority; if interrupted, it simply omitted
selection, silently skipping that candidate until a later sweep.
The original three-file owner instead restores the disposable position,
and the prepared owner does not publish its discovery cursor before
selection has passed the cooperative yield boundary.

Move the one-file host's selection interleave to a host-only
r2_ci_single_file_scheduler_step_select wrapper, leaving the detached
scheduler API and direct fixture behavior unchanged. Snapshot only
concept cursor, lane and discovery narrowing/incomplete flags. Keep
one-candidate page limit and original validation of caller limits.
After the read-only concept page, check priority before candidate
selection and after a bound pending-decision read transaction.
If interrupted, restore those exact disposable fields and report
YIELDED with the actual concept lane; retain already observed unrelated
empty recent probe. Do not undo a completed selection attempt,
including a partially committed proof prefix. Pending work excludes
selection; failed pending read is reported, not silently equivalent to
no pending work. Selection result recorded and errors logged by host.
No new database ownership, transaction mutation, native evidence or
model invocation. Existing original maintenance_due behavior retains
maintenance obligation when the wrapper returns a yield.

Extend the existing actual SQLite one-file binding fixture with
interruption after concept page and after pending-decision read, exact
cursor/lane/fault flags, unchanged total changes/native callback count,
no active selection, and subsequent selection of the identical cue.
Keep wrong-binding refusal and original selected-basis/native-refresh
checks. These source regressions are unexecuted. Verified by manual
source trace, not runtime or semantic acceptance. G03/G08 partial
acceptance unchanged; named defect corrected, no new source-package
denominator or artificial completion credit. 11/11 identified routes,
3/11 scoped passes. Continue workbook-defined independent source work.

### 870so — G03/G04 original runtime reasoning flag across placements

Volume V §09 requires disabled build/runtime behavior and native
ownership compatibility. Source trace of the original host showed
r2_ci_scheduler_enable_reasoning only sets explicit reasoning_enabled;
r2_ci_scheduler_step gates its six semantic intent opportunities
on that flag, step_select gates selection, and host formation/reasoning
callbacks gate model calls. The regular recurrent concept metadata
discovery is prepared independently of opt-in. A fresh disabled
scheduler cannot start a semantic extended flight.

The one- and four-file host adapters already gated optional inference
but did not gate all semantic intent maintenance lanes. As a result,
a reasoning-disabled experimental host could process old accepted
semantic work that the original fresh disabled process would leave
pending. Align the host policy, not the underlying explicit detached
owner APIs or persistent records.

Four-file: add host_reasoning_disabled to the prepared recurrent
owner, default zero for existing detached clients. A fresh host sets
this from the original R2_COGNITIVE_REASONING flag. Read-only concept
discovery remains available, but no selection begins when off.
The prepared outer scheduler skips semantic intent and active extended
flight opportunities when disabled, and the optional input/accept
entry points refuse disabled host policy. Ordinary maintenance,
projection recovery, native source feed, gap repair and read-only
attention/prospective/knowledge/refresh discovery remain available.
An active selected thread is not a valid reasoning-disabled binding.
One-file: host-only lane mapping skips the extended/semantic intent
lanes when disabled, keeps read-only concept metadata, and preserves
its previous enabled formation/selected-thread scheduling. The
detached scheduler still has all its explicitly callable lanes.

C regression source uses existing private bound SQLite fixtures:
one-file checks every disabled intent lane map and actual read-only
concept discovery without selection or writes, then existing
interruption/enabled selection path; prepared fixture uses a fresh
disabled scheduler copy with intent due and concept discovery ready,
requires recurrent concept dispatch, no selection, no consumed
semantic intent cursor, no native callback and unchanged write counts
and autocommit for all four roles. The original fixture scheduler
state remains available for its normal enabled tests.
Manual source verification only; new regressions unexecuted.
No original runtime acceptance, topology choice, or native
installation changes. G03/G04 partial acceptance unchanged; 11/11
identified source routes, 3/11 scoped passes.

### 870sp — G03/G08 corrected historical turn feedback in one-file host

Manual trace of r2_ci_recurrent_step -> r2_ci_concept_selection_step_mode
-> r2_ci_concept_refresh_step_using and prepared selection ->
r2_ci_prepared_concept_step established that both separated hosts enable
native turn feedback. After resolving an actual complete conversation
the owner checks the exact registry revision and committed destination
episode receipt and admits an exact queue job if the receipt is absent.
This covers corrected historical turns outside the current feed/cache,
including an already registered revision whose earlier admission failed.
The single-file host instead called its registry-only detached selection.

Retain existing generic refresh APIs as wrappers. Add explicit optional
co-located feedback at the existing complete LIFE_LOG conversation
boundary, after registry/binding checks and before advancing the source
cursor. No extra native read or inferred conversation from registry
rows. The single-file host enables this mode; standalone selection stays
registry-only. Its bound write transaction checks the current registry
dependency and exact historical episode receipt; skip enqueue when the
episode exists, otherwise call the original idempotent bound queue
owner. Recheck dependency and complete layout binding before commit.
Stale dependency returns retry; failed admission returns error; neither
consumes the visit. No new schema, native record, reasoning decision,
thread checkpoint or topology.

Existing actual private SQLite selection exercise retains registry-only
proof, changes event 4 in its native table, checks stale feedback refusal,
injects queue insertion failure and checks unchanged selected position
and job inventory, then repeats the selection with host feedback.
Require one new job for the observed corrected revision/digest, no
duplicate for event 3's committed episode, exact first job/observation
retained on replay and unchanged native connection total_changes.
Existing payload/classification/formation checks preserved. Source
regression added, not executed. Manual verification only: bound
transaction, original idempotent queue checks, no native callback under
transaction, compatible original and detached interfaces. No compile
or executable acceptance claimed. G03/G08 partial, source-route coverage
11/11, scoped acceptance 3/11. Continue original-host parity work.


### 870sq — G03/G08/G11 single-file recurrent concept-source parity

Original `r2_ci_recurrent_step` dispatches selected source refresh in a
separate recurrent lane; optional reasoning returns idle while the plan
is incomplete or an unchanged waiting checkpoint needs no new inference.
The co-located host instead consumed optional model opportunities for
source refresh and for stable no-op release. Move refresh to host-only
recurrent concept-source dispatch, preserving detached lane IDs/API,
occupied discovery cursor, cooperative priority checks, bound feedback,
and one-source visit per round. Report the actual extra lane in the G11
parser. Regression source checks occupied discovery, both pre-dispatch
yields, each refresh result and exact visit progression. Source reviewed;
not compiled or executed. No new workbook acceptance pass. 11/11 identified
routes remain present; 3/11 scoped acceptance unchanged. Continue original
formation/reasoning and durable failure-path comparison, including
prepared reasoning empty/blocked outcome and original continuation checks.

### 2026-12-16 — 870sr: prepared optional reasoning opportunity parity
Original host consumes actual input-collection attempts returning empty/error (releases selection), rather than falling through to formation; yield retains selection and committed gap counts as progress. Prepared host previously conflated released empty/retry/error with idle/blocked. Added host-only CONSUMED status, preserving detached statuses, pending projection/recovery ownership and progress accounting. Added 16 status/selection cases and explicit one-file recurrent concept-source receipt test. Source reviewed; regressions not executed; no scoped acceptance awarded. G03/G04/G08/G11 remain partial/open as applicable; source routes 11/11, scoped acceptance 3/11. Continue remaining original-host cadence and durable failure parity, then matched native acceptance; full historical reread and native execution outstanding.

### 2026-12-16 — 870ss: cooperative single-file reasoning return
Single-file host now passes the existing foreground-yield callback through response revalidation, considered evidence and historical/comparison gap validation, and the last pre-write boundary. Interrupted return maps to the existing retry result, preserving the detached API and atomic commit semantics. Added eight interruption points in the actual response fixture with original checkpoint/receipt count and connection-autocommit checks. Native observations already completed may remain; no claim of byte-identical derived files. Source inspected; compilation and execution outstanding. G03/G08/G09 source correction; no new gate pass. Source routes 11/11; scoped acceptance 3/11; full source correctness and historical workbook reread not established.

### 2026-12-16 — 870st: G11/V40 native-event age across complete live workload
Re-read all five immutable workbook volumes (I 7be7ba0, II 75ba44e, III
1fc61ae, IV 93b3836, V 746daac) and original, registry and Phase E logs.
Volume III §§09–14, Volume V §§09–10 require actual resource, backlog,
latency and fairness evidence. Cache log and storage evaluation retrieved;
full historical cache-log reread remains incomplete. Existing drain clock
starts after foreground/restart and cannot supply original native event age
across phases. New delivery timeline records the existing accepted live
samples against one initial process monotonic clock, including restart;
retains exact appended event IDs and native BEGIN/COMMIT-return bounds,
current observed revision, first stage visibility, latest historical
pending sample and current unavailable/pending/acknowledged denominators.
No added SQL polls or post-exit samples. Cross-revision driver now requires
timeline reconciliation against actual writer inventory and final live
drain observation, and repeated comparisons expose the new age metrics.
These are observed age bounds, not internal commit timestamps, queue
creation timestamps, semantic reconsideration or proof of no starvation.
Added component cases for revision changes, restart, unavailable evidence,
invalid windows/IDs and mutated receipts. No compilation or execution
claimed. No topology selected, no new acceptance pass. Identified source
routes 11/11, scoped gate passes 3/11. Continue independently actionable
G11 semantic/deferred-revisit age and remaining compatibility/failure
obligations; full native execution still requires complete checkout.


17 December 2026 | 870su — G08/G09/G11, original-host deferred semantic reconsideration
Parent: 33c1eac2f7a0ba86e883ecacf03ef8c3f659ffe1
The original full-review matrix assessed 53 roots and synthesized 27 pages, but never exercised actual model deferral and explicit second-pass reconsideration under the same matched native load and restart. Reused its unstarted sealed seed and added a separate deferred-review scenario in all three placements. First pass assesses 52 roots, defers root 17, explicitly requests retry only when the native offer advertises it, then requires all 53 prior dispositions in the second-pass model input. The final adoption still requires 53 assessed roots and 27 synthesis pages; no SQL-created semantic progress, fallback model choice or acceptance weakening. Durable verifier joins deferral/seal, exact native source/reasoning receipt, matching retry basis/fence, both sessions, ordered assessment and synthesis identities, and original HTTP choices. The original straight-through review remains a separate required scenario. Add monotonic request-receive observation to model transcript, report bounded elapsed time between deferred-root offer, later durable-deferral-visible offer and second-pass revisit, and full first-to-adoption offer interval; these are fixture offer times, not real-model latency or continuous scheduler fairness. Cross-layout comparison requires identical deferred root/revision and all dispositions revisited, without requiring equal elapsed times. Scoped SQLite verifier regression source added. Original host execution and new component execution remain unperformed; no executable acceptance credit. No production store, topology selection, or main change.

### 870sv — G11/V40 dependent standalone and revision-pinned acceptance paths

870st's timeline was required by the cross-revision evaluator and actual mixed trial, but the standalone matched-layout orchestrator and exact-archive acceptance wrapper could accept a nominal passing report without it. Both now require the same validated exact native-writer/live-drain evidence for enabled common-template matrix trials; disabled trials must not claim cognitive delivery evidence. The original non-matrix mode remains compatible; older matrix reports without the new measurement remain historical evidence, not sufficient for the updated V40 contract. Added one integrated synthetic positive case plus missing/tampered/foreign-event and disabled-evidence rejections at both boundaries. These new integration cases are authored, not executed here.

Actual local component checks during this continuation: 870st timeline source `85a834c21e99b12bd220ee37f9c7c6dd9ccb7a66` and test `65f4e637a536199fa4018f0ed6efa2f50a9d51ab` were reconstructed and verified with git hash-object; Python unittest passed 3/3. 870su host review source `ab15df4813d0a3be709d4253ad7c65d51c3eed61`, existing review test `8d0b067c369a21ed464c1997c4936713f4998d20`, and new retry test `515236eeb49253bc059e66b5d5e8ae2e236ea0e0` likewise matched exact blobs; Python unittest passed 9/9. These are detached receipt checks, not native execution or new gate passes. All five workbook volumes and original/registry/Phase E logs reread, cache log and storage evaluation retrieved and partially reviewed; complete historical cache log line-by-line reread remains outstanding. No native build, production store, topology selection, or main merge. Source routes 11/11 identified; scoped acceptance 3/11 unchanged.

### 870sw — G08/G09/V09/V10: explicit durable deferred-review restart cut
The 870su deferred scenario previously permitted the first ordinary restart before the target deferral committed. The first private process now offers valid decisions through root 17 only; subsequent valid review offers receive deliberately invalid empty JSON, not a fabricated wait or checkpoint. Require the exact live deferral receipt, original reasoning slot/digest, seal, checkpoint/review, session and sixteen earlier assessed roots before graceful stop. Reopen the stopped workspace and compare the entire cut; permit continuation only in the second process. Final verifier binds the initial-process deferral and the first valid restarted offer (root 18, pass 1, one retained deferral) to the exact final retry/disposition and records its elapsed offer interval. All three placements require this receipt in the matched comparison. Existing full-review and seeded delivery cases are unchanged. Added detached boundary/source regressions for invalid advancement, missing/reordered restart transport, changed cut and checkpoint. Source authored; new tests and original host not executed. Source routes 11/11 identified; scoped acceptance 3/11 unchanged. No physical host or production database, no topology selection. Continue V40 candidate/inventory/reconciliation and semantic backlog observation paths and historical cache-log reading.

### 870sx — G11/V40 stopped candidate-local epoch, reconciliation and semantic backlog measurement
Volume V §09 explicitly requires candidate/dependency/root counts, candidate-local vs global epoch changes and outstanding reconciliation/native/semantic backlog. Added a common read-only fixture observer at stopped initial, optional restart and final boundaries, excluding its scans from measured foreground and drain intervals and before the controlled cache preparation. One-file uses one transaction; split uses the actual knowledge owner, not canonical episodic. Distinguishes the global allocator and owner barrier from per-candidate history, inventory and membership stamps, matches candidate identity by endpoints/generation/predicate/scope, and reports exact candidate-change counts rather than treating serial deltas as event counts. Counts pending cue-event rows using the two actual directed anchor ranges and union deduplication, separates unmatched bootstrap events and unknown legacy endpoints, and measures sparse catalog cursor backlog by actual rows. Retains native visit/check counters and distinguishes stored current-boundary indicators from actual owner validation. Workspace observation counts only the latest persisted checkpoint basis and retry fence, excludes intervening-review and older-pass dispositions, separates gaps/deferred/unvisited/unassessed and leaves missing denominators unknown. These are stopped observations, not claims of fresh native truth or continuous fairness. Wired into candidate matched V40 and semantic matrices, revision-pinned and standalone acceptance, and per-layout descriptive summaries. Historical-baseline and disabled telemetry remain explicitly absent; no fabricated measurements. Added three detached SQLite/source-receipt cases and updated dependent synthetic matrix receipts. New source not yet executed. Historical cache log lines 1651–1850 requested during this continuation; output truncation prevents claiming the entire range read. Historical reread remains incomplete. No native build/production execution/topology decision; scoped acceptance 3/11 unchanged.

### 870sy — G11/V40 live offered cognitive backlog, input slots and synthesis pages
Complement 870sx's stopped measurements with every actual concept-reasoning HTTP request already captured by the private model fixture. After the measured process stops, retain exact request ordinal, phase, monotonic offer timestamp, canonical payload digest and text bytes, whether a response was observed, candidate number, supplied slots, comparison/reconciliation and registry flags, complete observed inventory and native validation denominators, extended assessed/gap/deferred/unvisited counts, retry/pass, target, synthesis page receipt identities and adoption offer. No new SQL polling, no new model input fields, no foreground budget change. Distinguish absent or unreadable historical metadata from zero; do not infer a continuous session or monotonic progress from a candidate number. Validate stage counts, per-phase and overall summary and actual completed first/second-pass adoption offer for the matched semantic matrix. Standalone and cross-revision acceptance require the receipt; current candidate reasoning offers must decode, historical unavailable fields remain visible and disabled trials cannot fabricate reasoning activity. Per-layout comparisons expose actual offered slot/page and backlog maxima. Source tests updated; native and dependent full-matrix tests still unexecuted. Exact local detached checks: 870sx module 58a9bb2f4d6bc1eef1df9281976c2a89b1d3a6c0/test 15e1afdc2ba10938abe1f6fc9640101207d41ad2 matched git hash-object and passed 3/3 (sparse IDs, local/global stamps, retry fence, three layouts and read-only byte preservation). 870sy observer 610b694f5e8a0ea8ce9c89fcd10abaaad7273433/test 33627e92d86d7d641d9d5820866ff26ecac741c9 matched git hash-object and passed 3/3 (live offers across retry, unavailable metadata, mutated receipts). Historical cache log lines 1851–2050 reviewed, including durable delivery, bounded recurrent rounds and failure isolation; full log reread remains open. No new scoped acceptance, production execution or topology decision.


### Audit 870sz — original-host continuation preflight and cadence (G03/G04/G08/G09/G11)
Parent: aec82a0b46ab7a99201bdbafe906d39534991292.
The original three-file reasoning tick checks only current continuation/version/terminal/pending metadata before audit/staging, stable-wait and due-time gates. Single and prepared host adapters prematurely ran the complete input plan; the single-file adapter counted even failed preflight as a consumed collection. Added read-only continuation preflight for the single-file bound transaction and prepared current-cut reservation. Both reject stale/terminal/pending-workspace state before collecting reasoning input; prepared projection pending and failed-release recovery remain separately classified. Stable-wait uses observed checkpoint/review change, precollection foreground yield retains selection without consuming a host collection, full selection/receipt/native validation remains mandatory inside actual input and save. Prepared host audit/stage eligibility uses completed assessed coverage, while build owner checks complete synthesis; detached plan/offer behavior retained. No schema, model prompt, or native owner changes. Added single-file wrong-binding/stale/current/pending cases; prepared stale/current/rollback-failure and host yield cases in native fixtures. Native fixtures authored, not executed; no new scoped acceptance pass. Historical cache log reread progressed through lines 2051–2120 after 870sy; full review still outstanding. No production execution, topology decision, main merge, or deployment authorization. Source paths 11/11 identified; scoped acceptance 3/11 unchanged.

### Audit 870t0 — G11/V40 transcript-backed workload acceptance (2026-12-17)

Starting HEAD 558f67110378aa8f2ddf5d556909f91cbda9aa68; source/fixture HEAD aabf020702bd1e009df7480eff7269156cab62cf. Verified the branch advanced without resetting earlier work. The prior workload identified a concrete acceptance defect: internally consistent model summary rows and their own recorded digest were accepted without reconstructing measurements from the retained transcript. Implemented the shared transcript reader/verifier in d4d07be0, actual mixed workload ebef1a3f, semantic matrix 170f148b, cross-revision child and parent 34ae0793, pinned mixed parent d15852e3, standalone executor e5fc2820, semantic matrix parent fee70a173, regressions 1396622a, d5980045, f108c8b5, and explicit retention-request reporting aabf0207. Require exact canonical format-1 transcript bytes, actual file digest, independently reclassified request stages, ordinal and phase/time ordering, reconstructed phase and reasoning measurements, and exact typed receipt equality. Verify real trial directory artifacts, not caller-chosen transcript paths or symlink aliases. Preserve report-only historical helpers, unavailable older baseline reasoning fields, existing non-matrix behavior, disabled-mode restrictions and original transcript format. A pinned matrix with no requested output retains its private trial evidence until parent validation, then cleans it up; distinguish requested retention from actual verification. No extra model request, native polling, inference changes or production C/DB change. This is consistency evidence, not an adversarial signature or a proof of live model understanding.

Exact local component verification: reconstructed committed model observer blob 71e726e9b2d358e49d87b530906dc1c93cae81bc, reasoning observer 610b694f5e8a0ea8ce9c89fcd10abaaad7273433, final test d0f1ee68c1362cb706ac36928fbdf928826d4c9e in /tmp/r2-transcript-870t0, independently checked Git blob hashes. Ran python -B -m unittest -v r2_cognitive_model_observation_test: 6/6 passed, exit 0. The new decoded 53-root test demonstrates an altered candidate number accepted by the old summary-only validator is rejected by the retained-transcript validator. Other tests cover altered bytes, missing/aliased file, canonical types, stage/order/chronology, unavailable baseline metadata and disabled restrictions. Added integrated standalone/pinned matrix artifact regressions but did not execute the complete integration test or native matched workloads. No full checkout, GitHub DNS unresolved, libpulse pkg-config unavailable. No gate promoted. Eleven identified source routes, three scoped passes, executable/native acceptance remains separate.

Historical review: previous continuation read 3781–6080. This continuation read 6081–10531 with recovery of the truncated Audit 666 and 867–870b and 870o–870aa passages, and reread the specifically recorded truncated 1651–1850 interval in two untruncated chunks. The remaining suffix 10532–13807 and any earlier unidentified truncated ranges remain outstanding. Do not restart already reviewed ranges; preserve these exact boundaries in the next review. Historical focused test counts and native builds remain attributed to their original revisions. Reconcile further gaps against the current workbook and existing implementations, not superseded NEXT instructions. G11/V40 still requires actual matched native execution, original-host parity and measured resource/fairness evidence. No main merge, deployment, live launch, topology selection or deferred subsystem integration.


### 870t0 historical review completion and acceptance reconciliation
The fixed historical anchor is 558f67110378aa8f2ddf5d556909f91cbda9aa68, cache-log blob d69d5f0413c13808e72f10b4f2e83ff3ad5bc4e6 (13,807 substantive lines, trailing newline). Continued the already recorded 6081–10531 review through 10532–13807 in bounded complete ranges. Earlier 1651–1850 truncation was recovered in two complete ranges; the earlier unidentified truncations could not be localized precisely from the recorded review boundaries, so made one bounded recovery pass across 1–1650, not another restart of the full log. Combined with the previously recorded 1851–6080 review and this workload's 6081–13807 review, the fixed historical cache log is now accounted for through its last substantive line. Reconciled older outstanding instructions against later superseding implementation/verification records; in particular earlier native fixture counts and sanitizer passes remain tied to their own source revisions, not the current candidate. This completes the historical cache-log reading obligation, not a new full native audit or certification of historical assertions.
The V40 foreground-only real-model replay remains a separate context/reply measurement path: it independently reads the transcript digest, checks phase summary, joins exact foreground request/control/context receipts and source/binary identities, and does not consume or certify the offered cognitive backlog summary. Do not promote replay to G11 acceptance; the actual cognitive measurement acceptance paths now reconstruct the receipt from the retained transcript (870t0). No change to original recorded prompts or native code. Source-route accounting remains 11 identified routes; acceptance remains 3/11 scoped passes, 5 partial, 3 open, G12 deferred. The six exact-blob model observation tests remain the actual local verification for 870t0; authored integration regressions and full native/matched workload gates are not executed. No new topology decision, deployment, main merge or deferred integration.

## Audit 870t1 — replay transcript reconstruction and integrated acceptance regression

Starting revision `c0eadba71360565fabf4607434249d7631513cbd`; implementation/test checkpoint `8cd2224fc958d6982b0e68bda9adb91e4972c566` (five commits ahead, zero behind).

- `88d5773c`, `8419c14d`: factor the independently reconstructed transcript reader into shared transport verification and use it for archived foreground replay. Current cognitive workload verification still requires the modern observation contract. Replay alone can read historical format-1 records without timing or reasoning-offer fields; absent historical evidence stays absent. Request stage, phase, ordering, canonical bytes and modern measurement receipts are independently checked. Quality-packet preparation inherits these checks.
- `883309e4`, `6ad6cd72`: regression reconstructs a false foreground receipt over a retrieval-planner payload. The former exact replay function accepts the self-consistent false label; the corrected reader refuses it. Historical timed/untimed fixtures and altered reasoning summaries are tested in both initial and restarted phases.
- `8cd2224f`: complete pinned-workload parent/child regression using actual disposable Git archives and child processes, testing privately retained evidence, explicitly retained evidence, altered transcript bytes and missing transcript despite child exit zero.

Execution: complete exact Python dependency files reconstructed in a private test directory and checked against Git blob IDs before running. No replacement validators. `python -B -m unittest -v r2_cognitive_reproducible_workload_test r2_cognitive_delivery_timeline_test r2_cognitive_semantic_backlog_test r2_cognitive_reasoning_observation_test r2_cognitive_model_observation_test`: 25/25 methods, 22.282 s, exit 0. `python -B -m unittest -v r2_cognitive_model_replay_test`: 16/16 methods, 2.919 s, exit 0. Total 41 distinct executed unittest methods; earlier focused probes and repeated runs are not additive. Replay tests include actual loopback HTTP with controlled synthetic responses, cross-revision receipt/retained-binary identity, restart phase, and explicit answer-review packet preparation. They do not run Ollama, measure real model quality, execute native R2, or demonstrate host performance.

Exact tested blobs: model_observation ec5dd54dddb4e20ba54dd4ca2536c34dd38109ae; model_observation_test d0f1ee68c1362cb706ac36928fbdf928826d4c9e; model_replay cc75278d3230f19704a0a34e7ae055178afdb26f; model_replay_test e9f9d6bf844afa6eb4332ba4cced036e5c0b1abb; model_quality 03d5a5f79ca2af4601d4d1d6d1e9b5f0a4bf7aed; reproducible_workload 4a1758ed811f12f8c51f357545dab7dd45503adf; reproducible_workload_test 9c4070ddb9927291289724eb0b298abc002e66be; workload_execution 641190ad952cab65a1e2fd111cc533a2bee028f8; delivery_timeline 85a834c21e99b12bd220ee37f9c7c6dd9ccb7a66; delivery_timeline_test 65f4e637a536199fa4018f0ed6efa2f50a9d51ab; semantic_backlog 58a9bb2f4d6bc1eef1df9281976c2a89b1d3a6c0; semantic_backlog_test 15e1afdc2ba10938abe1f6fc9640101207d41ad2; reasoning_observation 610b694f5e8a0ea8ce9c89fcd10abaaad7273433; reasoning_observation_test 33627e92d86d7d641d9d5820866ff26ecac741c9; workload_args f41bb137e5d2cd90cef624461fba33c5671bb115; workload_scenarios 6063d2d9ec8869a8397b7b85b65e40efdc162663; workload_receipts 8dc956cc798997c863622deeebe2842013ce6c56; compatibility_common 80a31bfc6ef7f4a8c1886804cb8c4e70fe705422; scheduler_lane_observation 58d5bd97b4b0aadfd91936e7428fd49985d30a72; layout_matrix_summary dcbc511cecbfffa8273e513ad241d1b97d0aabe7; cross_revision_plan 03f338f26973949f76076f56ed24d04fb44b7e65.

Acceptance boundary: this closes the previously unexecuted Python pinned-workload integration regression and the replay classification deficiency at the tested scope; no native or real-model acceptance promotion. G05/G06/G10 remain scoped passes, G02/G03/G04/G08/G09 partial, G01/G07/G11 open, G12 deferred. Native full-checkout/build dependencies and representative native/real-model execution remain outside this evidence. No production deployment, main merge, topology selection, or deferred subsystem integration. Historical review completion from 870t0 remains intact.

## Audit 870t2 — G09 generated-turn capacity boundaries and G02 native ownership reconciliation

Starting HEAD e4342448a5a3bfc2504b16393f7df09b9f6e0e7b; implementation checkpoint 434ae2dc03e2f3776cb9dc5f01a38982cd9a1774, six commits ahead and zero behind. No production source or deployed store changed.

G09: the original capacity fixture exercised only an early SQLite allocation refusal on archive-only conversation acceptance. The original r2.c generated-reply path uses r2_log_conversation_turn_for_learning, with learning and self-report intents staged in the same event/pending transaction. Commits 413cbd5c and 35de76b5 distinguish event, pending and postcommit archive refusal; ab615b0f and 434ae2dc extend that fixture and its original-host acceptance receipt to all five actual write boundaries. Linker wrappers change only max_page_count on the private owner's connection immediately before the selected real sqlite3_step, never fabricate a return value. Assert each earlier write completed exactly once and exactly one targeted SQLITE_FULL occurred, restore original ceiling, and verify autocommit plus exact unchanged event/archive/pending/learning/self-report counts after each of four preacceptance failures. Archive publication failure must instead preserve the accepted turn and exact learning/self-report intents. Verify latest and prior dialogue, exact byte lengths and values, null tool/extraction fields, recovery on reopen, idempotent replay and a subsequent normal turn and reopen. The driver requires the complete measured five-boundary inventory and strictly ordered before/accepted/after IDs.

Executed ordinary and ASan/UBSan C11 -Wall -Wextra -Werror -O1 builds against actual SQLite 3.46.1, exact committed fixture blob d4dc8e71d96f05c7467f1d9e56b920c9847bda53. Local detached boundary harness /tmp/r2-capacity-870t2 used exact original Log.c blob 65c7ef7cef875d67903c58cb576b0588d9373d80 slices (78–214, 1135–1187, 1634–1716, 1814–1916: 15,229 bytes/FNV-1a 6b6f75b2; 1924–2192: 14,715 bytes/da3e17e0); exact Log.h blob e75979c25264d9468333a4f659f496afd9f65964 slices 32–49, 222–224, 252–280 (2,003 bytes/352ad298); original DDL 543–569, 611–627, 533–534 (2,049 bytes/189e0ffa) plus 638–645 (436 bytes/f5881358). Verified slice byte counts and FNV-1a against connector source. Actual transaction, readback, archive, replay, learning staging, self-report staging, and conversation lookup functions compiled unchanged. Harness supplies limited original-table initialization and reopen, and an abort-on-use stub for the unexercised link-publication dependency; sensory callback is the fixture stub. This is NOT compilation of the full Log.c owner or execution of its original startup/session/migration machinery. Final ordinary and sanitized runs both exited zero with five actual SQLITE_FULL observations, before=1 accepted=2 after=3, no sanitizer diagnostics. Full original-owner native_capacity_case and original-host failure/restart matrix remain unexecuted.

G02: actual r2_evidence_sqlite.h R2_EVIDENCE_LOG_SELECT always joins both published and pending conversation tables, while the earlier application boundary catalog omitted r2_log_pending_conversations. Commits bd1c49c3 and 3fe4b664 pin the actual Log.c and r2_evidence_sqlite.h, record the distinct authoritative acceptance/optional archive publication and replay boundary with pending learning/self-report/link owners, and include pending conversation in the original native evidence-read inventory. Independently checked all 15 reviewed source blob pins and 26 named symbol references against exact candidate via connector. Transferred exact boundary_catalog.py blob 8d0d75c5b4fe63312d7e97c6ddddc8397b8f1347 and boundary_catalog_test.py blob 4829159da6d0460cd9ac3d597f6cc3ec33ef1b50, checked Git blob hashes, ran python -B -m unittest -v r2_cognitive_boundary_catalog_test: 4/4, exit 0 (0.837 s). Tests use real private SQLite schema shells and explicitly fixture-pinned source texts, not the complete initialized production native schema. Missing authoritative pending table is now reported across relevant owner boundaries; native unobserved remains distinct; changed/missing native reader fails source match. Full actual initialized five-owner catalog remains unexecuted.

Reconciliation: G09 capacity and G02 pending-native-boundary coverage materially improved at source/component scope. No exact original-host/native or real-model gate promoted. 11/11 identified source routes, 3/11 scoped acceptance passes (G05/G06/G10), 5 partial, 3 open, G12 deferred. Current git ls-remote again failed DNS (exit 128); libpulse pkg-config unavailable (exit 1); do not conflate these with source correctness or make any deployment claim. Preserve historical review closure at 870t0 and the 41-method Python integration result at 870t1. No main merge, actual R2 launch, topology selection, Alternate Self Lab or Living Colors integration.

### Audit 870t4 — criterion reconciliation, actual SQLite contention, durable handoff cuts and physical copy costs

Supervisor anchor 2cb8767aac66081e968b0fe5899622033b7f72bd; incoming branch c04980a85bd32c09ce31df9aa8042549d61ad1a9 (22 newer commits, zero divergence). Historical cache review remains completed at 870t0. Reconciled existing fixed 55-source-criterion ledger, without changing denominator: incoming 52/55 (94.55%) after verifying historical producer blob and six exact adaptation anchors, plus G11.9 source implementation yields 53/55 (96.36%); G09.5 and G11.11 remain partial, no partial credit. Identified route coverage 11/11 is separate. Scoped acceptance remains 3/11 (27.27%), G05/G06/G10 scoped passes, five partial and three open; G12 deferred.

G09.5: 64b138b5, 5ec60fdd, 9f27168e implement one-file extended-adoption disk cuts with actual owner entry points and independent retained-image verification, separate child invocations in DELETE and WAL: two-frame prefix, durable verification, publication denial, successful publication, ACK denial, ACK recovery, idle replay. b4e36865 extends original workspace handoff to disk and reopens all three derived handles at admission/committed ACK/refused retirement/completed retirement. 1520a135 extends original reasoning fixture to disk queue/index as well as work, reopens before classification and after refused ACK. These are uncompiled/unexecuted native fixture source changes. Existing three-file formation fixture already reopens scheduler at refused ACK, so no redundant rewrite. PHASE_G_SOURCE_OBLIGATIONS.md contains explicit per-boundary/layout mapping and remaining original and one-file disk-cut gaps. No claim of source closure for G09.5.

G11.9: e05a9715 through 8732282b implement opt-in actual API returns (BUSY/LOCKED) and default-VFS xSleep retry duration, forwarding original file methods and preserving busy handler/timeouts. Current instrumented builds only; separate process/restart observations; explicit unavailable wait distinct from measured zero, no claim of all kernel or mutex wait time. Exact observer blob 4754a71bf3c84a1e26e6464af3b5fc12405c55f1 and C test dfdf3cdad1fd55b1c30a517701868aa6c71ec26d locally hash-matched, C11 -Wall -Wextra -Werror, actual SQLite 3.46.1. Timeout receipt calls=7 busy=1 locked=1 sleeps=5 sleep_us=25000 sleep_ns=25434702 invalid=0; successful retry calls=5 busy=0 locked=0 sleeps=8 sleep_us=103000 sleep_ns=103810397 invalid=0. Both exit 0; uninstrumented timeout exits 0 with no receipt. Python parser efa45d76d1e413594d9958949ae20369632ab983 and tests f576ea5439e5493b99bafc4fe27cfaf7e36f6ed2 exact hash-matched, four unittest methods passed, actual logs parsed. Full integrated workload unexecuted. This closes bounded contention instrumentation source criterion, not performance or acceptance.

G11.11: 086d4b0b, 59256fe9, 640caa49, d44aad94 add actual assembly timing and separately measured stopped derived physical SQLite backup/restore into matched 36-trial component layout matrix, validated logical images and per-role bytes, source seal, complete inventory and summary. Exact physical cost module 66748ec6e3b1be1c058e0f5f4d9c183e995a531a and test 1188210e5db9e3e9493cc10427d686bbed38de50 hash-matched, three Python unittest methods passed against real private SQLite copies using fixture backup/image callbacks; actual integrated matrix, original audit backup/typed image route and native-history regeneration not executed. Remaining source gap: comparable regeneration of derived state from native history, not a copy or physical assembly timer. No source credit for this partial.

No production owner behavior rewritten, no live robot, main merge, topology selection, deferred subsystem integration or fabricated native acceptance. Full source checkout unavailable and libpulse development dependency still absent (pkg-config checked); use actual native cases when environment permits. Source-obligation ledger is the completion authority, not older route percentages. Continue precise G09.5 missing durable cuts then G11.11 regeneration route.


### Audit 870t4 continuation — identified source criteria closed; executable acceptance remains outstanding

Source checkpoint dc8062a459234e9f83d87dc8feb86e64b8c8f5c3; criterion ledger 8c1999d30018b8b7e5e6b9bbe7f81aba6e3cf4cc. G09.5: fcbb3d43 and 7e0879aa add actual disk-backed, independently assembled one-file DELETE/WAL owner reopen paths at admission/claim, committed destination with denied ACK, terminal ACK, reasoning/classification, formation and workspace checkpoint. 9cc7f4e5 adds original scan queue/index/workspace disk reopen after admission committed with cursor denied and after terminal ACK. e9d5ccc8 adds actual one-file journal-dependent thread/cursor atomic rollback, reopen, retry and terminal state. Original ordinary and cumulative knowledge already have disk scheduler reopen paths; do not duplicate. These are source additions, not executed native cases.

G11.11: d92919e5 adds original native bound empty-owner initializer that refuses an existing witness or derived files, enrolls actual native generation and preserves the source. 4fe103ca and dc8062a4 add exact-revision archived native-history regeneration driver: real disabled seed, common sealed native corpus including duplicate text with distinct IDs, empty prepared original owners, independent one/three/four-file trials, rotating repeated layout order, separately recorded assembly/startup/sampled acknowledged completion/shutdown times, exact receipt and distinct episode inventory, final native record preservation, and stopped four-file projection verification. This is deterministic historical turn/episode regeneration, not recovery of model-created knowledge from native text. Run with python3 tests/r2_cognitive_native_rebuild.py --candidate <exact commit> --output-dir <empty private directory> --repeat 3 --history 128; separate --sanitize run if supported. Native rebuild C/Python integration and new G09 native cases have not been compiled/executed here. No measured rebuild costs claimed.

PHASE_G_SOURCE_OBLIGATIONS.md is now 55/55 identified deliverable-level source criteria (100% under the fixed, equally weighted ledger), 11/11 route coverage, 3/11 scoped acceptance (27.27%, unchanged). No currently identified independent source gaps, not a guarantee of correctness. G01/G07/G11 open; G02/G03/G04/G08/G09 partial; G05/G06/G10 scoped passes retained. G12 deferred by creator authorization. Native checkout/build (including libpulse development dependency), actual matched host execution, timing/resource comparison, and real-model evaluation remain the next dependencies. Reopen a criterion if native verification reveals a concrete source defect. Do not restart completed historical review or inflate acceptance. No main merge, live deployment, topology selection or deferred integration.

### Audit 870tl — independent native execution and measured continuity

The current acceptance ledger records 55/55 source obligations, 4/11 eligible accepted gates, and 22 executed, 21 partially executed and 12 blocked prerequisite groups. G09-A3 through A9 are executed through the original owners and recorded durable inputs. The model-driven original execution conditions and controlled V40 comparison remain as defined above.

Both 32-case initialized native-only restoration matrices passed and each build recovered the two prepared projection cuts. Sanitizer receipts use ASan/UBSan with leak checking disabled. The original linked-Diary template and the original relocated host comparison remain outstanding under G07. Both alternate layouts passed actual disabled storage and rollback to the original three-role executable on the native history corpus.

The first original matched reasoning repetition completed DELETE and WAL in all three layouts. The native-history original rebuild completed two of the planned three rotations with all 129 turn identities and matching records. Timing, byte counts and independent checkpoint/restore receipts are retained in [the Audit 870tl evidence index](evidence/870tl/README.md).


## December 23, 2026 — Three-file detached terminal transfer, restart ACK and native recall

Entry checkpoint 79b44b8a87d869dccc7ac89e52283fd5cf22a98c; promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c; isolated combined candidate afc0674973b48162e957ed3d2c5e90203be9fdbc remains unpromoted. Run 51398951073 jobs 158812917334 and 158812918099 checked twice: both in progress at step 4, no artifacts; do not duplicate. No original compilation or matrix verdict inferred.

Original deferred failed matrix artifact 17677948107 downloaded anew, ZIP SHA256 11489a6177a6ca57ec3d3cd75222df2d5eb10cb79d2886b8f459fde604f32f14, CRC passes, actual archived revision b6acd546350901f3eef6926c40e5db4d132a9f06 and exit 1. Source package 17668916626 SHA256 b4314d8392db87e82cf3fba84d141e0312c08a401d0d20f89a20d249c8f025c5, candidate 87281d7a8f179b6eb2a4ec12ae51fc9134488668. Reconstructed the exact two promoted E052 headers on the disposable package using the actual 34fc patch, hashes history 5d638ff152804646a754ec4fb6be5da1e5843cbd and inventory ce6262a3611f150d2ac40633b6555fd81022ea96. This is a scoped legacy three-file fixture on 87281+E052, not a full exact afc0674 checkout or its integrated test. No production source modified. Original raw artifact remains unchanged.

GCC 14.2, SQLite 3.46.1. Strict ordinary and leak-enabled ASan/UBSan builds of original tests/cognitive_matched_reasoning_runtime.c and new wrapper transfer.c: gcc -std=c11 -Wall -Wextra -Werror -I src/candidate -I src/candidate/tests <fixture> -lsqlite3 -lcrypto -ljson-c; sanitizer adds -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie; ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Actual ordinary/san binary SHA256 legacy b0b16bd069660c2d61f9654dbe744f45e61bad3360ca454f6acbba626b4f4ad8 / 12cac2768dce1cf6f9e15d46f7ce625973bf9cb3ecfd7011fef6871545c56f8b; transfer 639412921982ba945e7ca063d5c3cf5d10259b6feaa50801f846601b1ef03938 / e557a834b062b8a3b158c31fdf216c624d1898ad77478449f74da835c0b14c80. Fresh three-file workspace copies from matched/run/deferred-review/three-file/workspace for each mode. Run legacy three 1 build then three 1 adopt with absolute native R2/r2_memory.db, cognitive-workspace.db, cognitive-queue.db, cognitive-index.db, quotas 16 16 8 8 8. Then transfer three 1 partial, deny-ack, ack with same remaining args, each separate process. Finally legacy three 19 recall (same args). No semantic SQL mutation; wrapper calls original transfer owner and asserts state. Original fixture recall uses actual native evidence. Each build/adopt/partial/deny-ack/ack/recall ordinary and san passed, byte-identical corresponding stdout. Build v135 unchanged native reads0; adopt v135->136, native reads77, manifest 32a1c85ab1ceec1ac550121390fc5d5a9df6a21aa05eb35b411a9f3c6c42ec2b, seal cd5df1890f0492d8d8ab7c83d7228a303b864d2570ac47c54c19ffada0811516. Partial 40 calls, 39 frames, no reads, pending. Reopen deny-ack 201 calls, 106 native reads, 80 frames, one proof, 53 attributed sources, pending despite committed destination; fault uses original test pattern TEMP trigger on the disposable legacy workspace. Separate reopen ack 1 call, 0 native reads, state2; repeated transfer returns 0 with no durable changes, no native reads. One result, one proof, 53 exact attribution rows, 80 byte-equivalent frame rows in both roles and verified cursors at80; identical decision/result receipt135, thread1/version136, operation 5b57585f655f480320a7036efb1ffb5bad091fed076b1a8f8b5d6c7d9493b318. Schema25 throughout. Real historical cue19 recall: candidate1 result1, historical roots53, fresh endpoints2/2, feedback anchor19, current state1, 3 native reads. No original foreground feedback/disputed follow-up yet; original mixed stopped native last event4272 is normal workload conversation, not feedback. Do not insert fabricated original feedback or claim actual original foreground acceptance; use original mixed driver on authorized disposable copy or separately label a scoped fixture, preserving genuine native event and owner paths.

First test draft used sqlite3_update_hook to arm commit denial, but the hook did not fire for this WITHOUT ROWID decision table; destination and ACK actually completed, then the fault assertion and following replay-ACK assertion failed. Preserve this fixture failure, not a source failure. Initial pipeline did not use pipefail; subsequent fresh corrected trials used pipefail, original TEMP trigger refusal, explicit results. First-draft source retained in compact archive; stderr was observed but not saved in local log. Corrected readback independently checked eight DBs per mode (16 total), integrity_check ok and foreign_key_check empty; ordinary/san readbacks equal. Derived full readback JSON SHA256 9c8fd53311cac4659e4cd7afb02f627b04a63d9f52cf59bb7436a9a76dc88b8e Git blob eb6a2d079dcbf0624f0a351164a51a8f4d2494ae. Compact exact selected archive evidence/three-file-detached-79b44b8/three-file-detached-compact.tar.xz 5420 bytes SHA256 8854b1268271bc84164c87be7bb8b5f1d8443a606668ef228f069556ed9bf374 Git blob dc2e25441ee7ebad1537a76a5df1429e22c5621d matched local hash, contains final and initial fixtures, E052 reconstruction and independent readback script, exact selected ordinary outputs (san stdout compared equal), original adoption request/response/source receipt output, first partial output. Full local archive /mnt/data/r2phaseg/three-file-detached-selected.tar.xz SHA256 27243092f7fbaed50c7e8c5bf29472f1832c8ebf08ff3d6fad493eecb227ceed Git blob 038eaf18d8156783fcd02349240a2fa246afc08e contains both mode logs and full readback, not durably imported; regenerate from exact source, archive and scripts. Binaries not retained. Reconstruct on fresh copies, never mutate retained raw original.

Detached transfer/ACK/restart and actual cue recall gaps now verified at this scoped revision. No original timed-matrix credit, no new formal acceptance, no source promotion. Historical 55/55, 28/28 plus E052, 40/42 individual, 36/42 matched, 9/11 formal, prerequisite 49 executed/5 partial/1 blocked unchanged. G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. Current turn read current return runbook and targeted historical evidence, original source and fixture; did not finish complete fresh reread of entire cumulative runbook and all required volumes. Four-file combined host and G11 source/drain investigation not advanced in this turn. No live machine, main merge, frozen comparator changes, topology choice or deployment. No active promoted error newly identified, leave error ledger live entries unchanged; record isolated test-harness fault historically.

Next: check live ref and run 51398951073 jobs/artifacts FIRST; independently authenticate exact original results per prior section 2. If still active, continue the original three-file foreground feedback/disputed-follow-up and four-file host bottleneck/ownership/fairness/interruption/restart work, plus G11 actual frozen-source pre-serialization allocation and owner drain. Do not repeat already completed detached transfer unless necessary to reconstruct a fresh post-adoption workspace or verify exact combined revision. No fake acceptance or duplicate runs. Preserve all previous evidence and requirements.


## 2026-12-23 continuation — original reconciled full-review result (supersedes running status below)

Original run 51398951073, workflow 71aff6935b4717dd425dcc18622c8a2d8f87e4ec, exact isolated source afc0674973b48162e957ed3d2c5e90203be9fdbc. Job 158812917334 completed, original matrix exit 1. Job 158812918099 deferred review remained step 4 in progress on latest observation; no duplicate workload launched.

Authenticated original ZIP 17695475022 (713 bytes; SHA256 4683edbb67b0dc790d0217b108e751c87234c7567a879a0df7ee2bb9d1da364c; Git eab8c728968dc7e20d2f4b2376039974e89b5823; inner cf821c6f6671ee91d748032ca79e83ae4dd706bac6cbd7c8771292d425bc4977). Four actual compile exit files are 0: prepared ordinary/san and single ordinary/san. Binary SHA256 receipts respectively 5d8581e44340cd9c3444f6fe9d102f3392c671e2f1ff2303957fa0ee23d520fb, 617e3d4b4ba4b76a7b88eda7de2e44f17ea12d2a700d178a3249be91202425ac, 89a642732be9f7128f23a95ea1df4f3671e7638d784463c4b775a93b452f8bcd, 0f666ebbfc6e4be242d0844fd8896c73925eb89a3412749311efbb618c181a79.
Authenticated original matrix ZIP 17694842010 (9262985 bytes; SHA256 2f7abde2f5706421e32a7a67850c328bd4aefc05eccc3ed898e6d9698fdb2565; Git 91c0d4778562858f458137e3b4034feb4a447fdc; inner af3439869eff568572b0d91c318f12e10df0ab1e75693dd71e374654e3ae0486). Original ZIPs passed local CRC, length, SHA256, inner SHA256; actual revisions match. Exact artifacts, metadata, pinned reader, and reader outputs preserved in evidence/continuation-51398951073-full/. Retention run 51410196881, workflow commit 4a19c9e0c9b52e67d34888edc20010993c6e6d23, retention commit ed442f776a0a4b0f5c859212a4e20d83338dbc75. Both repository ZIP Git hashes independently read back equal the local originals. Pinned reader 6510940cd7f79598139cc06935851252a42c3c07 exit 0, result SHA256 6ae0a54c4bd57c7ef386d315905ffb9eccb26f26b1aafe8fdb65b99d4072a593, Git 7aee3fb06a71347e2ba6c15244daaec632e85050. Reader PASS means reproduction of the original FAIL, not workload acceptance.

Separate local readback archive full-review-local-readback.tar.xz (SHA256 b6035433eab6b150d9031414975f2b5acbdd457b02c8210e0f2cc13ce60c3926; Git f33a429d6275d441dde9a1689d6d24597ec0077d) includes exact local script and JSON. Verified 247 Python source files against packaged 87281 git tree; independent complete tree comparison with afc0674 found no tests/tools Python deltas. Local script invoked original native, transcript, integrity, history, and ownership verifiers. Both accepted layouts (three/one) verified actual 53 assessments, 27 synthesis pages, state 2, one result, 53 delivery sources, original actual foreground feedback and disputed follow-up. Four-file 53/27, state/result/sources 0/0/0, audit cursor (53,53,53), thread1 version81 stage80 state1, 80-frame manifest sealed, manifest ID 75e5208908f09cc29786c3d7b29003ae448a653eb2657795b6750ec32799e22a, seal 857be37ae5aeed787f7ba9e3b76af07e18ab1098f1008859dc3d2423451b1c6d, stage serial241. Projection ack/applied 8984, head8985, common digest cf458b126c7de5fe98288b98a439762a34fa849fd92a91765473dfa1b72a042e. Both original appended/foreground cohorts 34/34 acknowledged, 27 pending jobs, no feedback/disputed follow-up because adoption absent. Native event counts 4232/4230/4232; transcript request counts 264/251/264. All 23 local retained DB integrity/FK checks passed. Original four-file review offers first35.0812s last561.7296s, median gap8.7064s; synthesis first570.3101s last791.4626s median gap8.4475s; no knowledge adoption offer. Three-file synthesis first375.6641s last488.9115s then adoption offer593.6360s; one-file first395.7196s last521.9070s then adoption653.2053s. These are verified fixture request timestamps, not commit timestamps or real-model timings.

Failure is now localized to completed sealed manifest without adoption offer before original host deadline, not assessment/synthesis incompletion or compilation. Do not conclude projection gap caused it: projection preflight, selection rotation, model cadence, terminal stage/offer and real host fairness need causal tracing. Source inspection of r2_ci_prepared_scheduler_reasoning_input_mode and r2_ci_prepared_extended_build_step locates projection-idle gate, host-build AUDIT/STAGE return, rotation, preflight and model_due gate; no source change or root-cause proof claimed. Next executable independent investigation: obtain exact afc0674 four-file source dependencies, copy retained stopped workspace, inspect/execute projection catch-up, selection/preflight/build sealed-offer and model input/save path with authentic native reader; record stage/receipt/projection transitions and interruption/restart behavior. Compare actual host cadence and owner interactions, not just detached speed or CI green. Preserve original matrix failure. Three-file detached transfer/ACK/recall independently completed in preceding entry; full original three-file now also verifies foreground feedback and disputed follow-up, without equating the two scopes. No new original credit, 40/42 individual, 36/42 matched, 9/11 formal. G08-A3/A4/A5 and G11-A3/A6/A7 remain open; G12 deferred. G11 frozen comparator unmodified, G11 not independently advanced this turn. Promoted source and candidate unchanged, E052 preserved. Full mandatory reread not completed; current instructions and targeted cumulative/source/evidence sections read, full prior records preserved verbatim programmatically.


## 2026-12-23 — reconciled deferred failure, four-file terminal audit optimization, and G11 budget diagnosis

Pre-checkpoint development HEAD 7fcd6dcd09ea2d9dbba7564379a53b70ca744236; promoted implementation unchanged 34fc387a2a8d2f048326b73cb8ce5cee4de3800c. Prior isolated afc0674973b48162e957ed3d2c5e90203be9fdbc. New isolated candidate 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 on phase-g/terminal-audit-snapshot-afc0674, tree e1b00fbd831fa2f92c57aed1ff52685b073a49a8, exactly three changed source files relative to afc0674: r2_ci_extended_audit_cursor.h ca8b5666c8e2a763b8cbabd9ba1e89c831ab1442; r2_ci_extended_manifest.h 3e3cf4e7c3d71932d710ff53e52cbd82abf9897c; r2_ci_prepared_extended_build.h 96f2bfc7e745216bb917195cbf7165808830e6ef. No promotion, main merge, deployment, live host, topology choice, frozen comparator modification or acceptance relaxation.

Original run 51398951073 both jobs completed failure. Deferred 158812918099 exact afc0674 workflow 71aff6935b4717dd425dcc18622c8a2d8f87e4ec. Compile artifact 17695172383 713 bytes SHA256 9407b9e8f335483f1531d2fcd2f3955ea5d2dd6c927c81db6fb1d75f8aef4292 Git 95c176e912dce4eb50191322eaa02420edd5bebb inner ccafdd9b19e52549ead2ae32df7336da07e028f21b091143445b113258653d65. Four actual compile exits zero, same binary hashes as full-review. Matrix artifact 17695059335 8869556 bytes SHA256 2b9ec26c347fd17c738d17ee2313ba0060a3c331cac328412689c28870af37bc Git 20f27f63f56845b64b3619d08456a84850de09d6 inner 45ccdfda0b50a2e23abc14900cff9b9ff1fca3dbdd25dcebd79d2777abfad2b7, ZIP CRC checked, exact revision and exit1 independently read. Pinned original reader 6510940cd7f79598139cc06935851252a42c3c07 exit0 reproduces failure, not pass; readback SHA256 3ca53366d239963ab6eb83cb1be8ca75847b0862cab6eaa21ceca72dc6c460cd. Retention workflow e3de09011ac04a10edfd280ccb61d0f4afc6030f, run51415767041, retained commit c756bbca575880737e1b2a0fe50e62c56204ec7e. Exact raw and readback imported into evidence/continuation-51398951073-deferred. Three/one-file 105 assessments (52+53), one deferral,27 syntheses,0 decisions/results/sources. Three-file adoption offer at observer ns1028951601428 but no commit; one-file no adoption offer. Four-file 92 assessments (52+40), one deferral,0 synthesis/decision/result/source. All three cohorts original restart-cut and prefix verified, retry version55 receipt54. Both cohort ACK counts34/34 each layout; four projection ack/applied/head9220 digest82dd20ab0b15b6eabfaa37263919715400897f304adb4686e9ab9f492475211e, 35 pending; no global drain. Three feed4272/4272; one295/4185; four201/4185. Original verdicts and historical coverage unchanged; not a new pass.

Prior full 17694842010 stopped four-file v81 after53 assessments and27 syntheses, stage80 state1, independent verified22/80, manifest75e5208908f09cc29786c3d7b29003ae448a653eb2657795b6750ec32799e22a seal857be37ae5aeed787f7ba9e3b76af07e18ab1098f1008859dc3d2423451b1c6d; projection ack8984/head8985. Refines prior failure to incomplete independent verification before offer eligibility, not a rejected adoption request. No proof projection gap caused deadline. Actual detached scheduler fixture from authenticated stopped workspace recovers projection, yields to foreground, reopens at32, advances22->80, authenticates adoption input with real native reader. Source package87281 plus verified dependency-closure substitutions for exact afc0674 (153 repo header dependencies checked, five changed headers). New candidate removes duplicate completed-audit reconstruction only inside same owned transaction: durable audit can return completed immutable proof/epoch only if already complete, not advancing; manifest exporter uses common header/hash/cursor logic, same connections and unchanged total_changes/layout, prepared build consumes it immediately. No independent frame verification, seal/authorization/commit/pending decision bypass; no cross-transaction reuse exercised. Helper relies on same-cut caller discipline, not an independent cross-transaction lease token. Generic exporter still authenticates own audit. Other complete host paths require integrated verification.

Fresh copies control and candidate GCC14.2 strict -std=c11 -Wall -Wextra -Werror linked sqlite3,crypto,json-c; sanitizer -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie; ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. One durable verification frame22->23: workspace107 statements/21868 VM ->82/14919; episodic91/5887 unchanged; knowledge1295/87637 ->878/62438; total115392->83244 VM (-27.86%). Ordinary and san profile outputs equal. Control/new ordinary/san reopen and verify80 outputs agree except timing. No claimed host latency gain. Earlier full stopped four-file artifact17614444754 SHA256 feed900267688ea907adeb4385d29846dc7d788796685e65d118adf4db1829bb authenticated source038c302f1c0b4ac2ce96c93ce1d6590654eade30: stage77->80 with actual prepared owner then verify1; stale version82 refusal, foreground yield without write, deliberately corrupt audit checksum refused, deliberately missing cursor rebuilt one audit unit without advancing verify. Twelve stage/fault cases (control/new ordinary/san) passed. Actual adoption on verified80 copies through scheduler reasoning input and accept, original scripted review policy decoded JSON equality; v81->82, one decision, exact seal and manifest, replay rejected without another write. All four adoption logs byte-identical. 24 detached/profile/fault/adopt workspaces x9 DBs =216 DB integrity/FK checks passed; compared durable rows equal within test groups. Four-file destination transfer/delivery/ACK and real subsequent foreground not yet proven. Initial combined long local candidate san continuation timed out; interrupted copy discarded and fresh rerun passed. Initial Python adoption equality check compared JSON string vs object, corrected decode; C result unchanged. Local fixture source reconstructs verified transitive header closure, not entire exact checkout or whole host.

Original full-review only rerun51418550843 job158880838779, workflow commit2bf9845f0a743f0f12fa2a61809b6452c481644f on phase-g/acceptance-8719, .github/workflows/r2-phase-g-terminal-audit-snapshot.yml blob f6ad4b79a85f37557358d305e1c42a61c2719e14; exact 61aa862, original timing history4096/turns32/interval.5/wait900, original verifier, all prior headers incl E052 pinned, strict compile checks and leak-enabled ASAN/UBSAN halt. At checkpoint step4 in_progress, no artifacts. Reconcile actual exact artifacts matched-full-review-san and strict-audit-snapshot-compile-full-review-san before awarding any credit. Do not duplicate unchanged workload or infer compile success from step4 active. Deferred four-file stop is earlier than terminal optimization; continue second-pass assessment throughput and scheduler/owner drain independently.

G11 original cross ZIP17314196967 run50486228168 SHA256 7bbdbbf82e626b839f88422dc734a16b0c2a59df0d8c2832fd8d10ac6026bd42 CRC checked. Frozen baseline d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc r2.c fceb2698bf00fb6531bfcf1572f8f8b33253842e; historical candidate957f9265eea609ed31e85db90c40c09966a9161e r2.c735fe762e6993572c77a0bb125148b9b867289e9. Both r2_prior_exchange_bytes/r2_required_inference_bytes reserve prior/full required bytes pre-serialization; r2_fit_complete_input baseline4617/candidate4653; r2_selected_dialogue_covers_overlap baseline4922/candidate5029; r2_bind_life_overlaps baseline8454/candidate8619 constructs section_without_duplicate replacing verified duplicate with "See dialogue."; final substitution baseline5485–5504/candidate5592–5618 after budget reservation. Actual 40 transcripts x35 foreground answers=1400: 1360 wire-derived predictions match, all40 remaining at ordinal33. Restore exact USER SAID:\n + retained previous user + \nR2 REPLIED:\n + retained assistant in place of See dialogue. (139 added bytes). Original floor/ceiling calculation reproduces all40 recorded predictions exactly: 32 differ by44 tokens,8 by43. Mechanism consistent with exact source and every retained mismatch. No controls changed, not proof baseline recall or global drain solved. Original frozen baseline missed event29 in12/12 (16 requests); controls differ; 32 drain failures; no supplemental comparator acceptance.

Compact exact local fixture/selected-log bundle evidence/continuation-61aa862/terminal-audit-fixtures.tar.xz Git de92826e532130d6a72d198f5d3217c30af1f9e2 SHA256 db0c136dbe937c01dddd67c14b615b8f90d167261c43761953379debb832b2c1 includes check.c profile.c stage-fault.c adopt.c g11-budget-overlap.py, binary hashes, selected logs, comparison JSON, independent deferred readback script/JSON. Full local text bundle terminal-audit-evidence.tar.xz SHA256 72ed28d4ee2e1a8fbbe1f2dcffafd1f57aadc43c812e7bd0c7300ee5d9394cb2 Git a68109b3285626a7f7059c9744a4f78f7d82d062 includes all local test logs, dependency hashes, readbacks and G11 full result; not all full-bundle bytes imported into Git this turn. Original raw evidence imported intact. Volume V read; current handoff and targeted source/records reviewed; entire mandatory fresh reread not completed. Preserve every prior entry and permanent book and five workbook blobs.

Acceptance unchanged historical source55/55, repairs28/28 with E052 independently preserved; individual40/42=95.24%, matched36/42=85.71%, formal9/11=81.82%. G08-A3/A4/A5 and G11-A3/A6/A7 remain open; G12 deferred. No new formal acceptance or new production error closure. Next: verify live tip/permanent documents, reconcile new original full-review artifact and actual results; complete four-file durable destination transfer/ACK/restart on exact candidate if still needed, investigate deferred four-file assessment throughput (not same terminal bottleneck), G11 strict baseline/owner drain and original criteria without substituting scoped trials. Record exact evidence, retain all history, replace handoff again.


## 2026-12-23 — four-file detached destination/ACK closure and original G11 drain localization

Pre-checkpoint HEAD eb16eab943ccc61528775d87db4136970afd451b. Promoted 34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 (phase-g/terminal-audit-snapshot-afc0674) unchanged. The original full-review run51418550843 job158880838779, workflow2bf9845f0a743f0f12fa2a61809b6452c481644f, was checked repeatedly and remains in progress at step4 with no artifacts at last check. No new workload or duplicate. First reconcile exact artifact results when available per original handoff section 2.

Four-file terminal continuation completed on separate disposable copies of prior authenticated detached adoption fixtures (original full-review artifact17694842010, exact source afc0674; previous candidate61aa862 verification and adoption on copies, receipt81/version82). Actual prepared lane source functions r2_ci_prepared_extended_stage_step, r2_ci_prepared_extended_read, r2_ci_prepared_extended_fresh_step and r2_ci_prepared_extended_replay, original read-only native owner. No semantic SQL mutation, no live machine. Recomputed 153 compiler header dependencies; relative to previously verified afc0674 dependency hash list only the three exact 61aa862 changes differ: r2_ci_extended_audit_cursor.h ca8b5666c8e2a763b8cbabd9ba1e89c831ab1442, r2_ci_extended_manifest.h 3e3cf4e7c3d71932d710ff53e52cbd82abf9897c, r2_ci_prepared_extended_build.h 96f2bfc7e745216bb917195cbf7165808830e6ef; independently verified repository comparison only those three source files changed. E052 header pins still 5d638ff152804646a754ec4fb6be5da1e5843cbd and ce6262a3611f150d2ac40633b6555fd81022ea96. Scoped fixture, not entire exact checkout/integrated host.

GCC strict -std=c11 -Wall -Wextra -Werror -I <candidate-test> four-transfer.c -lsqlite3 -lcrypto -ljson-c -o four-transfer; sanitizer additionally -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie and ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Final ordinary binary SHA256 5beee97422815a55526b15a75420536fd98b62deca04dda3eb89ff6f05b42fe5, san ae56ebd9bd1c67c5ae98c946ee8edb6be931a4a56cb30a53a0bdd7b271f86527. Reproduction on fresh authenticated post-adoption copies: four-transfer "$d/cognitive-prepared/split-projection.json" "$d/R2" "$d/cognitive-workspace.db" "$d/cognitive-queue.db" "$d/cognitive-prepared/episodic.db" "$d/cognitive-prepared/knowledge.db" "$d/R2/r2_memory.db" partial, then deny-ack, then ack, each a separate process. Use same exact arguments for san. Stage partial40 calls, 39 frames, state1, no destination result or native reads. Foreground yield did not change any role. Reopen, 122 stage calls to independently verified80, no result. Foreground yield before freshness has no writes or native reads. 80 freshness calls (202 total after reopen), 106 native reads, 53 fresh source attributions, still no result. Commit hook on workspace rejects actual ACK once: 203rd call returns recovery-required6, destination exactly1 result,1 proof,53 sources, workspace state1. Separate reopening ACK one call via exact result replay without native reads (reader deliberately fails if invoked), state2. Replaying stage owner returns APPLIED3, zero durable changes. Ordinary and leak-enabled sanitizer corresponding stdout identical; 18 integrity/FK checks pass. Independent readback matches all workspace/destination manifest, frame and verify rows (80 frames) and full result, decision, proof and delivery-source rows ordinary vs san. Same manifest75e5208908f09cc29786c3d7b29003ae448a653eb2657795b6750ec32799e22a, seal857be37ae5aeed787f7ba9e3b76af07e18ab1098f1008859dc3d2423451b1c6d retained. No native semantic mutations, no actual downstream foreground/disputed follow-up performed. Initial fixture used wrong native lock directory (root rather than R2), refused opener, corrected invocation. Initial ordinary ACK actually committed but fixture incorrectly expected stage replay IDLE rather than APPLIED, exit134; corrected and repeated fresh ordinary entire sequence successfully; san partial ran initial fixture before only the later replay assertion was changed, san deny-ack/ack ran recompiled corrected fixture. No production defect demonstrated by these fixture errors. No new original timed-matrix credit.

Exact compact evidence evidence/continuation-four-transfer-61aa862/four-transfer-compact.tar.xz SHA256 5f106a10ab2703ac9e0d052e72f0b4f4e7eb812dbfa0942db1929c9571948ab1 Git fa2132e97a479ec48aa0f233792f001f1e7384af (4772 bytes), includes initial and final C fixtures, exact logs, readback and G11 diagnosis scripts, hashes and compact G11 summary. Full local /mnt/data/r2phaseg/four-transfer-evidence.tar.xz SHA256 8780444fee0defee309ff200e4e3549db13483cb924d662acc3ef0294f078d9d Git7f819aa1b232d43848d68cfb3bfccdebaa78e462 (14124 bytes), includes full readback JSON and dependency list, not fully imported into Git. Derived readback SHA256 0929bc082b0b380040841635896ede121f3d2cfb5567df0e55d078a48ded0521 Git cc1ffde654b01d9856acdb553a204e723a3c4cf8. All original raw archives previously retained intact.

G11 original frozen artifact17314196967 SHA256 7bbdbbf82e626b839f88422dc734a16b0c2a59df0d8c2832fd8d10ac6026bd42, CRC verified. Original workload-progress.json SHA256 1ecef64595bf2295b49c4a5c437d479580942b083ac24cc793a6eb60949635fd. g11-drain.py verifies all 32 enabled trials failed both stopped and last live drain checks; exact original 180sec drain and original controls retained. Historical cohorts4096 each, all32 have more unadmitted than admitted-but-unacknowledged historical roots. Ranges across eight per group: frozen baseline three-file historical ACK5, unadmitted4083, admitted-unacked8, appended/foreground ACK0/0, feed41. Historical candidate three-file ACK1317–2743, unadmitted1352–2775, admitted-unacked0–4, appended128/foreground35 all, feed1349–2772. Candidate four-file historical ACK43–44, unadmitted4008–4009, admitted-unacked43–45, appended36–37/foreground9, feed115–116, reported historical/maintenance89–90 each, projection178–180. Candidate one-file historical ACK406–425, unadmitted3589–3608, admitted-unacked81–82, appended128/foreground35 all, feed516–535. Baseline lane telemetry absent (initial script assumed present, corrected to null rather than zero); original sqlite_profile false. These are original end-state counts, not matched resource acceptance or cause proof.

Independent second script g11-raw-drain.py extracts exact role DB bytes from original ZIP into disposable read-only copies, confirms all32 enabled feed cursors and queue job state counts equal recorded final_progress; 64 DB integrity/FK checks pass. Four-file raw projection ack/applied/head respectively: trial1 poll cold636/636/636, warm647/647/647, endpoints cold643/643/643 warm639/639/639; trial2 poll cold647/647/647 warm640/640/641; endpoints cold643/643/643 warm649/649/650. Six projections current, two one group behind. Projection debt alone does not explain historical admission backlog. Record original raw archives and native identity unchanged; this readback does not independently reauthenticate every cohort source membership, which is from original reported cohort counts. Exact script and full raw derived report in evidence/continuation-four-transfer-61aa862/g11-raw-drain.tar.xz SHA256 1ea87baa269bd83f8dae1a4a9eaacf8b5d43bdbbe26c1f121b0c6d1d8761cfc4 Git 1bc1df040c1e1edf027772fde1f49b4d80ff6e5d (4776 bytes); raw report SHA256 c0191c65e9f1e08094cd53cebfef464dac676e71dd866574e7866e7ba374a7a3 Git edaf1e3921eff8fec074705beb7eb2e40f1f4cfe. Reproduce python3 -B g11-drain.py <retained zip> and python3 -B g11-raw-drain.py <retained zip>. Full G11 derived cohort report SHA256 ee78c7601e11170fedee1b277451ff19b8824e5532486abb53415dd3d36cf2dd.

Original historical candidate957f9265eea609ed31e85db90c40c09966a9161e source trace: r2_ci_prepared_scheduler.h 3c24d62fbc5dfbcaecea9f72106b2d0e3c04f165 lines187–255 outer projection preflight then feed/recent/extended/gap/intent and recurrent; r2_ci_prepared_recurrent.h 19f5e3b004dab33173d843645e2eae91976886e8 lines120–306 maintenance checks projection before every unit, breaks on new group, recurrent projection preflight and historical source visit; r2_ci_recurrent.h fdc0e5730434261fec96b3b9243afad95a61c351 line217 cooperative maintenance budget. This explains architectural opportunity costs, not proven measured causal latency. Need original paired V40 measurements with actual native admission and consolidation path profiling and safe fairness; no frozen comparator modification or artificial matching. G11 original recall12/12 failed baseline and 32 drain failures remain. No change in formal gates: historical55/55,28/28 plus E052,40/42 individual,36/42 matched,9/11 formal. G08-A3/A4/A5 and G11-A3/A6/A7 open, G12 deferred.

Next: verify live ref, permanent document hashes; reconcile run51418550843/job158880838779 exact61aa862 artifacts first. If still active, do independent deferred four-file second assessment pass throughput from original17695059335 (52+40, no synthesis) using exact source and retained native, and actual G11 historical-admission owner/maintenance bottleneck trace on disposable copies. Complete actual four-file downstream recall/feedback/disputed follow-up using original driver, distinguish detached from original timed tests; don't repeat already verified scoped transfer needlessly. No source changes or promotion this turn, no main merge/deployment/live machine/topology choice/frozen comparator changes. Full mandatory reread not completed; targeted current runbook/source/evidence read, all preceding records preserved. No active promoted error assigned or resolved; preserve prior ledger. Replace return handoff again each working turn.


## 2026-12-23 — original 61aa862 full-review reconciliation; detached deferred end-to-end and foreground feedback; measured admission/assessment cost

Pre-checkpoint HEAD 3b6de463343931d9148ee12624f3c06fe0099b08. Promoted 34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 unchanged. No source modification, promotion, main merge, deployment, live machine, topology choice or frozen comparator change.

Original full-review run51418550843 job158880838779 workflow2bf9845f0a743f0f12fa2a61809b6452c481644f completed failure at20:19:12Z. All four actual strict compile exits0; original matrix exit1. Matrix17704170463 9173205 bytes SHA256 53e1f6c06e4fdd095db3af5d10ddf7d8f254354ecd02bb6b67616caad233e962 Git af01d28e0366e44ecae88666d233aa00f3ccf7d3 inner37443cd8573968fe51c7f0ebc3f9c26ade1b767b1a0b103a43e5a5d1ef75f588. Compile17704130530 713 bytes SHA256 c17eb5c603bbb72c25353b1b68a74d61ffe495bf750a9fb2a49a55a12b67ac0f Git03bcc8151576afdfeb0d78979998ca78bebea8c8 inner3082deefb7a4fa328a0e70db4cc6c46dd1868ac0d31aa6874ca61c1e03b549de. Exact archives independently authenticated, pinned reader6510940cd7f79598139cc06935851252a42c3c07 exit0 reproduces failure, not acceptance. Readback SHA256 7cc7bb575583b79c91390fcbce515c5f8c1719701de071b005f2e5b23a2ce42f Git cb665794da670840544f49d9984672bf0bbe0b89. Retention workflow352ce0196ddc8682aab250af6134853548f57b46 blob56da8bcd60f8f9df2c39fbae0344a3763ebb4f25 run51429459101 completed; retention commit 9541ebab0d8990a89d0e417b82e86e9d5b880567. Exact raw and readback directory imported intact below. Local independent original readback 23 integrity/FK checks passed; Python verifier closure verified against recursive source trees. Three and one-file both actual53 assessments,27 synthesis, state2/result1/53 fresh sources and original feedback/disputed follow-up. Four-file actual53 assessments,24/27 synthesis, version78/stage77/state1, no audit/manifest/decision/result, projection7595/7595/7595 current digest643dd294b57852d767f0fcd16ccb713c8928e449f483eb0bf34281161958978b, both original cohorts34/34 ACK, feed184/4185,25 pending. Earlier afc run reached sealed manifest verify22/80; this original 61aa862 run stopped earlier and did not exercise terminal optimization. No causal regression or host speedup claim. Original review offer time ranges seconds three29.8328–405.2513 median8.0411; four72.7709–673.1193 median10.4553; one47.2567–437.8921 median6.0912. Synthesis three412.2012–563.0024 median5.6291; four683.3555–915.3138 median10.0728; one443.8761–596.3512 median5.8611. Adoption offers three669.6238 one759.2892, four absent. Native events4232/4230/4232; transcript requests263/248/263. No unchanged rerun.

Detached four-file original deferred archive17695059335, stopped v95 with52 prior assessments and40/53 second-pass, one deferral/retry. Original tests/cognitive_matched_reasoning_runtime.c blob31fce8ba7ad6b730f5b52117229e8d4544dfdbdc, actual selection/accept and native owner, original scripted response. Ordinary completed missing13 events59–71 v95->108 (80 reads per assessment), preserved prior52; second53/53, total105. Sanitizer first8 byte-identical, combined command interrupted during49 at48/v103; original direct selection refused pending projection. Source head9892 with ack/applied9890. Normal projection owner two progress units then idle recovered without thread version change. Remaining5 executed, same semantic request/decision and exact key/revision/digest; retained observations differ 0 or+1, not normalized. Both complete27 synthesis v135, ordinary combined command interrupted after7 then resumed. Initial closure had two older unused one-file headers; corrected scheduler e55baee763d769615171c1dd8243c56e9888db9a and manifest406d1e56974dcb08d84c08a7ccb81af31c4c1abe using exact Git diffs. Private exact-source compiler closure149 dependencies checked against recursive source tree (10 changed dependencies). Rebuilt driver/profile; first assessment and profiling totals identical. Earlier ordinary/sanitizer four-only operations and first synthesis pages used unused older single-file headers; later sanitizer pages6–27 and both manifests/adoption/transfer/recall use corrected exact closure. Not an entire checkout or integrated host test. Both explicit adoption v135->136 receipt135, same manifest c4a270d546e03a51233af88eae7c56d690e57e76ccc8ca94e30efeac16adc968; ordinary seal2666ac1f247b7229c3593a317f0fa8a7429dc69ad0eea2175e2f097ad5ca7e4d, sanitizer seal231820f49c7880000f6a43e0b4c54bf3ec88a277bd4a776d7c917b7a036c3ed4 due retained observation counters. No automatic decision. Receipt135 transfer fixture changes only expected receipt from prior four-transfer.c. Both partial40 calls/39 frames, foreground yield no mutation; reopen122 stage calls independently verifies80; freshness80 calls,106 native reads,53 sources; final203rd call commit refusal recovery6 leaves one result and workspace state1; restart ACK one call zero native reads state2; replay APPLIED3 zero writes. Transfer corresponding logs identical. Original driver recall cue45 returns all53 roots,3/3 fresh checks, anchor19,result1,4 reads, byte-identical. This is detached completion across original stopped state, not original timed acceptance.

Separate prior full-review detached result forks: original driver recall cue45 53 roots,3/3 freshness; revised endpoint19 removes prior interpretation (cue45 nonendpoint used after initial changed-cue19 fixture assertion),0 historical roots,2/3 fresh, no anchor, reconsider state2. Separate append scripted event4273 and actual driver 8-stage feedback sequence: recall, null formation offer36 prior19, pending, explicit contradictory classification v82->83 receipt82, denied ACK, committed disputed recall before ACK, replay zero native reads, disputed state3 no prior text/anchor. Eight ordinary/sanitizer corresponding logs byte identical. Independent readback preserves all earlier4272 native event and conversation rows, prior assessments/synthesis/manifests/frames/decision/proof/delivery-source rows; candidate evidence51->52; new receipt(82,83,2,4273,-1). Disposable fixture correction and append only, not live native mutations or actual deployed model behavior.

Assessment profile on identical initial deferred cut: 89548 SQL statements,9446040 VM steps (input8184321/save1261719). Physical schema and trigger-order authentication3627789 VM (38.40%); knowledge input physical606 calls1590144 VM, trigger-order606 calls767802 VM; episodic physical786 calls670458 VM. Revision checks also repeat. Exact closure rebuild matches totals. Current candidate historical-admission probe on separate new original full stopped cut (NOT frozen G11 comparison): original scheduler init/source feed attach at184/4185; foreground yield zero reads; three actual source_history visits cursor184->187 jobs236–238,3 native reads each; maintenance2 attempts/1 claim/1 ACK, thread v78 unchanged. 5348 SQL statements587884 VM across feed+history+maintenance, physical schema+trigger-order495392 (84.27%). Measured local instrumented history visits70.922/72.242/88.523ms only, not host latency. Trace r2_ci_prepared_role.h catalog hash, r2_ci_prepared_cut.h current_proof_tx, prepared selection and read owner; repeated authentication concrete cost center, not permission to skip checks across transaction/native callback or claim root cause for full host. Initial admission profiling fixture strict indentation compile error fixed; no production defect. Independent 81 integrity/FK checks nine disposable workspaces plus23 original. Full local evidence /mnt/data/r2phaseg/continuation-3b6-full-evidence.tar.xz SHA256 e882b269915f7cdd86e184bdf39479257d138b83ef141085faba539c47f6c2cc Git2321104f9934ef2f700d471a58b751b0b89e2fcd contains exact logs/scripts/source receipts/profile traces/readback. Local compact small archive SHA256 0c9d6af76938f42adb1df374f2b2a5c421fea6f2cb992617d4430766e5c45702 Git8053e3fbe3e472490f8c282e6917ba184e304593. Local derived archives not imported byte-for-byte into Git this checkpoint; original raw archives and pinned readback imported, detailed record retained here.

Acceptance unchanged historical source55/55, repairs28/28 plus E052, individual40/42, matched36/42, formal9/11=81.82%. G08-A3/A4/A5 and G11-A3/A6/A7 remain; G12 deferred. Original G11 baseline recall and32 drain failures remain. No new original timed credit. Full mandatory reread incomplete; targeted current handoff/source/evidence reviewed, permanent docs unchanged. Next: complete mandatory reading; trace preterminal selection/synthesis and native admission shared role-auth cost. Investigate transaction-local proof reuse with exact ownership and invalidation witnesses, no cache across native/model/transaction boundary. Compare exact same-cut real owner ordinary/leak sanitizer and fault/restart evidence before isolated code promotion or fresh original timed test. Original candidate run finished, no active acceptance experiment; do not repeat unchanged original failure. Preserve all prior raw evidence, historical baseline and controls; original deferred and G11 drain/recall still require qualifying evidence. Replace complete handoff every turn.


## 2026-12-23 — same-cut catalog authentication optimization diagnostic

Pre-checkpoint development 972087ab70795aa70042705b42b66a2a9e4a19b6; promoted34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 unchanged. Original run51418550843 remains completed failure (four-file stopped before terminal at24/27 synthesis); no new original timed matrix, no new formal credit. Acceptance relies on original workbook obligations, actual source, durable operation results and applicable measured execution; GitHub job status is not acceptance authority.

Local diagnostic prototype uses prior exact relevant 61aa862 source closure. Six control header hashes independently matched remote recursive tree. Final prototype patch exact compressed file evidence/continuation-972087ab/catalog-auth-prototype.diff.xz Git428af10fc2cc61f26e0df5fdb1f92928cbf80ffe SHA256 a24b5ebd61f130ef857eb8c0e8ee26bb9899b9624ee5599066ab66b7a44996a6. Decompress and apply with patch -p1 in disposable exact61aa862 checkout; verify new hashes: cut 9e44ab3c8a6dcb594556d97549089add2ea1f19f; delivery549aa4fc40ed06dd7011a1f43d6c918de76610c9; group1eb8be75b63682c8cc20fb4a927e6f90b0d7abbc; open138429d45b84b94d91cb6f483c1bec414121d4a2; role2e179dcdc5baefb28ed33098b6a4f1d7b8ffeda1; source dffc2ed9a9374bef28a1d2200b04212827dbe1d8. Existing public role authentication remains. First change factors internal already-authenticated group span reader, called only within same owned snapshot after role validation without crossing native/model calls or transaction release; preserves group event/digest/boundary checks. Second change combines physical schema traversal and trigger-order hash, retaining existing byte encoding, role/guard checks, reserved-name rules and original two-query fallback. Bounded 256 trigger records, 128-byte table/name fields, ASCII table names, sort by table and rowid; unusual names/oversize fall back. No persistent proof cache, no new catalog format. Initial combined prototype omitted terminating NUL in split hash domain tag; opener correctly rejected. Corrected and reran from fresh copies. Initial local strict test compile needed GNU feature macro on tests lacking their own definition, corrected. Neither constitutes a promoted source defect. Custom collation probe one synthetic case only; no universal claim.

Original deferred17695059335 stopped four-file assessment event59/v95->96, original full17704170463 admission stopped feed184/4185; same source owner fixtures as prior checkpoint, fresh copies per execution. Measured exact statement/VM/catalog-VM counts: assessment control 89548/9446040/3627789 ordinary and leak-san; group-only 88948/9390480/3578029 ordinary; combined87474/9108348/3295897 ordinary and leak-san. Admission control5348/587884/495392 ordinary and leak-san; group-only5213/575383/484196 ordinary; combined4994/537728/446541 ordinary and leak-san. Combined reductions3.57% and8.53% total SQLite VM steps; not wall-clock or integrated host improvement; C sort/allocation overhead not represented by VM count. Five assessment receipts byte-identical SHA256 2196e31f9d111c46e5d7241108408d8498d3567fa16201ee523e56c28d846d7b. Admission all five cursor184->187, jobs236-238, three native reads per visit, foreground yield preserved, maintenance attempted2/claimed1/ACK1, same durable thread78. All 90 copied databases (ten workspaces times nine) passed integrity_check and foreign_key_check. All schema/table row hashes match within each fixture except newly generated job211 claim-owner identity tied to each copied directory lock (actual r2_ci_scheduler_lock_identity hashes boot/device/inode, not random per call). Original210 claim records identical and each new row job211 attempt1 state5 episode211 verified; five distinct nonzero 16-byte identities separately retained with raw table digests. No normalized-away discrepancy. Seven actual prepared-owner runtime suites 317/317 ordinary and317/317 ASan/UBSan leak enabled: role31 group23 cut35 delivery68 source58 apply32 evidence70. Additional nine catalog cases each build: UTF8/UTF16LE/UTF16BE and reordered triggers, nonASCII table/257 triggers/oversized name fallback, exact legacy digest comparison. First hash refusal and corrected tests retained. Diagnostic only, no production source changed/promotion/main merge/deploy/live machine/topology decision/frozen comparator alteration.

Complete local derived execution archive catalog-auth-972087ab-evidence.tar.xz SHA256493d13f3f12f1b118d307d8d4eeb6f6ac7eb0cce72927e0f4eac79f694999d2b includes full SQL profiles, exact patch, patch generators, receipts, fixtures, independent raw table hashes, rejection logs and test results. Exact compressed patch retained in Git; full local derived archive not imported byte-for-byte. Prior raw original archives preserved. Historical55/55 source,28/28 repairs plus E052,40/42 individual,36/42 matched,9/11 formal81.82%; remaining G08-A3/A4/A5 and G11-A3/A6/A7, G12 deferred. No new promoted error assigned or closed. Full mandatory reread not completed; retain prototype as diagnostic evidence only. Next: finish mandatory reading, audit every internal already-authenticated span call for owner/reentrancy/write/release invariants, check bounded sort/fallback and failure paths, then more substantial preterminal and admission redundancy trace (role-auth remains high), verify actual production-owner behavior with original constraints before candidate adoption or new original timed experiment. Do not rerun unchanged failed original workloads or alter comparator. Replace handoff every working turn.


## 2026-12-23 — guarded role proof reuse extension and latest original stopped-cut terminal completion

Pre-checkpoint development HEAD 5100daa6edc8899819ef849060dacc53ff892e9d. Promoted34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 unchanged. No active original timed experiment. Original run51418550843 failure and raw archives preserved. No source promotion, deployment, main merge, live machine, topology choice, frozen comparator edit or acceptance relaxation. Formal acceptance uses actual original workbook obligations and evidence, not GitHub status.

Inspected all existing six direct internal authenticated group-span continuation call sites in prior prototype: source tail called from freshly role-authenticated source cursor, same-cut sampled delivery and current proof; delivery state after source/target cursor validation; read-only delivery after same-transaction role snapshot; ACK retained next-group reader after exact cursor update and renewed role snapshot; open pending prefix after delivery state, FK and optional read-only history checks; source staging after callback and metadata writes and renewed full role identity. Public span wrapper still authenticates role. All same transaction; no new cross-transaction or native/model proof cache. Bounded ASCII trigger list one-scan/fallback and exact digest encoding remain prior tested prototype, no further catalog format change. Prior custom collation probe scoped, not exhaustive. Read current guard and auxiliary binding, selection, concept feedback, source snapshot/gap and turn enqueue owners. Current-cut checks reauthenticate at independent transaction boundaries.

Expanded local diagnostic adds eight headers to six-header prototype (14 total). New exact patch evidence/continuation-5100daa6/scope-extension.diff.xz Git19329418b7c5d28da37c756597ab968c2c4aa8ae SHA256 822a8c273c1f1f83ca5ee57ff5383f4381003704a2070c7b9a81e672413539f0 (3444 bytes), applies AFTER previous catalog-auth-prototype.diff.xz blob428af10fc2cc61f26e0df5fdb1f92928cbf80ffe to exact isolated61aa862 checkout. Both incremental patches and full combined patch reconstructed exact 14 final header hashes locally. All14 original hashes independently matched remote recursive exact source tree. Combined patch SHA256 7bd4bab5241264a4d093e65e60b913a9da76d1b2f6d5e2965412b28466044cfd Git fd539fed5b7709be472e374bce1d01a7b3e12b73 in full local archive. Final hashes:
aux_binding938d73f52d10b8aaaf7d3d3a86535165e2b71d31; concept_refreshf5326ed7ea24ef3526ac42092a4bd524a9cc7687; concept_selection3d65d5cfcdaa420d306b572cd3b760b453ffcdc5; cut9e44ab3c8a6dcb594556d97549089add2ea1f19f; delivery549aa4fc40ed06dd7011a1f43d6c918de76610c9; extended_build7457f2fc89401405bd1b465dc334588e55c83215; group1eb8be75b63682c8cc20fb4a927e6f90b0d7abbc; open138429d45b84b94d91cb6f483c1bec414121d4a2; read089fe9c49c6ef58db63675f68e5b9c37d15b184e; reasoning_work5cc30b539fabc2a62ce546d7b3db3dfb27ddabe5; role2e179dcdc5baefb28ed33098b6a4f1d7b8ffeda1; sourcedffc2ed9a9374bef28a1d2200b04212827dbe1d8; source_lane5261277df3c8341f36c3924e364028f85c112281; turn_admission49ca0a6614aaefa6f27b84332956b03e82c4fae4.

Scoped binding extension: r2_ci_prepared_episodic_read_bound is source-side counterpart of existing guarded knowledge witness, checks exact source connection and both owned transaction states/total_changes through original witness predicate. Source snapshot/gap and concept feedback use scoped reader only after complete current-cut authentication and installed read guards; retain aux source shape, queue binding, exact scan, dependency and receipt reads. Selection start uses existing knowledge-read witness only after role proof and source/index/work guards; legacy borrowed selection_begin_tx retains full role predicate. Rechecks witness before guard release and full independent current proof at end. Additional four owners selection begin, reasoning work, extended build, turn enqueue use original full current-proof first followed by exact auxiliary source shape, no mutation/callback/transaction release between; generic aux_source_tx remains full identity+shape; original final role/current cut check unchanged. For first three this reorders source shape check after beginning knowledge snapshot; failure still rolls back both. No new source format/semantic policy or weakened independent before/after checks. Trusted callback contracts remain existing; no universal hostile C callback claim.

Measured from original retained deferred17695059335 v95/event59 and full17704170463 feed184/4185. Original control assessment statements89548 VM9446040 catalog3627789; prior six-header87474/9108348/3295897; scoped extension87414/9086328/3274489; final87386/9083720/3272171. Original admission5348/587884/495392; prior4994/537728/446541; scoped4882/527296/437269; final4840/523384/433792. Final ordinary and leak-enabled sanitizer exact profile counts same. Reductions versus original controls3.84% and10.97% total SQLite VM steps, not overall latency, no new original matrix. All assessment receipts match original byte-for-byte; admission same cursor184->187/jobs236–238/3 reads per visit, foreground yield no native reads, maintenance2 attempted/1 claim/1 ACK; thread78 unchanged. 90 database comparisons includes18 prior controls and72 newly executed profile DBs; separately18 new terminal DBs, total108 checked, 90 new, integrity/FK both pass. All profile rows/schema match except separately retained exact new job211 claim-owner directory identity; original210 owner rows preserved and job211 attempt1/state5/episode211 verified. Raw hashes retained, no normalize-away discrepancy. Scoped extension seven original owner suites ordinary408/408 and sanitizer408/408: aux66, admission58, feed76, reasoning basis62, reasoning visit58, open30, source58. Final four affected suites recompiled and reran ordinary254/254 and sanitizer254/254: admission58/feed76/basis62/visit58; final extended-build and reasoning full suite binaries compile strict ordinary/san, full standalone suite not executed. Helper seed/aux/lane binaries for these final harnesses are earlier scoped build; actual final binaries for owner under test. Strict GCC -std=c11 -Wall -Wextra -Werror, -D_GNU_SOURCE only where fixture lacks definition; ASan/UBSan -fno-omit-frame-pointer -no-pie ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Not a full checkout reauthentication, local source from previously pinned closure and 14 changed-header pins refreshed.

Latest original four-file failure stopped v78,53 assessments24 synthesis. On two fresh exact archived stopped copies actual original matched reasoning driver with profiling and final diagnostic code completed synthesis25/26/27, v78->81, each72 native reads, exact ordinary/san matching JSON; actual build owner v81 unchanged, zero native reads, explicit adoption v81->82 80 native reads, manifest30d44e7eaa5dae64e8d389739e5cceded2d7f5f2c57cf64cc9c642ed8ca96b60 seal a481c7967a5a97fc102fa5c2a77b39a90b5b5be935ba4d795a48a92daf841459 exact both. Original four-transfer.c fixture, receipt81: partial40 calls39 frames yield unchanged; restart122 stage calls80 verified; freshness80 calls106 native reads53 sources; commit refusal203rd call status6 one result one proof workspace state1; separate restart one call ACK zero native rereads state2; exact replay APPLIED3 zero writes. Cue45 original recall output matched both: 53 roots,3/3 fresh,anchor19,result1,4 reads. All terminal schema and row hashes identical ordinary/san, original53 assessment rows and original24 synthesis pages unchanged, reasoning rows77->81/source rows183->189 preserve original. Native DB rows unchanged. This is detached continuation of latest stopped run, not a qualifying original 900-second integrated-host result. Original feedback/disputed path verified previous checkpoint; not repeated for this exact expanded prototype.

Fixture errors preserved: initial assessment copy was already v136 instead of v95, refused; corrected fresh original archive. Initial strict compile duplicate GNU macro, corrected flags. First seed-builder binary was non-prepared formation, refused; rebuilt correct original prepared formation seed binary. Two batch sanitizer suite commands timed out, interrupted logs kept and full affected suites rerun in fresh fixture; extended assessment sanitizer command interrupted, discarded partial workspace and repeated clean. Recall shell script hardcoded cue1; original driver refused in both, corrected invocation cue45 on both same continued workspaces (no claim zero observation writes from wrong cue), full final native row equality. Readback script namespace mistake corrected. No promoted defect shown by these fixture errors. No source changes to promoted revision.

Complete local evidence /mnt/data/r2phaseg/catalog-auth-5100-expanded-evidence.tar.xz SHA2565024ae863d3c7942d5c0fd63dac481fc6bc0b1bc07c5873fa48bbdf704164dad Git569d45ff24d2312e245827aa6a9d6e9c7a0d8893 includes exact incremental/combined diff, generators, profile traces, logs, terminal receipts, readback and hash pins. Full derived archive not imported byte-for-byte; exact incremental patch imported and verified. Final profile readback SHA256b52673fb7b04b19eca53839aa76dd390a70888d5b1042d302e3370b25dbeac4b; terminal readback b4cfbddb6d9fca2e95ee0dd1884588621ecdea66df40096c10aac6cbe46a94dc.

Formal acceptance unchanged9/11 (81.82%), historical source55/55 repairs28/28 plus E052 individual40/42 matched36/42. Actual guide and ledger original G08-A3/A4 require seven scenarios three layouts two builds and matched timed result use; A5/G11-A6 paired pinned real-model replay/quality; G11-A3/A7 controlled full cross-revision measurements and variance/receipts. No new original evidence qualifying. G12 deferred. Full mandatory reread remains incomplete; inspected relevant guide/ledger and current source paths. No active promoted error assigned. Next first: finish required reading, review exact combined patch and compare uninstrumented same-cut elapsed work including C sort cost (VM reductions not wall-clock); verify remaining final exact-owner suites, particularly final full 53-root/reasoning ACK paths, and use original matched workload only after independently verifying isolated source and deciding actual measured improvement justifies it. No unchanged rerun, no GitHub-status acceptance, preserve frozen comparator and original controls. Replace return handoff every working turn.


## 2026-12-23 — uninstrumented exact-source comparison: retain both diagnostics, no promotion

Pre-checkpoint HEAD 832b169317d90369c4cd8ed9ea276cc277798ef0. Promoted34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 unchanged. No original acceptance run launched; original51418550843 failure remains, not replaced. No production source modification or promotion/main merge/deployment/live machine/topology choice/frozen comparator modification. Formal acceptance not based on GitHub status.

Exact source package retrieved independently: evidence branch workflow commit b1a2e58964c367071818ee3105fe79759c42a79d blob b2641a5af939893112ae66bff99721a1308b2c9e run51461844783 job159028893969, artifact17717950522 (2161694 bytes SHA256 b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3). This job only archived pinned sources and reading, did not execute R2 or acceptance. Local ZIP digest and CRC verified. All651 archived source/test/tool files matched archived Git blobs. Reconstructed full recursive Git tree independently from complete ls-tree listing, exact e1b00fbd831fa2f92c57aed1ff52685b073a49a8 matches isolated61aa862. Required reading archive pins match branch, including all six permanent documents. Applied exact previous combined 14-header patch and checked all final hashes. Separate proof-only13-header variant restores unchanged original role header572801b42acb9395d0fe5dffcb1b52c5e17b0c2f, all other13 headers identical to expanded prototype. Local proof-only.diff SHA2560fc536092095a8de6ab7b23625598d771b288e9c003ba002e6998db011df5e45 Git3af2f0c1ab25e53dd7884dd38be563583a222f02. Neither is promoted nor proven faster overall.

Actual uninstrumented ordinary measurements using GCC14.2.0 -std=c11 -Wall -Wextra -Werror -O2 -lsqlite3 -lcrypto -ljson-c; Python SQLite3.46.1; exact original cognitive_matched_reasoning_runtime.c, and admission fixture from previous profile with sqlite3_trace_v2 removed only, no change in semantic test conditions. Fresh archived DB workspace copies for each invocation: deferred17695059335 v95,event59; full17704170463 feed184/4185. Alternating control/candidate order, no explicit cold cache protocol, no CPU isolation, no real model/host timing claim. Process elapsed includes startup/open/close. Per pair ratio computed from paired elapsed and child CPU sums, not ratio of independent medians. 39 completed receipts: full14-header optimized 5 complete assessment pairs plus one unpaired completed optimized repeat6; control repeat6 killed by combined command limit, no receipt, excluded from paired inference. Full14 admission6 pairs; proof-only assessment4 pairs, admission4 pairs. All19 assessment receipts SHA2562196e31f9d111c46e5d7241108408d8498d3567fa16201ee523e56c28d846d7b, v95->96 root59 80 reads. All20 admission runs same feed attached1 184->187/jobs236–238/3 reads per visit; maintenance2 attempts1 claim1 ACK; no projection wait, original thread78. 351 DB integrity and FK checks each across39x9 roles, independent readback schema/table row hashes equivalent within each fixture except exact separately preserved new owner identity. Original210 claim rows unchanged, new job211/attempt1/state5/episode211 same, 20 distinct nonzero16-byte directory-derived owner IDs, raw table hashes preserved. All completed subprocess exit0 with empty stderr.

Timing summary (paired median candidate/control; negative is faster, positive slower):
- Expanded assessment n5: elapsed ratio0.8427800621 (−15.72%), CPU0.8174643867; faster3/5. Independent medians control2.638029233s candidate2.167128675s.
- Expanded admission n6: elapsed1.0543457469 (+5.43%), CPU1.0378891090; faster2/6. Independent medians0.6884318085s vs0.5967296655s, opposite direction from paired median; explicitly no cherry-picking.
- Proof-only assessment n4: elapsed1.0829011947 (+8.29%), CPU1.0605855545; faster1/4. Independent medians3.231592214s vs3.5733827145s.
- Proof-only admission n4: elapsed0.7961062110 (−20.39%), CPU0.8128955794; faster3/4. Independent medians0.677182631s vs0.5445722945s.
Different variants favor different owners and sample variance is large; do not infer integrated host speedup or select storage topology. Prior VM reductions remain exact but are not elapsed time.

In-process catalog microbench same actual original four-file role DBs within read-only pinned BEGIN, alternated 16 blocks per algorithm of64 hash calls per role (2048 total hash calls per role plus initial reference, 4096 measured overall). Every digest matched legacy. Median thread CPU us/hash episodic two-scan89.0903 one-scan84.7614 (one faster6/16 paired blocks), knowledge276.7665 vs306.6776 (one faster7/16). Wall medians89.1852 vs84.8652 and276.7149 vs306.6352. Combined new sort/allocation is not automatically better; knowledge median CPU higher despite VM improvement; no causal attribution to a particular instruction without profiling. Keep both diagnostics and prior exact patches, no promotion on these mixed samples.

Recompiled exact final expanded standalone cognitive_extended_semantic_runtime seed-builder, cognitive_prepared_extended_build_runtime and cognitive_prepared_reasoning_runtime strict ordinary. Pending-ownership isolated case passed exit0; original seed6 completed and original reasoning exercise stale=True passed1/1 DELETE and1/1 WAL, rerun once to retain logs. Mode5 original seed preparation command timed out before complete (partial disposable seed, no credit); full original standalone 53-root reasoning and build suites not completed, sanitizer versions not executed this turn. Initial combined optimized-driver compile timed out at short local limit; independent strict ordinary compiles then passed. No new production bug proven. Repeated command limit interruptions explicitly excluded.

Compact exact evidence evidence/continuation-832b1693/catalog-timing-compact.json.xz Gitc3ff09a28644fd5983417a0169f39819eb441728 SHA256a11041f2c5207d0788c7d01362ceddd35b073c8ee7a5f91f16c77e4e527de303 (3392 bytes) includes all39 raw measurement receipt values, per-block catalog timings, scope and fault counts. Full local /mnt/data/r2phaseg/catalog-timing-832b1693-evidence.tar.xz SHA256a058123fdd3852b29750d08f55e7c06305257695eb02512014fae873137673d0 Git78ab76aac45b8b0a5978caf994825487668a3c5c includes source pin listing, comparison/readback scripts, all actual stdout/stderr/receipts, exact patch, original and proof-only sources as diffs, full row hashes, incomplete seed log, standalone fault logs. Raw readback SHA2564d8c88e195de44eaffee6eced1a55231ea523bd6daf2977b983fc0301a40e0ef. Full archive not imported byte-for-byte into Git. Full mandatory reading still incomplete; archived actual complete documents and read READ_FIRST beginning, full continuation guide and relevant source/ledger passages, not claim complete reread.

Acceptance unchanged historical source55/55 repairs28/28 plus E052 individual40/42 matched36/42 formal9/11=81.82%; G08-A3/A4/A5 and G11-A3/A6/A7 remain, G12 deferred. No active original run. Next operation: do not promote either timing prototype solely on VM counts or mixed elapsed samples, do not repeat unchanged original failed matrix. Prior guide says target actual remaining requirements, not expanding audits; identify larger scheduler/admission cost and actual owner path using original stopped cut and measured lane work, consider narrower per-owner proof reuse only with justified evidence. Read current execution trace/source obligations and all original required material. Finish remaining standalone original 53-root build/reasoning cases from exact source if useful; preserve actual incomplete runs. Original paired real inference missing; strict frozen comparison failures preserved. Maintain actual source/manual obligations and original acceptance distinction. No topology selection or live host, no frozen comparator modifications. Replace complete return handoff every working turn.


## 2026-12-23 — whole scheduler diagnostic and rejected catalog witness optimization

Pre-checkpoint development HEAD 18e79e463c148ce44209e2e5fdfd8544ff1abd99; promoted34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 unchanged. No original acceptance run active or launched; original51418550843 failure remains. No source promotion, main merge, live R2 operation, deployment, topology choice, frozen comparator edit or relaxed criteria. GitHub status does not qualify acceptance.

Reauthenticated all651 packaged control source/test/tool files against exact archived Git tree listing (source61aa862, tree e1b00fbd831fa2f92c57aed1ff52685b073a49a8, artifact17717950522). Actual scheduler owner probe in scheduler-probe.c derives from prior admission-uninstrumented.c, invokes original r2_ci_prepared_scheduler_init_locked and r2_ci_prepared_scheduler_step_mode with original quota16/16/8/8/8, feed interval30, limit2, host_interleave1, pair_maintenance1 and fixed diagnostic wall1798041600. Holds original native directory lock, read-only native DB, actual owner detail and discovery readers assert clean derived transactions. Starting fresh copies of original four-file full-review17704170463 stopped v78, feed184/4185, projection7595 current. Runs96 actual scheduler dispatches plus6 injected foreground-yield refusals (every16 units), no sleep or optional model calls, no host-level burst issuance simulation; not integrated host schedule, clock or timed acceptance. Foreground checks no DB change counters or native reads; final thread78 unchanged. All13 completed scheduler traces identical every recorded semantic field (lane/status/native reads/feed cursor/projection head/ACK/claim/selected thread/refresh cursors), final feed191, ACK/head7660, 7 jobs211–217 claimed and ACKed, refresh12/34. Baseline lane counts: recurrent maintenance7, attention7, prospective7, historical7, knowledge7, cue refresh6, concept discovery6, concept-source12; projection14, feed1, recent7, intent15. Baseline SQL_PROFILE VM steps7235176, statements61935, main.sqlite_schema statement count6147 VM6391404 (88.34% of all measured VM); concept-source2506800 VM, maintenance1028219, historical991003. Diagnostic elapsed within measured calls1.648688712s, not full host timing. Native transcript of original failed host has background transport 0–1ms near its final commits, no clean final scheduler metrics in phase-1 log. Host policy r2_ci_scheduler_pause_ms (r2_ci_scheduler_runtime.h) keeps 20ms slice, 80ms minimum backlog pause and 1000ms full idle, elapsed*4 only below250ms, and host optional work precedes ordinary dispatch. These are real source and retained log observations, not proof of how much of original wall time each cost consumed.

Examined r2_ci_prepared_cut.h version sample, role snapshots, cut proof hits and release retention; r2_ci_prepared_open.h and read.h fresh reservations; source and delivery post-commit/rollback proof installation; scheduler/recurrent/selection/native admission paths. A local 2-header diagnostic catalog-witness proposed reuse of the physically authenticated catalog only if same handles, manifest and exact independent version stamp match; live application/user version, foreign keys, recursive triggers, attachments, temp schema, role/token/cursor checks remain. Independent catalog stamp is NOT advanced by release bookkeeping. Generic borrowed-transaction reuse is UNSOUND: actual same-connection uncommitted schema change with restored schema cookie left all four counters identical (changes0 external1 schema47 pager1); original full role rejects and control generic cut hit0, broad diagnostic erroneously hit1 (exit3). Rollback restored original DB. This was a deliberately rejected local prototype, not a defect in promoted or isolated61aa862 source. Preserve the refusal witness. No production error ledger item created.

Restricted four-header catalog-fresh diagnostic only calls reuse mode from open_state_proof_checked and read_current_mode, which acquire fresh transactions from clean autocommit/no statements, before any owner mutation/callback. Generic borrowed transaction APIs always fully hash even if old proof exists; all other callers unchanged. No new persistent catalog format; independent stamp must match every existing counter at pinned role row and again after full role/cursor checks. Generic schema-cookie-reset test now refuses, including WAL. Actual fresh-owner faults: committed same-handle schema change, committed external handle schema change with cookie reset, FK disabled, recursive triggers disabled, temporary schema and unexpected attached DB, each on both roles; read callback never invoked and open rejects until corrected. 12/12 ordinary control and 12/12 ordinary restricted, 12/12 leak-enabled restricted in DELETE and WAL, plus generic refusal in both journal modes. All fault workspaces restore exact original schema/table contents. These scoped tests do not establish universal correctness or authorize promoting fresh-owner witness; risk of violating existing independent catalog requirement warrants further review if ever revived.

96-unit full scheduler SQL_PROFILE baseline7235176 VM/6391404 catalog VM; rejected broad4681787/3815935; restricted5435480/4577028, 24.87% reduction total VM versus control. Broad and restricted semantic trace same; broad rejected on separate refusal. Restricted leak-enabled DELETE and WAL trace each completes96 with same semantic fields. Strict GCC -std=c11 -Wall -Wextra -Werror -O0; sanitizer additionally -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie, ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Combined -O2 compilation exceeded command timeout and streaming executor unavailable; uninstrumented paired comparison uses exact same -O0 on both, R2_NO_PROFILE=1 (trace disabled), fresh archive copies, alternate order, no CPU isolation or cold-cache conditioning; process elapsed includes opening/closing and independent post-step probe queries. Four pairs elapsed ratios candidate/control1.0267603691,1.2227800184,1.2711495093,0.9391760358; median1.1247701938 (+12.48% slower), CPU median1.1494020284 (+14.94%), faster1/4. Do NOT promote or claim speedup on VM reductions. Prior 14-header and proof-only variants remain mixed, not promoted. Stop pursuing broad catalog-cache optimizations without genuinely improved measured performance and exact original ownership obligations.

Independent readback 198/198 integrity and198/198 foreign-key checks across22 disposable workspaces (13 scheduler traces x9 roles and9 fault workspaces x9). All scheduler semantic trace fields match baseline and schema/table hashes match apart from expected separately retained directory-derived claim owner tokens for seven new claims per workspace; original210 claim records identical, all seven new jobs state5/attempt1/episode equal own job, 13 distinct directory owner identities verified. All fault workspace schema/table hashes match original. Additional original baseline9 checks not included in198. No hidden normalization of owner differences. Actual original source and native DB never altered. 
Compact exact evidence docs/cognitive-integration/evidence/continuation-18e79e46/scheduler-compact.json.xz Git676709b34ba74701c224f46c9c0bd549bd55ff2a SHA256 c3a6e059d20b96f2bdf3994be749348a7979fd252748cfdcde3553213da52a01,6608 bytes. Contains exact both patches as JSON strings, fault fixtures/logs and raw elapsed receipts. Broad patch SHA2561ae542122b7edaa30b2ec95820a2b56ed43cf84513ee076b7b91adfdb858b833 Git0e8e59d35ed715a9c18bac248563f42d8163b66a (rejected). Restricted patch SHA2561f22226b980c0e343025d3ca7f7c8a2becc9b7baa76dd0ec8c2a5f7e5f93a753 Gitcff0d171b196016c302a2571a50c2e77517364ed. Apply only to separate exact61aa862 copy; both independent, not incremental prior14-header patch. Restricted final header hashes cut e611100dfd687111e2b321308afadb0c23821e09, open08e8cf5c3d852a1da11fed53405989f07f9c78e4, readc8494a2a88240a70918ffcfc9c2f8f9952cc89dc, role13e19e9ac86e5284e84cdc9031a7c289399db8b7. Full local /mnt/data/r2phaseg/scheduler-18e79e46-evidence.tar.xz SHA2566b8bce4f7774c1e1a8969ba9c3e3d050ccc5419e3c2e12fd4bb2955cb7289b77 Gitafe0b7fc7158e65a25e152beca1cfc8295f85be2 (31124 bytes) includes all scripts, original scheduler traces, fault logs, paired raw receipts, row hash readback (SHA2565ef6e7aa0877befa0f0d78bb5a0d4a34e32757922fbe8656af7d80045c8a2439), both patches and compact data. Full local archive not byte-for-byte imported; compact exact blob retained. Reproduce scheduler-probe with manifest, native directory, workspace, queue, episodic, knowledge, native memory DB,96 in that order. Fault drivers with manifest/native/work/queue/episodic/knowledge. Use fresh disposable copies only. Full mandatory reading remains incomplete: read relevant current source, continuation guide and retained original log, no claim complete workbook reread.

Acceptance historical55/55, repairs28/28 plus E052, individual40/42, matched36/42, formal9/11=81.82%; G08-A3/A4/A5 and G11-A3/A6/A7 remain, G12 deferred. No new original timed credit, no production source change. Next: move away from catalog reuse trials to actual preterminal host optional source-refresh/inference/maintenance timing with original pinned driver and unchanged pacing and trace exact 34-key refresh/80-read collection across successive committed checkpoints. Prior local elapsed variants do not justify original rerun. If a larger concrete owner inefficiency or correctness defect is found, make isolated correction, verify actual original constraints and only then run qualifying original matrices. Independently finish original required reading and remaining paired real inference/quality obligations, preserve frozen failures. No topology selection, no relaxation, no fake percentages. Replace complete handoff each working turn.


## 2026-12-23 — successive checkpoint refresh/collection trace and mandatory reread

Entry development HEAD 06bfc6f880e8e5402f5f8fa4b6867ff9beeba0c7; promoted34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 unchanged. Completed fresh reread of permanent information book, continuation guide, READ_FIRST, all five original workbook volumes and current entire 667-line return handoff. Protected book blob26bf4de198326f798e39031d491e1e9ea0bde857 and original five volume pins 7be7ba0775765741f4b6a654bfcfd70096019dac,75ba44eb8d97a42c9c6821fe4a4b9e5250577ffb,897899a13820a8012fa1c6b23546998233d4d286,93b38367fbf560be009d9fdd7a4f710035fb75b9,746daac8d862f430dda78fdecdc81e8e2d24d60e unchanged. Cumulative long log/ledger/storage/error reread not completed end-to-end; do not claim otherwise. Read actual prepared host, scheduler, selection, reasoning input/save, source observation and collector paths. No original run launched, promotion, main merge, deployment, live R2 operation, topology choice, frozen comparator edit or criteria relaxation.

Recovered exact source package17717950522 ZIP SHA256 b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3; independently checked all651 source/test/tool Git hashes against pinned tree listing. Recovered original deferred-review17695059335 ZIP SHA256 2b9ec26c347fd17c738d17ee2313ba0060a3c331cac328412689c28870af37bc. Three independent fresh disposable copies of its four-file stopped workspace, starting thread1 v95. Original matched fixture tests/cognitive_matched_reasoning_runtime.c blob31fce8ba7ad6b730f5b52117229e8d4544dfdbdc, only measurement changes in diagnostic copies. Each configuration invokes actual selection begin, one-key step, input and accept, original assessment response, original clean transaction assertions, no fabricated database rows. Four consecutive process reopen/checkpoint commits per configuration: versions95->96->97->98->99, roots59,60,61,62. Each checkpoint 34 refresh keys (68 reads), collection3 slots (6 reads), acceptance6 reads; total80, all actual original fixture assertions passed. Ordinary fixture with phase timers, ordinary with additional precheck/observation/postcheck/native reader timing, ASan/UBSan leak-enabled phase timers. All12 resulting original semantic JSON receipts identical per checkpoint across modes. Independent schema and sorted table row hashes for all nine DB roles identical across three final workspaces, native five DB schema/table hashes unchanged from original and queue unchanged; 27 integrity and27 FK checks final plus9+9 original read-only check. Actual workspace assessment and checkpoint changes, episodic/knowledge projection/observation changes retained. No sanitizer error or leak report. These are detached original owner calls on copies, not end-to-end host timing or original timed workload acceptance.

Timing totals across four successive checkpoints in seconds: ordinary begin0.093255414 refresh6.716467537 collect0.882672118 accept1.045125986, refresh76.87% of measured owner time; split instrumented begin0.093454794 refresh7.004669795 collect0.841991415 accept0.942808784, refresh78.86%; leak-enabled begin0.169109118 refresh12.610798034 collect1.385624084 accept1.552103917, refresh80.23%. Split refresh precheck1.505672262, postcheck1.604105056, evidence observation3.880185941 (each 136 calls), all320 native callback invocations across entire split run only0.110184867s, including refresh, input and save. Thus native SQLite retrieval itself is small relative to derived observation publication and selection checks. Not proof of original host elapsed bottleneck or speedup; separate runs not paired controlled benchmark. Original r2_ci_prepared_selection_step does full current selection check before/after each key, final full proof at last key; concept step uses registry and revision observations through original source group/project/ACK/readback. Native callback runs only when derived handles idle. Original r2_ci_prepared_reasoning_input plan/collector/final plan and save re-read each actual chosen text. Do not delete these requirements or hold derived lock over native callback. Host optional formation/reasoning precedes ordinary slice; original pause policy includes optional elapsed, 20ms ordinary slice, 80ms minimum backlog pause, elapsed*4 below250ms else1000ms; no change permitted to original qualification. Next trace integrated host owner cadence and exact observation write/project/ACK subcost, including repeated no-change observations, before a narrower justified source fix. Do not generalize detached time to host or repeat rejected catalog witness.

Durable summary evidence docs/cognitive-integration/evidence/continuation-06bfc6f8/phase-trace-summary.json.xz blob72f74e161d78ad799b04e1f7b21fecc562d737de SHA256 dfd002349bcef75616f027244b1d71b4574a672de8190de013accc2edbd35029 (3444 bytes), exact diagnostic patches, readback script, per-checkpoint totals and original JSON receipt hashes. Local full archive /mnt/data/r2phaseg/phase-trace-full.tar.xz SHA25640c497d1f58f9487f2ab956c7486ffbc25711afbe59e094242d396ab3eecf581 contains all12 original JSON receipts and raw timer logs and independent row hash readback SHA256116b1ae1416fcce2fa78b9e8a4345a1e1f17e3b860e3b5b43e8073e6b4c92251; full archive not byte-for-byte imported. Reproduce from pinned source and fresh original workspace: apply phase-trace.patch to a copy of original fixture to obtain phase-trace.c; apply phase-native.patch to phase-trace.c to obtain phase-split.c and apply phase-split.patch only to copied r2_ci_prepared_concept_selection.h. Strict GCC -std=c11 -Wall -Wextra -Werror -O0 -I<source> -I<source>/tests fixture.c -lsqlite3 -lcrypto -ljson-c; sanitizer adds -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie, ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Run four successive calls on same fresh disposable workspace: four 1 assess <absolute native memory DB> <split-projection.json> <native dir> <workspace DB> <queue DB> <episodic DB> <knowledge DB> 16 16 8 8 8. Use fresh copy per mode, assert original outputs and compare exact receipts and independent row hashes. Full archive locally retained, compact summary in Git. No production source change and no proven new active error; leave live error list unchanged.

Historical source55/55, historical repairs28/28 plus E052, individual40/42, matched36/42, formal9/11=81.82%, historical prerequisites49 executed/5 partial/1 blocked unchanged. G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. Frozen original G11 failures unchanged and no alternate comparator authorized. Original full51418550843 and deferred original failures preserved, no active acceptance workload. Continue actual original outstanding requirements, original owner boundaries and real inference/paired quality requirements. New diagnostic evidence is not new formal credit. Replace complete return handoff every working turn.


## December 23, 2026 — exact observation commits and host cadence / recent-delivery fence

Entry development HEAD af4becdffd321a62556854f68de7fe91118508e8; promoted34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 unchanged. Original source package and deferred fixture from preceding authenticated work retained in /mnt/data/r2phaseg. Permanent book and all five volume blob identities rechecked exactly, unchanged. Prior fresh book/workbook reread preserved; this turn targeted actual source paths and previous continuation, not new complete cumulative reread. No original acceptance run, no production source changes, no main merge/deploy/live machine/topology choice/frozen comparator modification.

Original four-file deferred stopped archive17695059335, fresh copies from v95 and exact61aa862 source. Read r2_ci_registry.h registry_prepare/apply, r2_ci_revision.h revision_prepare/apply, r2_ci_prepared_evidence.h observe/confirm, r2_ci_prepared_source.h stage/write, r2_ci_prepared_delivery.h publish/ACK, prepared recurrent/scheduler/host and actual fence helper. Registry and revision observation counters intentionally advance independently of unchanged content. Each observation group must durably publish and independently ACK before exposing payload; cannot skip or collapse these three commits or erase observation history to make timing pass. Native reads remain outside derived locks.

Two additional four-checkpoint detached ordinary instrumented runs v95->99 roots59–62, each80 native reads, all eight exact JSON receipts byte-identical to previous original trace. First instrumented160 observations over34 keys, all160 had prior revision, unchanged revision number and resolution; no semantic correction claimed. Time sums seconds: initial current cut0.117946355, native plan0.173971982, source write1.372852454, projection1.163749792, ACK0.684629996, final confirmation0.118342305. Further independent fresh detailed trace160 groups: source reserve0.081745, stage0.293876, preview0.197523, snapshot0.092590, commit0.536136, release0.008395; source write total1.216269. Project prepare0.666175, commit0.416015, release0.002390; total1.087932. ACK prepare0.279061, commit0.339477, release0.002249; total0.623817. Initial open0.100135, plan0.158815, final confirm0.098627. All160 source preview bounded flags=1, all160 projection owned hits=1, all160 ACK owned hits=1. Three commit calls sum1.291628s of this detailed3.285595s observation total (not direct fsync-only attribution). No widespread full canonical comparison fallback at these checkpoints; no evidence for weakening current authentication or eliminating native observations. Detached fixture uses synchronous FULL, instrumentation only; different runs are not paired performance comparisons. Both final nine-role row/schema hashes identical and original native unchanged.

New actual prepared host header harness (not full r2.c executable): compiles exact original tests/r2_ci_prepared_host_experiment.h on original61aa862; exact r2.c complete JSON parser, fit budget, extended-continuation and formation probe copied; same four-second original offline macro, context8192, actual native detail/discovery/bounds SQLite adapters, owner lock, scheduler init, feed attach and synchronous FULL. Stub only model transport (scripted support response when actual assessment offer; formation would return NULL, but no formation model attempts occurred), foreground-yield callback (every37th tick), logging clock and global native bindings; no real HTTP/model, live foreground writer, real sleep or full host startup. r2_layout_host_tick uses actual real monotonic per-call elapsed and actual wall time; harness advances virtual now by measured work plus actual returned pause, no actual sleep. Does not change source policy, original behavioral deadline or qualify timed matrix. Exact raw MODEL payloads/responses all12 independently checked with original review_choice(payload,1,18,defer=True). Original policy model responses match exactly, first two requests canonical JSON hashes identical across ordinary/san/fence/long runs. All12 actual checkpoint commits across four fresh host runs: ordinary v95->97, sanitizer v95->97, additional fence telemetry v95->97, long v95->101. No fixture SQL semantic mutation. Initial compile failed missing formation model header and owner reader redefinition; corrected harness include and macro alias; not production defect. GCC -std=c11 -Wall -Wextra -Werror -Wno-unused-function -O0 -I<source> -I<source>/tests host-cadence.c -lsqlite3 -lcrypto -ljson-c -lpthread; sanitizer adds -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Host fixture arguments manifest,native directory,workspace,queue,episodic,knowledge,native memory DB. Source driver path and diagnostic source/patches in reproducible compact evidence below.

Ordinary two commits217 ticks,457 owner steps,485 native reads,5 injected foreground refusals all zero reads/steps/checkpoint changes, virtual58.758s = measured work11.118 + returned pauses47.640; model offers27.429s/57.324s. Leak-enabled236 ticks,457 steps,485 reads,6 foreground refusals same guarantees, virtual90.856s =17.852+73.004; offers47.750/89.075. Both actual progress243, blocked0, formation preparation34/no model attempts, reasoning accepted2, recent35 offers, queue ACK252 and pending34 (original ACK217/pending35), native unchanged. No burst issued. Additional ordinary fence trace205 ticks,457 steps,485 reads,5 foreground refusals; virtual46.691s=8.655+38.036; recent scan not caught up on any sampled tick, final4239/4272, frozen fence absent; correct burst remains closed. Long six-commit trace609 ticks,1320 owner steps,1339 native reads,16 foreground refusals, progress686, blocked0, 68 recent offers, virtual157.517s=29.153+128.364; offers25.320,55.389,83.074,109.209,135.824,156.133 seconds. Initial long combined command reached clean final host close then wrapper timeout before postprocessing; separately independent readback completed six model/response checks, no invented exit receipt for timed-out wrapper. First sampled recent catchup tick422 (4272/4272, recent_queue_work1), first frozen delivery fence tick424 (recent debt0, through4272, queue max319, oldest outstanding286), 180 sampled ticks with frozen prefix outstanding; first issued burst at tick604 with oldest pending320, remaining7, frozen prefix319. Long final queue ACK319 pending34 ids320–353. No global historical drain claim. Credit path works only after recent catchup plus exact frozen prefix drained; not a proof that the fence itself is erroneous or that relaxing it preserves fairness. Returned pauses account for81–82% of virtual clock in these diagnostic runs; these are not original wall-clock timings, especially since real sleep, actual foreground arrivals and host transport omitted. Do not shorten original idle/backlog pause or model cadence to award acceptance.

Independent readback six fresh diagnostic workspaces x9 databases =54 integrity and54 FK passes, original9 additional each. Native five role hashes unchanged in all. Both detached final data/schema hashes identical; ordinary/san/additional-fence host two-commit role schema/table hashes identical except directory-derived ci_job_claim_owner identities, original217 claim rows byte equal; new35 each at attempt1 ids218–252, long new102 ids218–319. All exact owner identities and raw table hashes preserved in local full archive. No normalization-away discrepancy. Host long first burst demonstrates issued credit, does not independently certify all subsequent burst/restart/fault states or improve original acceptance.

Compact exact diagnostic source + stage patch + fence diff + summaries: docs/cognitive-integration/evidence/continuation-af4becdf/observation-host-reproduce.json.xz Gitdefa7cea21ce5bf39c34b8ddf06d66fc477d24cd SHA2565960aad68435833dd069a306e1df06e3f3e3c9104c9b8da6659addd692e47f1c,6748 bytes. JSON files field contains observe-stages.patch, host-cadence.c and host-cadence-summary.json object; apply fence_patch to base driver, long variant replaces next.version>=97 with next.version>=101. Use prior exact phase-split.c fixture (phase-trace then phase-native patches; do not apply prior selection instrumentation to these observation measurements). Apply stage patch to disposable source tree; stage-only first trace uses only r2_ci_prepared_evidence.h diff, detailed uses all three. Compile fixture with prior strict flags and run four successive assess invocations on separate fresh copies exactly as preceding handoff. Full local archive /mnt/data/r2phaseg/observation-host-full.tar.xz SHA2561e666e94816e4856cda26f5d31e8126da89e0de02600349afc58a67e778ac21e Git7a6092ff5eba8823ddd4ad719d493a6f58c1b05d (48220 bytes) includes all raw stage and host logs, drivers/patches, exact claim rows, readback script and raw row hashes (observation-readback.json SHA25613c9f6833656b5c23a3cd5133c6d725dcac89fcd09e246438ad6f592e8321dc0). Full archive not imported byte-for-byte; compact reproducibility evidence imported and verified. No new confirmed production defect or source promotion.

Next substantive operation: examine actual recent scan/feed and maintenance scheduling path and admission debt, comparing genuine existing ordinary/earned policy opportunities under matched original controls. Focus on safe throughput that preserves all foreground/refusal/restart, native observation and original cadence requirements. Follow long stopped cut after v101 for bounded burst behavior and drain if useful; do not endlessly repeat identical diagnostics. Investigate precise G11 frozen comparator conflict separately; baseline recall12/12 missing, original32 drain failures and control mismatch retained, no alternate comparator authorized. Real paired model/quality still missing. Original failed timed matrices retained; no active original acceptance run; only submit when actual justified isolated correction and affected tests support unchanged original matrix. Historical source55/55, repairs28/28 plus E052, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked unchanged. G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. No new formal credit. Replace complete return handoff each working turn, maintain cumulative records and active error ledger.


## 2026-12-23 — recent maintenance allowance truncated by projection, isolated continuation experiment

Entry development HEAD 3ff2409dcf8ccda83d282c1c6cea1ab3871f5f11, promoted implementation remains 34fc387a2a8d2f048326b73cb8ce5cee4de3800c, prior isolated terminal-audit candidate 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 remains intact. NEW isolated experimental source 3e51e26e4c391d5371c14876e1d1fb45c5235734 on phase-g/experimental-recent-maintenance-continuation, tree ee32a91148d1df209389d7021c3df83fe39d6db0. Verified both live branch tips before recording. Candidate parent is exact 61aa862, not development documentation tip; three changed source paths exactly r2_ci_prepared_recurrent.h blob d31247fa14ddd4721415b8598ad9fac4abcd6160, r2_ci_prepared_scheduler.h blob 46251b060d1750a79399703c2eb2fa928197551b, tests/r2_ci_prepared_host_experiment.h blob 4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c, all matched exact tested local bytes. This is an experimental scheduling-order change, not a production promotion, and not an acceptance criterion change. No live machine, main merge, deployment, original timed workload or frozen comparator change. Read current handoff's new section and targeted source, prior workbook/book reread retained, no fresh complete reread of all cumulative records this turn. Original source archives SHA256 rechecked, 651 archived source files matched pinned tree. Previous session's local unpacked data absent; unpacked original source package17717950522 and deferred fixture17695059335 anew under /mnt/data/r2phaseg.

Root cause: r2_ci_recurrent_maintenance_budget allows four operations for recent_queue_work with paired maintenance. Split recurrent maintenance deliberately ends a visit when a fresh canonical group leaves projection pending; consolidation ACK is legitimate even when its reference projection is pending. On original stopped v95 four-file copy, all17 debt-bearing ordinary maintenance visits in 250 actual scheduler dispatches stopped at attempted=2, one job ACK and one workspace delivery, maintenance_projection_wait=1, recent debt cleared and ordinary cursor advanced. 34 otherwise permitted maintenance operations were unspent across17 visits; do not confuse this with missing job ACKs or incorrect receipt ownership. No defect claimed in existing delivery fence; original projection boundary is deliberate. Queue selection queries already indexed by state/id. SQL profile confirmed catalog proof work remains dominant by VM but no new broad caching proposal. Source trace and comparison are narrower than actual host tick: actual r2_ci_prepared_scheduler_step_mode, native SQLite detail, turn discovery and bounds, real owner lock and original feed interval30 and page limit2, no optional model/formation operations, no outer host pacing or full delivery-fence credit accounting. Fixed wall argument100 for all cases, no live writer or model.

Experimental change: retain at most two unspent maintenance operations after an ordinary debt-bearing four-unit visit is truncated by projection at two or three attempts. Host-interleave only; after existing outer priorities and already issued source/discovery credits, re-enter projection preflight, then resume only remaining budget through actual maintenance owner. Do not advance ordinary recurrent cursor or feed/gap/intent countdowns or issue new ordinary host credit from resumed dispatch. New recent offer supersedes saved remainder; no pair backlog or detached mode cancels it; loss of ready state, interruption and blocked/recovery paths in host clear it. Restart never persists this disposable credit. Existing native observation, source/project/ACK transaction owner and receipt proof not removed or merged. Extra dispatches may delay ordinary source discovery or reasoning; this is an explicitly unqualified experimental trade-off, not a claim that all original scheduling timing requirements are preserved. Need full host integration and fault trials before promotion. Host adapter compiles in actual r2.c syntax check (gcc -std=c11 -fsyntax-only -DR2_ENABLE_COGNITIVE_INTEGRATION -DR2_TEST_PREPARED_LAYOUT -I. -Itests r2.c, exit0, no output), not linked or executed full host with this candidate.

Executable tests: original ordinary and ASan/UBSan leak-enabled 250 scheduler dispatches each; new candidate ordinary and sanitized same250 each. At each dispatch first call actual step_mode with always-yield callback, verify complete scheduler memory equality, zero native reads/bounds/discovery, no derived total_changes; then dispatch normal. Source driver initial printf format warning fixed before runs, not a source defect. All four completed exit0, no blocked/recovery/error/native ownership failures. Original ordinary/san exact semantic lines and boundary telemetry equal; candidate ordinary/san exact semantic and credit lines equal. Original18 ACKs,18 maintenance visits,36 projection dispatches,156 recurrent dispatches excluding resumed (includes original extra source visits),34 native discovery,172 native detail,2 bounds, recent4221/4272, pending34 IDs236–269, ACKED235 IDs1–235. Candidate29 ACKs,29 maintenance visits including14 resumed,58 projection dispatches,130 recurrent dispatches excluding resumed,29 native discovery,172 native detail,2 bounds, recent4218/4272, pending21 IDs247–267, ACKED246 IDs1–246. 14 credits issued and spent exactly2 operations each, no candidate ordinary cursor or countdown advanced during resumed work (checked every resumed visit). ACK +61.11% at equal dispatch count, pending -38.24%; recent discovery slightly slower and fewer ordinary recurrent opportunities. Not an elapsed-time benchmark of host or full acceptance. Original ordinary profiled2.243301543s,20,032,338 VM steps,171091 statements; candidate2.317417307s,19,616,843 VM steps,167689 statements. Sanitized original4.092534022s, candidate4.425707869s; profiling and different semantic schedule mean no wall-time speedup claim. Another initial unqualified 250 baseline diagnostic without boundary telemetry completed before final matched set; not counted in final 1266 trial tally.

Separate-process candidate restart on fresh fixture: first16 dispatches ended exactly at issued remainder2, projection wait, two ACKs, recent4190/4272. Clean process exit, reopen same database copies in separate process, fresh scheduler initialized credit0, first dispatch recovered pending projection, no resurrected credit. Next50 dispatches five additional ACKs and two newly earned resumed visits. Final ACKED224/pending32, seven new claims total. Not hard-crash or all possible interruption cuts. Detached host_interleave=0 baseline/candidate on fresh copies100 dispatches each, exact semantic receipts and boundary lines equal, 8 ACKs,60 recurrent dispatches,16 native discoveries,7,213,503 VM steps,60838 statements both; proves scoped detached behavior unchanged, not all configurations. Total matched and restart dispatches1266 +1266 explicit pure foreground refusal calls, not 2532 completed work units. Initial driver instrumentation run excluded from these counts.

Independent SQLite readback seven fresh resulting workspaces x9 DB roles=63 integrity and63 FK passes; original nine additional each. All five native role schema/row hashes unchanged. First217 original claim rows exact equal throughout; new claims match recorded terminal jobs. Ordinary/sanitized and detached baseline/candidate pairs all schema/table hashes exact equal except ci_job_claim_owner owner identities derived from distinct copied native directory; exact job IDs and attempt numbers equal, raw distinct owner bytes preserved in local readback. Candidate vs original host-interleave intentionally different queue/work/episodic/knowledge states; not claimed equivalent. All native callback assertions require derived roles idle and native read connection idle.

Reproduction evidence docs/cognitive-integration/evidence/continuation-3ff2409d/maintenance-reproduce.json.xz Git f86b6bffa450da7068950e3d9ab01054946f1e11, SHA256 1a963d623e2a9aabd7abaedcb4b96557a92e6aa08fa4b571557e2f160dcf32aa,5772 bytes. Contains exact base maintenance-trace.c, exact candidate driver unified diff, independent readback script, all per-maintenance receipts and boundary/credit summaries, raw trace/SQL/readback hashes. Local raw files /mnt/data/r2phaseg/maint-{ordinary,san,candidate,candidate-san,restart-16,restart-50,detached-base,detached-candidate}.txt/.err/-sql.tsv, maintenance-readback.json, maintenance-candidate.patch SHA256 e720ed32d6eda8538a8489055262d3c17314c2a3b72b6013c9189f17cea14ef3, full SQL traces not imported byte-for-byte and local path may be lost between sessions. Original fixture/source ZIPs can be redownloaded, candidate exact source committed. Compile base driver against exact source, candidate driver (apply diff) against isolated candidate using gcc -std=c11 -Wall -Wextra -Werror -O0 -I<source> -I<source>/tests <driver.c> -lsqlite3 -lcrypto -ljson-c -o <binary>; sanitizer adds -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie and ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Fresh copy original deferred/matched/run/deferred-review/four-file/workspace for each 250 run, same copy for two restart processes 16 then50. Args manifest native-dir workspace-db queue-db episodic-db knowledge-db native-memory-db dispatch-count SQL-trace-path (all absolute). Detached driver changes both calls from host_interleave=1 to 0, run100 on separate fresh copies. Redirect stdout and stderr as named above. Compare first16 numeric columns and complete BOUNDARY/CREDIT rows; elapsed/VM/profile diagnostics separate. Do not compare claim owner tokens across different directory identities as if identical. Candidate code and compact evidence exact hashes verified.

Next: reconstruct previous integrated host-cadence driver from evidence/continuation-af4becdf/observation-host-reproduce.json.xz, run exact baseline61aa862 and new candidate3e51e26 on independent same stopped v95 copies with actual r2_layout_host_tick, same original model transport stub, model interval, virtual clock and real foreground refusal callback. Compare equal checkpoint/admission milestones, not equal scheduler step count alone; quantify net recent catchup/frozen prefix delivery, source refresh, ordinary lanes, formation and reasoning offers. Test saved maintenance credit with foreground refusal, new recent admission, invalid/corrupt proof, denied release/projection commit, ordinary/extra source credit interplay, restart and no backlog under actual host wrapper; preserve original outer priority and no false extra ordinary credit, and examine candidate's cancellation behavior if host eligibility changes during optional work. If slowdown/trade-off offsets improvement, reject or revise; don't launch unchanged failed original matrix solely to increase percent. Only promote justified tested candidate with actual affected regression and unchanged original controls. Then original G08 full/deferred leak four-file cases and G11 exact paired real-model/drain criteria. Original G11 baseline12/12 recall failures,32 drain failures and effective control mismatch retained; no alternate frozen comparator authorized. Original timed failures and historical tallies unchanged: source55/55, historical repairs28/28 plus E052 resolved separately, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked. G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. No original acceptance run launched or credit awarded. Maintain permanent book and original five workbook bytes, full cumulative records and exact error ledger rules.


## 2026-12-23 — integrated host maintenance continuation comparison and interruption trials

Entry development HEAD 072d2a7deef7264ad111e2af99130978b847a768; promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c unchanged. Previous terminal candidate 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 and experimental recent-maintenance candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734 unchanged. No source promotion, new source changes, original timed acceptance run, live R2 machine, main merge, deployment, topology selection, original criteria or frozen comparator change. Read current handoff first section and targeted actual host/scheduler/recurrent/fence/source review policy; prior full book and workbook reread retained, not a new full cumulative reread. Original source/fixture archives17717950522/17695059335 SHA256 b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3 and 2b9ec26c347fd17c738d17ee2313ba0060a3c331cac328412689c28870af37bc rechecked, 651 source files matched archived tree. Candidate reconstructed from exact prior three-header diff and all three candidate blobs independently matched d31247fa14ddd4721415b8598ad9fac4abcd6160,46251b060d1750a79399703c2eb2fa928197551b,4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c. Prior exact host driver restored from compact evidence (SHA2565960aad68435833dd069a306e1df06e3f3e3c9104c9b8da6659addd692e47f1c).

Actual r2_layout_host_tick executed baseline/candidate ordinary and leak-enabled ASan/UBSan on four independent original stopped v95 copies, stop after v101. Same actual source adapters, scheduler initial feed and owner binding, synchronous FULL, original four-second model interval,8192 context, actual foreground callback every37th tick, original measured-work-plus-returned-pause virtual clock, no actual sleep, HTTP transport, live writer or full r2.c startup. Prior original C stub returns assessment response, refuses formation transport (no formation model attempt occurred); all24 model payloads and responses independently verified against original review_choice(payload,1,18,defer=True), all six corresponding canonical payload and reply hashes exact across four runs. First ordinary baseline compiled before adding candidate-only CREDIT printf guarded by CANDIDATE; no baseline behavior change. Host clock timings are one serial ordinary pair and one reverse-order serial sanitizer pair, not controlled repeated wall benchmarks; actual pacing code unchanged, observed measured execution time differs, so do not claim deadline pass. First combined sanitizer compilation wrapper timed out after base compile; candidate compiled and all four trials completed with explicit exit0. No sanitizer reports.

Baseline ordinary641 ticks,1318 scheduler units,684 progress,1339 native reads,17 foreground refusals,68 recent offers, six accepted reasoning responses and97 formation preparation visits (zero model attempts), 225.360s virtual =44.212 work +181.148 pauses; version96–101 reached at virtual51.116,92.508,125.146,160.587,192.588,225.360. Candidate ordinary577 ticks,1099 units,659 progress,1207 native reads,15 foreground refusals,68 recent offers, six accepted and98 formation prep,192.907s virtual=37.667+155.240; version96–101 at48.577,92.305,133.177,166.707,179.491,192.907. Baseline sanitized717 ticks,1315 units,681 progress,1339 reads,19 refusals,68 offers,six accepted,100 formation prep,317.279s virtual=63.931+253.348. Candidate sanitized640 ticks,1097 units,656 progress,1207 reads,17 refusals,68 offers,six accepted,100 formation prep,280.030s virtual=56.846+223.184; checkpoints59.639,128.204,180.317,237.947,259.348,280.030. All four blocked=0, yielded=0. Baseline ordinary/san final ACKED319 ids1–319, pending34 ids320–353; candidate ordinary/san ACKED320 ids1–320,pending1 id321. Thus pending -97.06%, scheduler units -16.62% ordinary/-16.58% san, reads -9.86% both, virtual time -14.40% ordinary/-11.74% san, measured work -14.80%/-11.08%. Important tradeoff: candidate reached some earlier assessment milestones later, recent scan took more dispatches, and baseline admitted 33 more historical jobs by final stop. Do NOT characterize pending reduction as 33 additional ACKs: candidate actually ACKed one additional job and had 32 fewer admissions. Earlier frozen prefix clearance, not total history completion, is the demonstrated benefit. No global drain or deadline claim.

Frozen recent fence: baseline ordinary first recent caught up tick440, fence tick442 through4272/prefix319/oldest286, first burst tick635 oldest320; baseline san catchup488,fence491 oldest286, first burst712 oldest320. Candidate ordinary catchup486, fence and first burst488 prefix319/oldest0; candidate san catchup544,fence and first burst546 prefix319/oldest0. Every sampled nonzero source_left had caught-up recent, no recent debt and oldest0 or oldest>frozen last. The candidate still reached original recent cursor4272/4272 and exact68 offers, and the frozen prefix was fully clear at first eligible fence opportunity; no bypass. Caught-up empty queue with saved2 credit ordinary tick488–492 (source refresh earned priority), tick493 remaining0 at version99 and queue still empty; san546–550 then551 remaining0 at version99 and empty. These are actual outer host observations of no-backlog clearing, not per-dispatch proofs. No new recent-admission direct cancellation trial or denied release/invalid proof-specific case yet. Existing separate-process restart from prior turn retained.

Three new focused actual host interruption trials on independent v95 copies: wait for naturally issued nonzero credit with authenticated pending projection. At tick1 all three had credit2 and ACKED218. Set existing maintenance_due flag to isolate next host maintenance opportunity, no SQL semantic mutation. Foreground: force first outer yield then second check after locked cancellation via callback count; credit2 retained only until next lock, cleared0, no native reads/steps/ACK changes, then resume normal work. Readiness: temporarily clear actual cognitive_context_ready then restore, same next-lock cancellation and no work, then resume. Projection-deny: install SQLite commit rejection hooks on both projection owners at pending cut, first hook hit1, actual host blocked increment1 with one scheduler step, no native reads/ACK changes, credit cleared0, auxiliary roles idle and cut still PENDING. Remove hooks; normal host recovers and completes next reasoning checkpoint. All three exit0 at v96, first actual accepted model payload identical to four comparison runs, no duplicate ACK. Foreground/not-ready/project-deny final host units261/259/261 (ordinary TICK sum261/259/260, last excludes injected blocked step); final ACKED251/250/251, pending18/19/18; extra foreground checks occur outside sampled TICK telemetry. Total seven runs:2967 sampled ticks,5609 units summed in TICK plus one deliberate blocked step=5610 total,5915 native reads,27 actual accepted assessment checkpoints,77 periodic foreground refusals plus two explicit foreground in first fault, one in not-ready fault; one readiness refusal separate. 27 corresponding scripted requests independently verified, 24 exact same six per matching checkpoint and three matching first checkpoint.

Independent SQLite readback original nine + seven resulting workspaces x9 roles =63 new integrity and63 FK passes (original9 additional each), all five native roles unchanged by sorted schema/row hash. Original217 claim rows exact preserved in each. Baseline ordinary/san all role/table hashes equal except distinct claim owner directory identity; candidate ordinary/san same exact queue state and claim IDs/attempts, but workspace delivery cursor, extended rank/root cursor, cue reconcile state, episodic projection journal/group and knowledge group receipts differ in exact order/state from variable real-time slice scheduling. Raw differences retained, not normalized away or claimed byte-identical. Candidate and baseline semantic model inputs equal at scoped six checkpoints, not full equivalent global data state. Full readback raw file records every role/table digest and actual claim owner bytes.

Compact exact reproducibility evidence docs/cognitive-integration/evidence/continuation-072d2a7d/host-integrated-reproduce.json.xz Git365edce9478adf6ef062cdb4a943fd80d472f1c3 SHA256 f5f5dec422d1723d8f14c59213848bc1a61e5e4187190fc28216b52a04776bdf,7348 bytes. Contains exact host_patch from prior restored host-cadence.c to host-test.c, fault_patch to host-fault.c, independent readback script, exact raw log and stderr SHA256, per-run model canonical hashes, checkpoints/fence states, role hashes, faults. Full local archive /mnt/data/r2phaseg/host-integrated-full.tar.xz SHA256849e30bd47201e5f07d7d0bc284fff9d1a9da280792d46a6e407336fcad7876a,54468 bytes; full readback SHA25664a3cf2eef0492ec722c5f3a36c94a984dfd238f780641fd0bc9a40e210ba11b. Full raw archive not imported byte-for-byte; local path may be lost. Reproduce by applying host_patch to prior driver from continuation-af4becdf compact archive; compile exact base/candidate source using gcc -std=c11 -Wall -Wextra -Werror -Wno-unused-function -O0 -I<source> -I<source>/tests host-test.c -lsqlite3 -lcrypto -ljson-c -lpthread, add -DCANDIDATE for candidate only; sanitizer flags -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie, ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Fresh original deferred/matched/run/deferred-review/four-file/workspace per run, seven args manifest,native dir,workspace db,queue db,episodic db,knowledge db,native memory db all absolute; retain logs and explicit exit. Fault driver apply fault_patch to host-test.c, compile candidate only ordinary and run extra eighth argument foreground/not-ready/project-deny on each fresh copy. Evidence includes script readback-host.py, run against seven directories base-host candidate-host base-host-san candidate-host-san fault-foreground fault-not-ready fault-project-deny. No real R2 host operation.

Next substantive operation: use candidate 3e51e26 with original scripted review_choice policy for all remaining v95 deferred assessment, synthesis and adoption offers (current stub only supports assessment); can use an offline Python subprocess transport with exact policy, preserve exact inputs and real owner path, never mutate semantic rows directly. Run corresponding baseline/candidate full post-cut continuation through terminal adoption, independent delivery and restart/recall if possible, and verify original receipts; this diagnostic does not itself qualify original timed workloads. Complete outstanding direct new-recent supersession and release/invalid proof fault cases, then if supported execute exact original full/deferred four-file leak workloads using unchanged original controls and independently review artifacts, not GitHub job acceptance. Do not run unchanged old failed source or award fractional invented gate credit. Original G11 baseline12/12 recall failures,32 drain failures and effective-control mismatch remain, no alternate frozen comparator authorized. Historical counts unchanged source55/55, repairs28/28 plus E052 resolved separately, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked. G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. Preserve book/workbook bytes, complete cumulative handoff and error ledger rules. No active original acceptance experiment.


## 2026-12-23 — detached terminal continuation, exact semantic comparison and remaining maintenance fault boundaries

Entry development HEAD 46cbc76b330ace292dc84a7fe8b1c8e948d41cd6; promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c, previous comparison 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 and isolated maintenance candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734 (tree ee32a91148d1df209389d7021c3df83fe39d6db0) unchanged. No production changes or promotion. No live R2, merge, deployment, topology choice, alternate frozen comparator or acceptance criteria changes. Current handoff first section and relevant original policy/source read; prior complete permanent book/workbook reread retained, no fresh complete cumulative reread. Original archived source ZIP17717950522 SHA256 b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3 and stopped deferred fixture17695059335 SHA256 2b9ec26c347fd17c738d17ee2313ba0060a3c331cac328412689c28870af37bc verified. All651 source paths match archived tree; candidate differs in exact three previously tested blobs d31247fa14ddd4721415b8598ad9fac4abcd6160,46251b060d1750a79399703c2eb2fa928197551b,4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c.

Full integrated candidate attempt: extend prior host-test.c driver to call original review_choice(payload,1,18,defer=True) via Python subprocess for every review, synthesis, adoption request, stop only on applied result. Actual r2_layout_host_tick, original pacing, four-second virtual model interval,8192 context, synchronous FULL, original owner bindings; no live writer/HTTP/full r2.c startup/real sleep. Execution wrapper timed out after200s. Last complete sampled tick417, 418 samples,830 scheduler units,857 native reads,11 periodic foreground refusals, virtual153.120s. Three original-policy model responses accepted, versions96/97/98 at46.588/103.715/142.875s virtual. Normal SQLite recovery in independent copy confirmed v98,95 total assessments (52 first+43 second pass), zero synthesis/adoption, ACK307/pending1 ID308, last recent4261/4272 with recent debt. No exit receipt or active process. Raw interrupted workspace retained locally (inspected, not asserted pristine at kill), original native unchanged. Raw workspace SHA256 9c04b10fe2141de9c08b429d44426689d3ca63feba3adac1f414ab96a46f9b8e, hot journal b59a8243e3d8067b4e1b17d90438f4e32d2ae21cb0f800b7128db8cab6bedf2a, queue50145a43ee72ea3c1f1201b66a71ca7413f2ea838f7af910b25a8618fbe29a51, knowledge e5b2353ef2e02d6c87bf81d5ad5f9685f1dc08902d450eb487a2f7e46e36d334, episodic a2392ac2e83691065d3f69de47f80865766b84f6b0eb142f0694f22d78b357f5. Raw log a4440f1a38a3f05308b908272a89a3cc3c081107eb5eddc7657f2fafba3232fa, stderr5c46a12c2087bb6c3a18e393584838fcd2f8b81dbdd424e2db367443a198799e. Full integrated baseline not attempted this turn. Do not splice this incomplete run into detached completion or award timed acceptance.

Separate semantic continuation used independent copies of previous clean ordinary baseline/candidate host checkpoints v101, not the interrupted run. Original tests/cognitive_matched_reasoning_runtime.c against exact baseline and candidate sources compiled gcc -std=c11 -Wall -Wextra -Werror -O0 -I<source> -I<source>/tests <driver> -lsqlite3 -lcrypto -ljson-c. Separate owner process per offer: seven assess roots65–71/pass2 ordinal47–53 v101→108; 27 synthesis v108→135; build at135 zero native reads; adopt receipt135 v136. Initial candidate assessment wrapper20s timed out after six commits v107, last file zero bytes; readback confirmed committed cut, reran seventh only. 35 new committed reasoning receipts per arm,70 total,2584 native reads per arm for35 commits. 37/38 raw matching receipts identical (7 assess,27 synthesis,build,delivery,recall); adoption differs only locally authenticated seal baseline4bb492e893ec32f42172576a5161ba5bd4cd6ca7344caa7557b57697831064dc candidateb769cb16ab3727e4cc998a718733a2d1a81f8966aac272bcf5c151fecad13fd5; shared manifest c4a270d546e03a51233af88eae7c56d690e57e76ccc8ca94e30efeac16adc968. Both independent delivery processes original tests/cognitive_prepared_extended_lane_runtime.c strict flags, measure-resume135, exact output162:4:81:80:106 (transfer calls,APPLIED, freshness visits,position,native reads). Source and destination stage80 frames (53+27), exact applied decision/result receipt135, thread136, all53 delivered generation/native ID/revision/digest match final assessments, shared digest c362f7e16701e7e33608452ec5eb694df301c60ee904f16386878688d48e183c. Original94 reasoning rows and their source rows,92 assessment rows exact unchanged. Original archived265 transcript records,94 policy-qualified; six earlier actual host receipts and35 detached per arm checked against original Python policy. All135 persisted reasoning rows match choice/version/wait/note, same135 across both, exact detached source receipts and synthesis ranges. Original validate_stage/outcome verified each own offer/seal, source/destination stage, applied decision/result and delivery proof independently. Both fresh-process recall cue45 returned result1, historical53 roots,current cue/endpoints3/3,feedback anchor19,native4 reads; not a claim all53 roots freshly re-read. Queue remains baseline319 ACK+34 pending, candidate320 ACK+1 pending; no global drain, candidate admitted fewer historical jobs. No global state equivalence or end-to-end elapsed claim.

Correction fork: private clone of terminal candidate, original native event19 text 'reported preference 1' appended ' [corrected native endpoint]' only; all other original turns/event rows unchanged. Fresh-process recall-revised cue45: reconsideration state2, verified2/3, zero historical roots exposed, no feedback anchor, original receipt1 preserved,native4 reads. Separate feedback fork: append actual next native event4273 in disposable copy, original rows untouched, r2_log_events (id,utc_time,local_time,monotonic_ms,category,event_type,summary,source) values (4273,'2026-12-12 00:00:01','2026-12-12 00:00:01',54,'conversation','conversation_turn','test turn','r2_talk'), r2_log_conversations (4273,4273,'I changed my preference','acknowledged'). Actual feedback-offer cue45 offer36 prior19 new4273 proposal null; recall-pending; feedback-save v136→137 accepted contradiction receipt136 status1. feedback-deliver-fail destination committed, workspace ACK denied,6 native reads; recall-committed sees disputed before ACK; separate process feedback-deliver recovered ACK with ZERO native reads. recall-disputed state3,current cue/endpoints3/3,old synthesis suppressed,zero history/no feedback anchor,old receipt1 unchanged,4 reads. Original135 reasoning rows and source/decision/stage/result/delivery proof unchanged; exactly one new native-source classification/evidence,status2. One extra committed feedback checkpoint in separate fork. No direct mutation of derived semantic rows.

Three focused candidate host tests on separate original v95 copies: naturally earn remainder2 at tick1 ACK218 and pending projection. Supersession driver sets existing recent_due=1 to request next ordinary recent visit, actual scheduler (no live concurrency), two actual projection recoveries retain credit, actual new recent offer advances4190→4191 and clears remainder, recent_queue_work set, no additional job ACK or ordinary cursor advance,3 native reads. Release-deny: actual host maintenance_due, original r2_ci_test_rollback.h refuses first episodic rollback, retained transaction/aux not idle detected, blocked+1/step+1, no extra native reads or ACK, credit0; explicit cleanup followed by original two projection operations to current. Invalid-proof: flip one byte9d→9c in disposable target cursor r2_ci_projection_group_target_v1.digest, actual host rejects invalid cut, blocked+1/step+1, no extra native reads or ACK, credit0; restore exact original digest, original two-step recovery succeeds. All three explicit exit0; initial harness include order compile error NULL fixed by stddef.h; failed binary invocations127 no DB work. No new sanitizer run on suffix/faults; previous matched sanitized evidence retained. No source defect identified.

Eight resulting workspaces terminal-base,terminal-candidate,terminal-correction,terminal-feedback,fault-supersedes,full-candidate-recovered,fault-release-deny,fault-invalid-proof:72 integrity and72 foreign-key checks passed, original9+9 additional. Original five native role hashes unchanged except explicitly described two fork mutations; original217 claim rows preserved. Initial verifier rowid assumption wrong on WITHOUT ROWID tables; corrected canonical row sorting, no production defect. Full raw readback terminal-verified.json SHA256 c2e3418d5ec7790514e39ee2050652da758e80ab1b5dbde9ecd2649268f6a2d1. New accepted checkpoints scoped70 detached +1 feedback +3 interrupted =74, not original acceptance cases.

Exact durable evidence in evidence/continuation-46cbc76b/terminal-receipts.json.xz Git6f40dad6938189e0c16f77abc6f8b27e6e3b7188 SHA2562452b98415c77a7d1478ad69e905f6f0f4298a79dbea120ec117ea38bccffdac (3984 bytes,38 base+46 candidate raw receipts); terminal-faults.json.xz Git5dccd17d83c89a2af02fa79731c79d888c4de128 SHA256a42a3eb29ae56eaf223385229bf02e3ae6eaac4ebb4effc8f1e0fbf023ced90a (876 bytes, exact fault logs,stderr,exit). Additional local compact evidence pending durable import: terminal-drivers.json.xz SHA256928a7425c95e1c66408607bc148a5e1dee20cffb575991c833d3bd72ea22e6f3 expected Git40a365b21f1d26264c24e22e992448656ddd68b6 (8316 bytes, host-full.patch,host-supersede.patch,host-proof-fault.patch,host-policy.py,verify-terminal.py,readback-host.py); terminal-interrupted.json.xz SHA256bc23f430bf44015aa07d629a181ddfeac3c455f2ac3fe9ff0b4bdb8a8cf83261 expected Gitc9138b60b5527c8775c4208eb526e09f5bc9976e (6256 bytes exact log/stderr); terminal-readback.json.xz SHA256855360997f650d6db32daab1e89c45278f4369d44d5f83d49c02063eb4157323 expected Gitdc89be670b0fc7415ee4fa682e0e1449f2914d01 (5616 bytes compact readback/receipt hashes). Full local archive /mnt/data/r2phaseg/terminal-complete-full.tar.xz SHA256c684c432ccc1cf792c13235516540a1655e0425269d488a804f61f73adb3c06c,35988 bytes (raw receipts,drivers,logs,readback,not full DBs). Local path may disappear; do not claim these last three compact blobs or full archive imported until verified. Durable original source and prior host-driver reproduction remain available in preceding handoffs.

Reproduce detached tests from independent clean ordinary base-host/candidate-host v101 snapshots of previous handoff: for each call matched-{base,candidate} four 1 assess|synthesis|build|adopt "$d/R2/r2_memory.db" "$d/cognitive-prepared/split-projection.json" "$d/R2" "$d/cognitive-workspace.db" "$d/cognitive-queue.db" "$d/cognitive-prepared/episodic.db" "$d/cognitive-prepared/knowledge.db" 16 16 8 8 8; assess7, synthesis27, build1, adopt1. Delivery-{base,candidate} "$d/cognitive-prepared/split-projection.json" "$d/R2" "$d/cognitive-workspace.db" "$d/cognitive-queue.db" "$d/cognitive-prepared/episodic.db" "$d/cognitive-prepared/knowledge.db" "$d/R2/r2_memory.db" measure-resume 135 16 16 8 8 8. Original recall and feedback modes use actual original fixture driver, exact durable raw receipts retained. Full host patch to previous host-test.c, host-policy.py in source/tests, candidate compile -DCANDIDATE with prior host flags, same seven absolute arguments. Fault driver patches from prior host-fault.c to host-supersede.c and then host-proof-fault.c, candidate flags, extra eighth arg recent-supersedes/release-deny/invalid-proof, fresh v95 copy per test. Full host failure retained, not resumed for acceptance.

Next substantive operation: if local files still available, import remaining compact evidence at exact hashes, otherwise recreate from pinned sources/receipts and disclose any loss. Use supported longer-running environment for exact original full and deferred four-file leak workloads under unchanged original controls, candidate3e51e26, independently validate original artifacts rather than CI result. Current full-host transport diagnostic was interrupted, integrated terminal path not yet qualified; detached completion does not substitute for original timed evidence. Prior scoped host improvement and all three remaining fault boundaries support candidate investigation, not promotion by themselves. No active original acceptance experiment. G11 frozen baseline12/12 recall failures,32 drain failures and effective-control mismatch remain; no alternate comparator authorized. Historical scope unchanged source55/55, repairs28/28 plus E052 separately resolved, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked, G08-A3/A4/A5 and G11-A3/A6/A7 open, G12 deferred. Preserve permanent book and workbook bytes, cumulative history and active-error deletion rules.


## 2026-12-23 — Original regression verification, durable terminal evidence, and original timed matrix submission

Entry development HEAD 55a51e36829d9316f5183e6f3c20b9a814e8e40f; promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c, previous comparison 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 and isolated maintenance candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734 (tree ee32a91148d1df209389d7021c3df83fe39d6db0) unchanged. No new production source changes or promotion, live machine, main merge, deployment, topology choice, frozen comparator or criteria change. Current handoff and targeted sources read; prior full permanent book/workbook reread retained, not a new full cumulative reread. Rechecked book and five original workbook blob pins exactly unchanged. Local archived source/test/tool files (651) verified against original tree with exact three candidate substitutions: recurrent d31247fa14ddd4721415b8598ad9fac4abcd6160, scheduler 46251b060d1750a79399703c2eb2fa928197551b, host experiment 4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c. Other 479 non-source paths absent in local source archive; not a full repository checkout.

Original affected regression suites executed on exact candidate. Ordinary and ASan/UBSan leak-enabled each: prepared turn admission58/58, turn feed76/76, consolidation lane66/66, all six suite exits0, total400 checks/visits per original reported counters. Strict gcc -std=c11 -Wall -Wextra -Werror -g -O0 -UNDEBUG -Icandidate candidate/tests/cognitive_<name>_runtime.c -lsqlite3 -lcrypto -ljson-c; sanitizer adds -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie; ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Original Python scripts from candidate/tests: python3 -B r2_cognitive_prepared_turn_admission_runtime.py <prepared_turn_admission> <prepared_aux_binding> <prepared_formation> <prepared_consolidation_lane>; turn_feed and consolidation_lane respectively use their corresponding binary plus aux and formation. First ordinary admission invocation used prepared_consolidation rather than prepared_consolidation_lane; actual DELETE lane0 returned2 (argc11 instead of19), suite exit1. Corrected harness invocation and fresh fixtures exit0; preserve first failure, not source defect. Original scheduler/maintenance and extended semantic seed built strict. Original scheduler suite invocation r2_cognitive_prepared_scheduler_runtime.py <binary> --seed-builder <extended_semantic> exceeded 200s local wrapper, empty output/no exit receipt, no active process; no pass claimed. Maintenance binary compiled, not executed because loop aborted on timeout. Streaming local execution unavailable. New exact regression evidence evidence/continuation-55a51e36/original-regression-reproduce.json.xz Git7abec319dc5f08fa70802a0d640abecb3e9efccd SHA256796fc449f44c3d1574a3bb06e127150aa233bd0e192f1a34bb17f8af2446b02f (3972 bytes,34 raw log/exit/build log files,14 binary hashes, commands and failure notes).

Previously pending terminal archives recovered from local files, verified exact SHA256 and Git object hashes and now durably linked at evidence/continuation-46cbc76b/: terminal-drivers.json.xz Git40a365b21f1d26264c24e22e992448656ddd68b6 SHA256928a7425c95e1c66408607bc148a5e1dee20cffb575991c833d3bd72ea22e6f3 (8316 bytes); terminal-interrupted.json.xz Gitc9138b60b5527c8775c4208eb526e09f5bc9976e SHA256bc23f430bf44015aa07d629a181ddfeac3c455f2ac3fe9ff0b4bdb8a8cf83261 (6256); terminal-readback.json.xz Gitdc89be670b0fc7415ee4fa682e0e1449f2914d01 SHA256855360997f650d6db32daab1e89c45278f4369d44d5f83d49c02063eb4157323 (5616). Prior terminal receipt/fault blobs unchanged. Full local terminal-complete-full.tar.xz SHA256c684c432ccc1cf792c13235516540a1655e0425269d488a804f61f73adb3c06c remains local only.

Original timed G08 execution now active: local Debian13 container lacks libpulse-dev/pulse/simple.h; Debian mirror DNS failed curl exit6. No audio stub or altered host controls. Reused original runner specification at 2bf9845f0a743f0f12fa2a61809b6452c481644f .github/workflows/r2-phase-g-terminal-audit-snapshot.yml blob f6ad4b79a85f37557358d305e1c42a61c2719e14. New wrapper only on isolated branch phase-g/acceptance-recent-maintenance-2026-12-23, commit166f4c8418666337ce27bf573b4a368f5c0ed132 tree e0afc3a0341a34e1e2ae44ce24f056c2517b3d7e, .github/workflows/r2-phase-g-recent-maintenance.yml blob ec48be409863be28461c02dea2733fea60d27b4e. Only wrapper changed relative to exact candidate; branch ref verified. Wrapper differences name/path/branch, matrix full-review/deferred-review, candidate pin and three changed source pins only. Original matrix scripts80e167ec098922da961f49fb27212f8691390e6c and cdfa6515df10f4bedc3fda2152268c1caca8caae unchanged. Source parent diff three paths verified; attempted individual connector pin fetches exceeded tool-call limit, original runner checks all pins. Ubuntu24.04 installs original dependencies, original fence test and four strict ordinary/san full host builds, original matrix all three layouts, leak-enabled,4096 history,32 turns,.5 interval,900 wait, unchanged verifier and failure artifact retention. Run51503391296, deferred job159167150593, full job159167151088. Latest independent job query both in_progress step "Run pinned original matrix and its retained evidence verifier"; no compile or result artifact verified yet, no acceptance credit. Earlier original failed runs51398951073 and51418550843 preserved. Next session first reconcile actual jobs and artifacts at pinned source; if running, do not launch duplicate or claim result. GitHub used for execution only, not acceptance authority. Preserve actual original failures and raw receipts, verify source/compile/controls and original artifact readback before deciding credit.

G11 independent source review while workloads active: candidate r2.c ab19d9a84257fc16ee561535a0ecb0016be6abe3, r2_context_budget.h 2f921613043b883166cd815c3ff371f0c823a329. Historical candidate957f9265eea609ed31e85db90c40c09966a9161e versus current: exact r2_fit_complete_input, r2_required_inference_bytes, r2_selected_dialogue_covers_overlap, r2_bind_life_overlaps byte-identical; prior exchange helper adds message_overhead, text reserve passes zero; full reservation still precedes verified duplicate replacement in serialization (current lines4833,4929,5285,5302,5826–5852,6000–6025,9033–9046). Current code has not eliminated historical allocation distinction; no new actual inference or budget equivalence claimed. Original final_context_budget_smoke.py and recent_context_budget_smoke.py static25 PASS lines total; prompt_budget_smoke.py passed; original r2_cognitive_cross_revision_plan_test.py four tests passed, all exit0. Frozen baseline d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc still misses required recall12/12 (16 requests), effective controls mismatch,32 drain failures; no alternate comparator authorized. Historical candidate-only independent review140/140 does not fulfill matched actual-model criteria. Do not alter frozen source or normalize failures. Prior G11 historical allocation diagnostic remains separate.

Next substantive operation: reconcile exact original run51503391296 results when available; continue independently achievable G11 resource/drain and paired-real obligations while running; no duplicate timed submissions. Resolve local scheduler regression execution limit and run original maintenance regression before claiming those tests passed. Do not promote candidate without original required evidence. Source55/55, historical repairs28/28 plus E052 separately resolved, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked unchanged; G08-A3/A4/A5 and G11-A3/A6/A7 open, G12 deferred. Maintain permanent book and original workbook bytes, cumulative records and active-error rules. No new formal acceptance credit.


## 2026-12-23 — Original scheduler/maintenance case execution and pinned remaining regression submission

Entry development HEAD 6caf01e08ecab99fa4d0e0db41cfd452a32965f8; promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734 unchanged. No production source modification, promotion, live R2, main merge, deployment, topology selection, frozen comparator or acceptance criteria change. Original timed run51503391296 full159167151088 and deferred159167150593 both still in_progress at repeated latest checks, no artifacts available. No duplicate timed workload or inferred acceptance result.

Local candidate verified against archived tree: all651 pinned source paths, zero mismatches including exact three changed candidate files. Used original suite exercise functions and original extended_semantic --seed-compatibility builder on fresh independent temporary seeds per existing boundary/journal/mode case, no assertion, fixture semantics, workload or source changes. Case dispatcher exact case.py and all raw logs/exits/binary hashes stored in evidence/continuation-6caf01e0/original-cases.json.xz Git e27f67469368996469c876131aa3db693102f52d SHA256445b33d8d6146e24882b7fcd771d738cdd5886e89dd214e99bb24a5ab1d09856 (1568 bytes). Original scripts scheduler ddc798dc41f9533f1d0c09b82b9474c57a878620, maintenance2a2f9dbd688d8da0390fb1a3763c5e62d4465039; C fixture scheduler35ff545816ead600cce72d79f2ada54d092a3d9f, maintenance76c4af52dfcc8d6bcffba0f74a1af1bec52ad7c6, seed builder56d90c86df34587b382f47498a96ca11872877ad. Ordinary binaries from preceding strict build; newly compiled leak-enabled three fixtures with gcc -std=c11 -Wall -Wextra -Werror -g -O0 -UNDEBUG -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie -Icandidate ... -lsqlite3 -lcrypto -ljson-c, all three actual build exits0. ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Ordinary maintenance SHA256 a7e67ae98e980aa6574e1f738da0d910b8460e6554f99343857a246138d4c172, scheduler e95237d00dda1bf4db1054cc91374d73929c40835520b437e2e21dd13cb1745c, extended_semantic 1a6190127557d7d260a01de9f7b044a5f487d32b896cdfa95070e275dbc54bf7. Sanitized maintenance357b6a151f00cb7eb67e4955e0656971a7811457b35392227c8f657348558fc9, scheduler904956a39fbd1ce41a3a26b79ce5fab956e60e78a2f5ac70024327949e9a1165, extended_semantic888d61c5cfe9fbfa50f6ef7b638f3604d7c9c16ca08fcf3845f66eabe8f397d5.

Ordinary maintenance complete original four cases: boundary7 DELETE279/WAL279, boundary8 DELETE289/WAL289; total1136 visits, all exit0. Ordinary scheduler complete eight cases: boundary6 reasoning DELETE1152/WAL1152, bad-quote DELETE725/WAL725; boundary7 maintenance DELETE768/WAL768; boundary8 maintenance DELETE768/WAL768; total6826 visits and matching6826 foreground yield checks, all exit0. Leak-enabled scheduler five of eight cases completed: boundary6 bad-quote DELETE725/WAL725, boundary7 maintenance DELETE768/WAL768, boundary8 maintenance WAL768; total3754 visits and3754 corresponding foreground yield checks, all exit0. All original per-case assertions executed, including exact native byte receipts, historical/inventory/candidate/thread boundaries, original reasoning acceptance/rejection, source and destination cut validation, transaction release and scheduler foreign key checks. Total17/24 original configuration cases complete this turn,11716 visits (1136 maintenance plus10580 scheduler) and10580 matching scheduler foreground yield checks, not new acceptance matrix cases. No performance inference from per-case elapsed times. Local streaming execution unavailable; ordinary scheduler first parallel DELETE reasoning invocation timed out with no exit, retained and fresh retry passed. Four concurrent sanitizer maintenance attempts timed out after seed setup, and individual boundary7 DELETE retry likewise, no exit receipts. Sanitizer scheduler boundary8 DELETE maintenance and boundary6 WAL reasoning interrupted without exit; boundary6 DELETE reasoning not attempted. These seven configuration cases remain unqualified locally, not inferred failures or passes. Original full local scheduler invocation from prior turn remains interrupted, separate from this complete ordinary case-by-case evidence. Initial evidence packaging command had relative path error, corrected and exact archive hash verified; no source defect.

To avoid repeated local wrapper interruption, submitted independent original leak-enabled regression execution (NOT a repeat of active G08 timed matrices). Isolated branch phase-g/regression-maintenance-scheduler-2026-12-23, wrapper commit8cf44dd545d62be44e5dedb737847c3458ae6939, tree2b255d2708aa578fb69de17ceb795327daec29fb, .github/workflows/r2-phase-g-maintenance-scheduler-regression.yml blob d0e379f000b3a30df650d987c4c88b2bf338c412. Exactly one added workflow relative to pinned source3e51e26, ref update succeeded, checkout pins exact candidate, eight original script/source pins, original strict leak-enabled build flags, original full suite run entry points, no fixture or assertion alteration. Run51508326108 jobs159183386350 maintenance and159183386646 scheduler both in_progress at latest check, no artifacts. Preserve real build/suite exit logs and binary hashes; independent artifact readback required, no GitHub status as acceptance authority. These complete original sanitizer suites intentionally repeat five already locally qualified cases for full suite receipts, do not double count historical coverage.

Next substantive operation: reconcile run51503391296 and run51508326108 against exact pinned sources and artifacts, retain all original failures and raw receipts, execute independent verification. If active, don't duplicate. Continue independently achievable G11 resource/drain and paired real model evidence requirements; frozen baseline12/12 recall failures (16 requests),32 enabled drain failures and effective controls mismatch remain, no alternate comparator authorized. Prior 400 regression checks and terminal evidence committed intact; source55/55, historical repairs28/28 plus E052 separately resolved, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked unchanged. G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. Preserve permanent book and five workbooks byte-for-byte, cumulative records and active-error rules. No new formal credit or source promotion.


## Complete continuation handoff and final original regression reconciliation (entry 82a8de664ce84926d3e5f0081afdd7c9ce643876)
Run51508326108 original maintenance/scheduler san jobs159183386350/159183386646 completed; exact downloaded ZIPs CRC, revision3e51e26, actual build/suite exits0 and original logs verified; artifact17737100972 SHA256 bdd7ba070a33107506002241d86e7193d61c6113c006eb437b355d8380e4d296 Git d78cf5c014a0027f4e982b3ef341ee69e143315a and17735858564 SHA256 dd18edab9a731dd1085fa3b2db950b683d5790d8df2c3c8b22fdb201972583bb Git ada1ebaf5f43c52fea49ba46bf12ac25aa13bf6a retained in evidence/continuation-82a8de66/raw/. Original scoped regression24/24 configurations,15924 unique scoped visits,13652 scheduler foreground yield checks, 7 new configurations/4208 newly covered visits (no duplication of earlier3754 sanitized visits). Binary hashes reported, actual binary bytes not included. Prior local interruptions retained. Original G08 run51503391296 jobs159167150593/159167151088 still active, no artifacts as last checked. No duplicate runs/source promotion/acceptance credit. Source55/55, repairs28/28 plus E052, individual40/42, matched36/42, formal9/11, prerequisites49 executed/5 partial/1 blocked unchanged. G08-A3/A4/A5 and G11-A3/A6/A7 open, G12 deferred. Complete new return handoff contains exact first operations and all preserved prior history, immutable book and five workbook pins verified. This was a handoff-only and regression reconciliation turn, no fresh full cumulative reading or source change.


### 2026-12-23 — G11 original V40 receipt integrity readback

2026-12-23 — original G11 V40 receipt-integrity audit (not a new execution or acceptance credit). Entry HEAD 3c6410d125bd4cb02d87a5653bf10a907a95a6b4; promoted 34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734 unchanged. Original run 50486228168, artifact 17314196967: downloaded actual 42,097,314-byte ZIP, CRC clean, SHA256 7bbdbbf82e626b839f88422dc734a16b0c2a59df0d8c2832fd8d10ac6026bd42, matches existing retained archive evidence/8738/phase-g-cross.zip (existing durable archive not modified). Original inner report SHA256 1ecef64595bf2295b49c4a5c437d479580942b083ac24cc793a6eb60949635fd. Independently executed receipt_audit.py, Git blob 7a9afe90b93916a9d2164a6f6b1181a40ac06a1f, SHA256 de8c1357ded52823e772b26b89cce391374cd6abd0b8dcd2b574eb6839b7bf57. Run python receipt_audit.py <original ZIP> to reconstruct local /tmp/r2_v40_receipt_audit.json, actual generated SHA256 30540563d4721ec2aef7677e932de2602c5df9ae54f03dfdd4bbcf56a8a93207. JSON output not separately imported; reproducible from exact preserved archive and script. All 40 original trial binary hashes and all 40 raw transcript hashes/counts match report, 5645 recorded requests including nonforeground scripted requests; 40 reported revisions match frozen report revision mapping (not independent proof of binary source build provenance). All 80 initial/restart raw cache receipts match corresponding report objects, storage scope digests and main/WAL/rollback-journal byte totals; per-file and aggregate page arithmetic consistent and requested cold zero residency/warm full residency recorded for all. 14 checks per trial, 560/560 true, zero receipt-check failures. These checks authenticate internal recorded receipt consistency; do not assert new live mincore observation, actual model inference, OS-global cache state, full native attribution, or rerun the original pinned verifier. Original failed report exit 2, 46 acceptance errors: 12 baseline context-coverage failures, 32 enabled live-drain failures, cross-revision corpus/control mismatch, candidate four-file incomplete projection. Existing recorded 16 failed recall requests across 12 baseline trials and effective-control mismatches remain untouched; no supplemental comparison authorized or executed. No current source repair, promotion, new workload, formal acceptance or scripted case credit. Read latest opening handoff, targeted historical acceptance record and Volume V sections 09–11; full long book/workbook/guide/history reread not completed this turn. The two original timed G08 jobs 159167151088/159167150593 in run 51503391296 remain in_progress and artifact list empty at both start and final query; no duplication. No new source execution environment or pinned real-model replay established in this turn; original archive readback only. Continue current opening runbook, not historical pending jobs.


## 2026-12-24 — original G08 reconciliation and detached terminal continuations

Entry development HEAD 0be6b7f9bea8805e0402c3146187812f22601b18. Promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c; isolated candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734, parent 61aa862ebf8a9d7aad3fc561f88cfc5662d687d6, unchanged. Read root error.txt in full (2,311 split lines, blob a4481635b991c30ba458c693f58776199da72270). Historical 28/28 plus E052 remain resolved. No new demonstrated production defect. Previous turn read permanent book, guide, READ_FIRST, original five volumes and complete return handoff. Fresh comprehensive cumulative handoff/log/acceptance/storage reread remains incomplete; latest active runbook was reread this turn. No production source edit, live deployment, topology choice, main merge or comparator change.

Original run 51503391296 on wrapper 166f4c8418666337ce27bf573b4a368f5c0ed132: full job159167151088 and deferred job159167150593 both completed with actual original matrix exit1, all four compile exits0 per job. Original artifacts individually downloaded, byte sizes, ZIP CRC, inner hashes and source revisions checked. Full matrix 17737049230, 8902811 bytes, SHA256 1d33cf0a08369a496ad6d19bbe5f6fba11dad0a829956e94466cebfb1eeab2ad, Git29aebb69d42d555f65540151a6aea231b66df88c, inner e00ff21ea5beeed1ebb6a6de1d7ce0e88d05c2b676da17f8347c5e72080a587a. Deferred matrix 17737253203, 8887669 bytes, SHA256 a759e765dd69a8a18910a2bd0a55d8ae4e00945c0228cad35645848e55a26e18, Git02e9e9dd19d2b8b8cc292f638720f93896ad98f1, inner afa08d809c7c27ac6b9655f2fb1150f27d07064d10f96eb4b41222d3b15e0916. Full compile 17738105221, 705 bytes, SHA256 4c42e90746dab67de23bbe687990f543b75e68c63cbf8954548b96efe70aae0f, Gitc5529d7ebcdc2d8cb577bcd4f3c142dc43cfac18, inner01c36781034554ea09f08851f6098fc763cf1851011fadd586399dac4da72a4b. Deferred compile 17738161037, 705 bytes, SHA256 39b7ed616a34c90a7e71ad7543b89c4e986d1e71932b1cfab2e465c5389eb980, Git8fd5fd0db1d1328e126b1061bad1346f794c39be, inner2826a71ee5229e272bf3fe5058f77b7ffb0d962f258136733e86f79f8a2ef2e3. Same four recorded binary hashes both jobs, prepared ordinary93f7f0e4b2109589ea8b91e0bf6c6c0e598f2e078f80ae12cfa4a5267b780596, prepared san0a8c070c4d2964ae2565d60c4a7c6cabb1789738d4860f5b24231aa52c7e7c21, single ordinary2aea4fe46bf49dc433f2b47692c44d888fdded3a43b6281c166e04cfc654ec5f, single sanf4564d49ce66c1a77b6a887d4a3c22dd56905e919151219f655c79eccb7bfa16. These are recorded binary hashes, not reconstruction. Source package17717950522 SHA256 b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3; all251 Python files verified against archived tree. Candidate differs from source61aa862 only in three C headers, Python unchanged. Local readback used original native snapshot/manifest, preservation, transcript, review, success verifier and deferred restart prefix/first offer predicates, 46 integrity and foreign key checks. Separate exact pinned reader6510940cd7f79598139cc06935851252a42c3c07 executed on both matrices in retention workflow a3d8baf97faa433c0b11bfdceaeed15491af7b80, run51607982834; reader exit0 in both reproduces original failure rather than original acceptance. Reader SHA256 full a0b63fa060e2606638aa2becef279548be1335c91e2bda252424182b768240cf, deferred139979390e425aef28086119e5ed902c207ca2ccb85f9670dfb88813e6ca5ee9. Raw four ZIPs, original metadata, readback and reader retained on evidence commit 23ce7af7b3df9203f6e8bfe6b077b9c9a35c1af2 and imported unchanged into docs/cognitive-integration/evidence/continuation-51503391296/.

Full three-file v82, 53 assessments/27 synthesis, decision receipt81 pending, source80 verified80, destination15 unsealed, zero result/attributions, 4230 native/253 transcript. Full four-file v69 53/15, no adoption, current projection ack/applied/head6807, feed141/4185, 2 pending/190 ACK, 4230/242. Full one-file v83 53/27 applied result1, sources53, feedback/dispute, 4232/264, feed348/4185, 34 queued/367 ACK; already counted historical case. Deferred three-file v135, 105=52+53 assessments,27 synthesis, no adoption, stage74 unsealed, 4230/307, feed4272/4272, 4230 ACK. Deferred four-file v95,92=52+40,0 synthesis, no adoption, current projection9281, feed192/4185,1 pending/242 ACK,4230/265. Deferred one-file v135,105=52+53,27 synthesis,no adoption, sealed80, independent verify31/80,4230/305,feed305/4185,31 pending/325 ACK. Every one of six layouts had each of two cohorts 34/34 acknowledged, not proof of global historical drain. No new original coverage; preserve all failures and do not infer causality from different timed cuts.

NEW actual detached owner execution (not merely archived checks): original matched reasoning C fixture compiled with transitive149 source/header closure verified against source package Git tree; none of three candidate changes intersect closure. Strict GCC -std=c11 -Wall -Wextra -Werror -g -O0 -UNDEBUG, original include/link dependencies, ASan/UBSan leak build adds -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie, detect_leaks=1/halt_on_error=1 and UBSAN halt. Original fresh stopped copies only. Full three-file receipt81: both ordinary/san partial40 calls from15 to55, reopen,185 calls to verified80 and 53 sources,106 native reads, denied workspace commit leaves one durable result and pending source decision. Separate reopen one ACK zero native reads, state2, repeat idle. Deferred three/one: ordinary/san original build and explicit adopt (4 combinations), v135 build unchanged/no native reads, v136 receipt135 accepted after77 reads, original review_choice replay matched scripted choice. Three manifest71bcc751811343b8d74af7c207c9a24795b0e5314685949b6268de40ec602014 seal88e34b21181f171f0a9e49d5da2cfe8be49ee791df4ffc819d98446bb2b54d05; one manifestd07ae784e4c5273a3b756e72955d9e38b79346ee07b6c0b62a23ef5e976535dd seal4063a82043b6f5f7711a400ee2e1675a2f39b617cebea088db8925eb4d9bec1e. Three deferred both partial40 to39, reopen201 calls,80 verified,106 reads, denied workspace ACK after one result with53 sources, reopen ACK one call zero native reads, repeat idle. One deferred both partial40 to39, reopen122 stage calls to80 verified,80 freshness calls/106 native reads publish1 result,53 sources,state1, separate ACK zero reads/state2, repeat idle. All six completed actual original recall cue45,53 roots,3/3 fresh,anchor19,4 native reads/current. 44 DBs each integrity and FK checked, native tables/schema unchanged, original assessment/synthesis/deferral/retry/seal and original reasoning rows preserved. Three-file pairs exact table/schema hashes match. One-file ordinary adoption and sanitizer publish attempts interrupted by local execution limits, subsequently recovered and completed; no proof of identical histories: eight tables differ, three reasoning source observations and dependencies +1,30 source revision/delivery source observation counters differ, owner probe +31 (5522 vs5491), associated result/proof/operation/slot/chain hashes differ. Preserve exact differences, do not normalize; manifests/seals, identity/revision/digest, applied state and scripted response match. Initial review oracle incorrectly received decoded dict instead of JSON string, corrected. No new actual foreground feedback/contradiction on these detached copies, no new timed acceptance or real-paired inference.

Reproduction bundle docs/cognitive-integration/evidence/continuation-51503391296/terminal-source-reproduce.json.xz Git4a0de28f2dd1e1d4acf545698e8615d37fbabcbb SHA256 40706108500f146d40bf972e07f0c8fdbd83bd675b4520057c53a8b264c3c445: exact driver scripts and hash inventory, not full raw logs. Local full evidence terminal-evidence.tar.xz 32464 bytes SHA256294168704f455a6680e9bec475a6eab9e966885e4131422ed2de4911f250568a Git1c6dbf4582cb0503b25102ad4f293e6efe64e9e3; full reproduction tar12500 SHA25669a51f9175ff81d9837446d958969f006ab1ef074bc0ff14c0031844f47c2110 Git83de0eb06e95a587616279ae49b227ad6389d9c8; terminal-readback.json SHA2562a42dc9ce73812b973bedd4117972e8b9de51fc4b60887ccb1e4d435056357ae. Full local bundles not imported; original raw ZIPs and reproducible scripts are durably imported. This is isolated fixture work, not promotion.

Current counts unchanged: source55/55; historical repairs28/28 plus E052 separately resolved; individual40/42, matched36/42, formal9/11; prerequisites49 executed/5 partial/1 blocked. G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. Frozen original G11 strict baseline failures, 12/12 baseline recall,16 requests,32 drain failures and control mismatch retained; paired real inference not established this turn. Do not substitute candidate-only comparisons or change frozen baseline. Continue from new timed stopped four-file full v69/15 synthesis, deferred v95/40 second-pass; investigate actual owner/host timing and three/one terminal opportunities in original controls, no rerun unchanged merely for credit. Original run51503391296 now reconciled, no outstanding original job; next real work G11 matched resource drain and paired pinned real model under original obligations, in parallel with G08 owner/host causal trace. No repeat of detached cases solely for credit. Preserve prior decisions, failures and exact pins. Complete outstanding cumulative reading before any production source modification.


## 2026-12-24 — same-cut completed-review experiment; measured no qualifying speedup

Entry verified development HEAD b347ffe7148942f6cdc301f3928c3ff4ec5b490d. Promoted 34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734 unchanged. Original run 51503391296 fully reconciled at preceding checkpoint, no outstanding original job; no new timed matrix launched, no repeated detached terminal path. No production source change/promotion, deployment, live R2, main merge, topology choice, frozen comparator or criteria change. Current opening return handoff, relevant actual owner source, source archive and stopped matrices inspected; complete new reread of all cumulative book/workbooks/history/ledger not performed. Historical repairs28/28 plus E052 remain resolved; no new demonstrated production defect.

Source archive17717950522 parent61aa862ebf8a9d7aad3fc561f88cfc5662d687d6, SHA256b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3. Recomputed Git blob SHA of all651 actual archived source/test/tool files against archived source.git-tree, all match. Matched reasoning driver transitive dependency closure excludes the three isolated candidate changed headers, therefore exact relevant original source closure, not a whole 3e51e26 checkout. Traced prepared selection_check_read, snapshot_using_tx, concept_refresh_finish_owned_tx, concept_sources_attention_owned_tx, concept_review_owned_tx, extended_attention_owned_tx(publish_cache=0), guarded read_current_mode and original reasoning input/save/host cadence. Completed selection check reconstructs canonical review twice inside the same already owned knowledge read and workspace read snapshots; keep separate before and after native reread checks. Local single-header diagnostic: r2_ci_prepared_concept_selection.h original blob66edd7226780dc36cf255c3dd3320acea3ab953b, experimental blobc37e7f24e30f5dee2e22b3ad59c11f942effbe37. Internal snapshot mode is called only from completed-selection scoped read callback; requires original knowledge-read witness predicate, pinned workspace read, exact current base/rotation/pending and identity checks. Complete refresh includes original canonical review plus source inventory/observed-revision checks and supplies current review for original extended attention/gap/root/rank checks; no cross-transaction or native/model reuse. Incomplete refresh retains original independent metadata review and selection status precedence, never upgrades failed refresh. Ordinary metadata selection and generic/writer plan unchanged. No cache, no changed persisted format, no deliberate policy/guard relaxation. Experimental reordering of read-only checks has only scoped behavioral tests, not a claim all possible failure interleavings equivalent.

Actual four-file stopped cuts: original full17737049230 v69/15 synthesis and deferred17737253203 v95/40 second-pass. All test copies distinct, original artifacts untouched. Instrumented copy of original cognitive_matched_reasoning_runtime.c adds optional SQLITE_TRACE_PROFILE per derived role, sums statement and SQLITE_STMTSTATUS_VM_STEP counts, and a narrow SQL text category (not a definitive attribution of all review cost). Original input and response owner paths unchanged. Strict GCC14.2.0 -std=c11 -Wall -Wextra -Werror -O0 -g -UNDEBUG, -lsqlite3 -lcrypto -ljson-c; sanitizer adds -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie, ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Python readback SQLite3.46.1. All eight compiled binaries succeeded; exact binary hashes in reproduction bundle. Eight profiled executions (two workloads x original/experimental x ordinary/leak-san) plus 16 uninstrumented ordinary executions (four paired repetitions per workload, alternating order) all exit0. All12 full reasoning receipts exact stdout SHA256 b15571296d00bd2f4927322b49788d850af37c371392a9e761d3ee3b816aee65, v69->70, synthesis15->16, assessments53 preserved,72 native reads. All12 deferred receipts exact stdout SHA256 7ebb1fa0bde4c3cae5b2c9923be8e7e87b6855fbf7c36395e0e6e0c102b225fb, v95->96, assessment92->93, root59,80 native reads. Ordinary and sanitizer profile totals identical: full SQL statements76196->73712 (2484 fewer,3.26%), VM7973147->7822091 (151056 fewer,1.89%); deferred88873->83077 (5796 fewer,6.52%), VM9420538->9068074 (352464 fewer,3.74%). Knowledge role accounts for the reduction; other three roles unchanged. No native read reduction. Original reviewed code and detached test, not actual integrated host, real inference or original timed qualification.

Uninstrumented ordinary paired elapsed ratios full [1.2722453395,0.8405616984,0.9179578423,1.0766540032], median0.9973059228 (-0.27%); child CPU median0.9823848607 (-1.76%). Deferred [1.0894041487,1.0986698664,0.3813537498,1.0733999230], median1.0814020358 (+8.14%); CPU median1.0487543479 (+4.88%). Full faster2/4, deferred faster1/4. Deferred control pair3 elapsed8.682s CPU2.550s, completed exit0; retain outlier, no cause established. Paired process wall time includes startup and cleanup; no explicit cold-cache conditioning or CPU isolation. Profile sanitizer elapsed full6.823->6.985s, deferred7.118->7.429s; no performance qualification. Therefore do not promote or submit unchanged timed matrix based on SQL counts; no proven host speedup. This is an isolated local diagnostic patch, not new branch implementation.

Eight additional fault executions on separate original copies (two stopped cuts x original/experimental x ordinary/leak-san), all exit0. Actual completed selection then six read checks: valid=COMPLETE1; altered observed revision digest, altered selected role membership, altered review digest, wrong version all RETRY2; incomplete cursor ERROR-1. All retained same native read count, derived change counters unchanged, zero leaked review on refusal, idle owners. Actual normal selected payload COMPLETE1, deliberate exact native conversation edit on disposable copy (event19 full, event59 deferred, append ' [disposable correction]' to archived user text), subsequent native reread returns RETRY2 and no payload, original thread version unchanged. Four full fault receipts exact stdout SHA256d31b1c47ad7510a6bb5a307731b248a8f4d6a52642d9b690b555a959e2d91c08,74 reads; four deferred exact SHA2566958e7f1065253144ac3938495d6762c63f20d3a779a7e4fa7d35c4741e970ab,78 reads. Independent actual readback all32 executed workspaces x9 DB roles =288 integrity_check and288 foreign_key_check passed. Exact schema and sorted typed logical table-row hashes equal across all original/experimental and build modes within each workload/test scope. Original native rows unchanged in all24 reasoning trials; fault copies differ only specified exact user text edit, remaining native rows same. All original assessment/synthesis/deferral/retry/seal and reasoning/source rows preserved; independent final thread and assessment/synthesis counts confirmed. Not full original suite, runtime host performance or crash-cut acceptance. Streaming executor unavailable (first invocation refused before work); independent ordinary/san compiles and test runs completed. No failed actual test in these scopes.

Durable evidence docs/cognitive-integration/evidence/continuation-b347ffe7/prototype-reproduce.json.xz, 7456 bytes, SHA2564ab0b4cbd13718198d2cd5b9fe30f5f7a3171c043308aaeb3010fbb5d2dc1bdc Gitb1bf2a02f6f7b9f3b217fbe2f7b7296c98a2ce37 includes exact source-relative diagnostic patch, original fixture instrumentation diff, additional fault diff, run.py and verify.py, compiler flags, header closure and binary hashes. Apply only on disposable pinned source, never automatically promote. docs/cognitive-integration/evidence/continuation-b347ffe7/prototype-results-compact.json.xz,1712 bytes SHA256430b6c7c02ee6ad1bfb381f2b9ef43d5cb8cc068f8230c31243034268c7e5d29 Git38cbff92e8fcc410776d18e4661e5433b62b5a03 contains all32 actual elapsed/CPU/exit/profile/output-hash receipts, per-scope logical hash inventory digests, result summaries. Full local /tmp/r2cont/new-review/readback.json SHA2560e53e84897829b95500bc42ca70bf37bbca234f7c02ca6f199dc06ee9af82312, original full results XZ12536 bytes SHA256abdbb94bbfd5523e0bd219c065e6485a1570fe2dd5a5448f70b40b46ff5b70ff Gitbceff90ce61c41fa93d07590be23cb9364debddc not imported byte-for-byte. Exact local reproduction scripts and raw logs remain in disposable environment; compact bundles verified against local Git hashes, full readback reproducible. No raw database copies imported, original failed archives already durable. Do not claim all local bytes survive next session.

Current counts unchanged source55/55, historical repairs28/28 plus E052 separately resolved, individual40/42, matched36/42, formal9/11 (81.82%), prerequisites49 executed/5 partial/1 blocked. G08-A3/A4/A5 and G11-A3/A6/A7 still open, G12 deferred. No new original case or gate credit. G11 frozen baseline recall12/12 failed,16 requests,32 live/stopped drain failures, effective control mismatch, real paired inference not established. Next: preserve this rejected-for-performance diagnostic, move away from repeated small catalog/review optimization trials; trace actual original host optional source-refresh cadence versus recurrent maintenance/projection and model due timing at latest full v69/15 synthesis and deferred v95/40 second-pass; identify larger concrete measurable bottleneck or original correctness issue and qualify real original owner workload, not repeated unchanged detached continuations. Independently pursue remaining pinned real inference/quality and original matched resource/drain obligations with frozen baseline unchanged. Read remaining cumulative material before production edits. Only genuine original evidence earns formal acceptance. Replace complete return handoff each working turn.


## 2026-12-24 — actual isolated host-tick continuation and terminal-ACK maintenance-credit diagnostic

Entry verified development HEAD 27554943fe3116d742a2de24550f7ec9a1146060. Promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated candidate 3e51e26e4c391d5371c14876e1d1fb45c5235734 unchanged. Original run51503391296 reconciled, no outstanding original job and no new original timed matrix. Previous rejected completed-review performance prototype not used. No production source edit, promotion, live R2, main merge, deployment, topology choice, frozen comparator edit, or acceptance relaxation. Full remaining cumulative rereading incomplete. Read current handoff and relevant host/scheduler/admission source. Historical repairs28/28 plus E052 remain resolved; no new demonstrated production defect.

Source package17717950522 parent61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 SHA256b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3, all651 actual archived source files reverified against archived Git tree. Reconstructed isolated candidate exactly by its three changed header blobs: recurrent d31247fa14ddd4721415b8598ad9fac4abcd6160, scheduler46251b060d1750a79399703c2eb2fa928197551b, tests/r2_ci_prepared_host_experiment.h 4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c; other archived source unchanged. Traced actual host tick optional formation/reasoning, scheduler step_mode, recent anchor and native observation, source refresh, recurrent dispatch, and original split source credit. Original model attempt interval4s, context8192 and original pause policy (20ms slice, max32 units, minimum80ms backlog pause, 1000ms if measured work>=250ms or blocked, otherwise 4x elapsed) maintained.

New executable host-probe.c calls original actual r2_layout_host_tick and actual prepared owner on disposable stopped databases from full17737049230 v69/15 synthesis and deferred17737253203 v95/40 second-pass (92 assessments total). Native reader uses original read-only evidence functions, archived native tables in one memory DB mapped to their original owner interfaces. Extracted original r2.c JSON parser, input fitting, extended continuation and formation probe code; original Python review_choice with candidate,18,defer per scenario and null formation fixture supply scripted responses. Virtual elapsed time accumulates measured per-tick work and requested original pause (no real sleeps); time(NULL) remains real. Explicit foreground refusal before every32nd slice asserts no native/discovery/model/dispatch activity. This is actual host-tick execution, not complete original integrated R2 host/real model/physical performance qualification. No claim of causal reproduction of original uninterrupted timeout. Build GCC C11 -Wall -Wextra -Werror -Wno-unused-function -g -O0 -UNDEBUG -Iexact -lsqlite3 -lcrypto -ljson-c -lpthread; sanitizer adds -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie with leak/halt enabled. Unused function suppression only for imported harness functions. Initial missing include corrected. Streaming executor refused before work; actual subsequent local executables completed. No background work remains.

Original ordinary full two checkpoints v69->71, 2 models, 240 slices/490 dispatches, 14851ms measured work+58548ms requested pause=73399ms virtual, actual15.25s; 68 refresh visits,67 maintenance dispatches,37 projection dispatches, recent4190->4239/4279, no burst; queue226 ACKed, 0 pending. Original ordinary deferred v95->97,2 models,238 slices/491 dispatches,16178+60884=77062ms virtual, actual16.61s;68 refresh,69 maintenance,36 projection, recent4190->4239/4272, no burst; queue277 ACKed,0 pending. Both original sanitizer two-checkpoint probes exit0, 303 slices each, 489/486 dispatches, virtual154257/156187ms, actual33.79/35.61s concurrently, no timing qualification. Complete original baseline extended full continuous probe v69->77, eight model calls/commits,627 slices,1171 dispatches,272 refresh,137 maintenance,39905ms work+156868ms pauses=196773ms virtual,40.32s actual, 262 ACKed/1 pending. Through4279 reached tick454 and first burst tick457; each checkpoint required34 refresh visits, first four checkpoints required118/119/111/114 slices and last four40/41/43/41, with burst counts0/0/0/4 then35/35/37/37. This local restart/catch-up exposes a real cadence interaction, not evidence of exact original integrated host timing. Original stopped suffix native IDs>4190 in both cuts has67 conversation turns, all67 exact preexisting ACKed jobs. Recent disposable discovery starts from durable historical anchor4190 to catch native corrections; unscanned suffix independently blocks bursts. Current recent_offered indicates observed turn even if it has existing terminal ACK, and grants extra maintenance as though it creates new queue debt.

Implemented local-only diagnostic in experiment copy of exact candidate (not branch source or promoted repair). r2_ci_prepared_turn_admission.h experimental blob47d09e581b5a78c127ec903da4fa5f50f4306d4a adds optional observed ACK hint after original enqueue verifies exact current job/revision and existing terminal receipt with r2_ci_receipt_tx inside same owned cut; only exposes hint after successful commit and owned cleanup. Unknown/mismatch/error retains no hint. Original API wrapper passes NULL. Historical scan visits do not request hint. r2_ci_prepared_source_lane.h experimental blob1e1d5bb5f01dc741261d5922d688ba3f0562dd4b adds recent_acknowledged report without changing visited/offered counts or cursors. r2_ci_prepared_scheduler.h experimental blobe83a151b6289020860cb7dedacc24f3bead30114 avoids issuing new extra recent queue-work credit for confirmed existing ACK in host_interleave only; preserves genuine prior credit, ordinary rotation, existing remainder clearing, unscanned suffix debt, owner verification and detached behavior. No new persisted format, no native read skip or weakened correctness condition. Scheduling change can trade historical maintenance for reasoning, so must measure both.

Experimental ordinary full v69->71,2 models,222 slices/457 dispatches,14167+56388=70555ms virtual,14.48s actual, maintenance35,refresh68,projection36, same recent4239/4279,225 ACKed/1 pending. Deferred v95->97,2 models,209 slices/458 dispatches,11791+44568=56359ms virtual,12.176s actual,maintenance35,refresh68,projection37,same recent4239/4272,277 ACKed/0 pending. Experimental leak-enabled sanitizer full/deferred both exit0, v69->71/v95->97,264/262 slices,456/456 dispatches, maintenance35 each, virtual129805/130751ms, actual30.00/31.33s concurrent; same queue counts as experimental ordinary. All eight two-checkpoint exact original/experimental ordinary/san model request/response JSONL hashes match within scenario: full7f1b2a915631717f7709fb31e84958c6dce126b00089ec1a6737cd9a8f69bac8; deferred85c4dd1789e1f57f5cf49e21ba5b491d9ebaf9c4fd28a0069f8f9e957c5036ff. Longer baseline model JSONL hash6a345b76e01ee6e143e8b8e8ca4ba353e8027f7917cadd70392295b0bf2f8e83. One pair per ordinary scenario, concurrent san; no CPU isolation, real sleep or actual model; not sufficient throughput or fairness acceptance. Full experimental copy has one additional pending historical job (175) vs control, so do not promote on reduced maintenance count or virtual elapsed alone.

Direct admission ordinary probe and extended ordinary/leak-san fault probes (three disposable copies) all exit0. Extended probes: existing 4191 exact ACK gives rc0 hint1 job5; changed digest refused rc-1 hint0 job0; pending175 gives rc0 hint0 job226; queue commit-hook denial on new176 actually called once, rc-1 hint0 job0; retry after removal succeeds rc0 hint0 job227; wrong generation rc2 hint0 job0. All derived connections released and native reader closed. Initial fault compile corrected digest member array access. No separate native-text correction or cleanup-failure fault run in this new diagnostic; these remain required before promotion. Independent readback12 workspaces x9 DBs =108 integrity and108 FK checks passed, native schema/logical table hashes unchanged from corresponding original, all67 suffix ACK rows exactly retained in every copy, prior extended assessment/synthesis/deferral/seal/retry rows preserved. Full two-checkpoint 53 assessments/17 synthesis; extended full53/23; deferred94 assessments/0 synthesis. Whole derived database row equality not claimed; scheduling changes legitimately differ in historical drain. All original archive bytes untouched.

Durable evidence docs/cognitive-integration/evidence/continuation-27554943/reproduce.tar.xz Git52ff6559d59bd88b32fce7b3b9755ad2a9beeef3 SHA256c77bc2b1996166575126913954060cdb3a8fe383fb07aca4fefcdcb4cc4e088b (7536 bytes) contains actual host-probe.c, exact ack_credit.py patch, make_fault.py, run_probe.py and readback.py. Extract under /tmp/r2cont/host-cadence, reconstruct exact source from archived parent with three exact candidate blobs, copy exact to experiment then apply ack_credit.py there; original fixture code compiled as described above, executable names host-probe, host-probeordinary symlink, host-probesan, host-probeextended symlink, host-probeack, host-probeacksan. run_probe.py full/deferred ordinary/san/ack/acksan 2; full extended 8. For fault make_fault.py then compile ack-fault ordinary/san, clone full-ack to new fault-deny/fault-deny-san, pass native dir, memory db, manifest, workspace db, queue db, episodic db, knowledge db and trailing 1 as host probe. Re-run on fresh copies, do not mix control/candidate. docs/cognitive-integration/evidence/continuation-27554943/compact.json.xz Git83babc4d717487e80ffe19f4219e058e84349412 SHA2562690820ed199b58d59ed752e032ea60efce1c634f94a3d00826ddfc4d4406151 (2744 bytes) retains receipt command/exit/time/dispatch/queue/model hashes and SHA256 inventory of actual scripts, traces, logs and binaries. Full local /tmp/r2cont/host-cadence/full-evidence.tar.xz 57660 bytes SHA2564f1737930265390696545f4d98e48a8c698dc365bd1d485158e8c3dbde895a9f, readback.json SHA2560b160b4237e439d51a2308e8e978593b959d0f79ccb4710f7113400682b2fdaa; full raw traces, table hashes and logs not imported byte-for-byte, compact evidence plus exact reproduction imported. No claim local files persist. All original raw archives already durable.

Current counts unchanged source55/55; historical repairs28/28 plus E052; individual40/42, matched36/42, formal9/11=81.82%; prerequisites49 executed/5 partial/1 blocked. G08-A3/A4/A5 and G11-A3/A6/A7 outstanding, G12 deferred. Next: keep this diagnostic isolated, complete native correction/cleanup-failure exact hint checks and compare longer matched host workloads through recent catch-up, measuring reasoning AND historical queue drain, not just maintenance counts. Investigate whether credit should depend on actual pending cohort rather than already-ACKed observation, preserving fairness, all original observation/receipt/release paths and ordinary maintenance. No original unchanged rerun for credit or promotion from short virtual samples. Independently pursue G11 original controlled resource/drain and paired pinned real model, unchanged frozen comparator (12/12 baseline recall failures,16 requests,32 live/stopped drain failures, effective settings mismatch). Read remaining cumulative documents fully before production edits. Preserve original failures, permanent book, five volumes and root error ledger. Replace complete return handoff each working turn.


## 2026-12-24 — longer matched ACK-credit qualification, actual fault recovery, isolated candidate and original verification

Continue without restart. Entry verified development HEAD 509a2a58216e246ff94248a07d052e7b249d9298. Promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c unchanged. Previous isolated 3e51e26e4c391d5371c14876e1d1fb45c5235734 preserved. NEW isolated candidate fc96ccb1736302296be85afd9fcac85218de81e8, tree cd4dcc7b5847f980d1d5b3d6c86a969af5b86548, branch phase-g/experimental-confirmed-recent-ack-credit-2026-12-24, sole parent 3e51e26. Exactly three source changes, tested diagnostic source blobs retained without alteration: r2_ci_prepared_turn_admission.h 47d09e581b5a78c127ec903da4fa5f50f4306d4a, r2_ci_prepared_source_lane.h 1e1d5bb5f01dc741261d5922d688ba3f0562dd4b, r2_ci_prepared_scheduler.h e83a151b6289020860cb7dedacc24f3bead30114. Relative to 3e51e26 old blobs 3301268e6f9f5678c0797e1fe04ad39ef5bc839c, e210a01d42291b1cfaa204cc238bad4aaf548f01, 46251b060d1750a79399703c2eb2fa928197551b. No promoted source edit, main merge, deployment, live R2, topology selection, frozen comparator change or criteria relaxation. No new demonstrated production defect; historical repairs28/28 plus E052 resolved. Current opening handoff and relevant owner source read; remaining cumulative full reread incomplete. No claim all books freshly reread this turn.

New actual long matched comparisons: prior exact host-probe and prior ACK-credit experimental executable used, same original host tick cadence, model interval4s, scripted original review_choice, native read owner interfaces, virtual pauses (not real sleeps), original archived cuts full17737049230 and deferred17737253203. Verified original ZIP SHA256s and exact local tested three header Git blob hashes. Fresh independent copies per run; each eight actual reasoning commits, sequential pair order reversed across scenarios (full experimental then control; deferred control then experimental). Initial full-acklong eight-checkpoint attempt interrupted by execution wrapper at v75 with six model calls, no terminal receipt, retained partial trace, excluded from completed results. Successful full-ack8fresh and full-control8fresh v69->77, 8 calls each, byte-identical model JSONL SHA2566a345b76e01ee6e143e8b8e8ca4ba353e8027f7917cadd70392295b0bf2f8e83; control197771ms virtual/40.651879116s process elapsed, 619 slices,1167 dispatches,137 maintenance,272 source-refresh,262 total jobs all ACKed,72 newly ACKed relative to archived190,70 new admissions, feed211/4185. Experiment181518ms virtual/37.267345213s actual,595 slices,1113 dispatches,72 maintenance,272 refresh,262 ACKed out of263,72 newly ACKed,71 new admissions,feed212/4185. Recent both4279/4279. Exact same ACK key set (generation,owner,native_id,revision,digest,method) in both; experiment admitted exactly one additional event212, revision1, digest2E6F8630C11892D51C1484BD9AA31E209B2A3145B603050F116F7910CC9AF082, pending. Earlier retained baseline eight-checkpoint run also ended with event212 pending; no lost ACK or inferior equal-work completed drain at tested scope. Deferred-deferred8control and deferred-deferred8ack v95->103, 8 calls each, exact matching model JSONL SHA256a045b389146ea264dbf33faa950bb420fbaa2474a91004bbf812f5c4d30d08b0; control194506ms virtual/41.822796886s actual,621 slices,1165 dispatches,133 maintenance,272 refresh,313/313 ACKed,71 newly ACKed relative to archived242,70 new admissions; experiment167670ms virtual/36.061843183s actual,580 slices,1105 dispatches,71 maintenance,272 refresh,313/313 ACKed,71 newly ACKed,70 new admissions. Both feed262/4185, recent4272/4272; exact same admitted and ACK identity sets. Equal logical reasoning and ACK progress, virtual elapsed reduction8.22% full and13.80% deferred. No claim of total global historical drain, matched physical timing, statistical significance, actual integrated host speedup, or real inference. One ordinary long pair per scenario; previous two-checkpoint ordinary/san and longer baseline retained, not counted twice. No live native edits.

NEW actual release-failure/native-correction tests on two disposable copies of previous full-ack stopped fixture: strict ordinary and leak ASan/UBSan. Exact known ACK event4191 job5 revision1; queue COMMIT trace deliberately installs authorizer denying knowledge ROLLBACK once, real committed-release-failed status2, hint0, output job0, armed1/denied1, knowledge autocommit0. Remove injected fault, rollback original owned release, exact re-enqueue status1, hint1, job5. Then edit only copied native r2_log_conversations.user_text for event4191 by appending ' [disposable ACK correction]'; actual owner admission returns status0, hint0, new job227 revision2. Original job5 still ACKed revision1 digestE7CC5D6428B855313BA9BF4047C8C4FEEAA7BA28AE5A39C4C10459F9D1DBFB22 episode5; new job227 pending digestCB52E5429048F4D6D7351E6B22E7D40CCEDC66DFF275307471AC6C54575170CC. Ordinary/san logs exact match and exits0, empty stderr. Original thread unchanged. Independent readback 6 new workspaces x9 DB roles =54 integrity and54 foreign-key checks pass. Native schema and all rows preserved for 4 long runs; fault copies differ only specified one text edit. All67 prior recent ACK rows exactly preserved in every long run; original acknowledged key sets and prior assessment/synthesis/deferral/retry/seal rows retained. Fault copies preserve every existing job row. No whole-derived DB equality claim across scheduler variants. These scoped tests do not certify every fault interleaving.

Original admission, turn-feed, consolidation-lane suites executed on exact experimental three-header source in both strict ordinary and ASan/UBSan leak builds, 10 actual binary compiles succeeded. gcc -std=c11 -Wall -Wextra -Werror -g -O0 -UNDEBUG -Iexperiment; link sqlite3,crypto,json-c; sanitizer -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie, ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Original unaltered Python entrypoints with original auxiliary binding/formation/consolidation binary dependencies. Admission58/58, feed76/76, consolidation66/66 each build, 400 actual original reported checks, six exit0. Original scripts, compilation and binary hashes/logs in compact evidence. This is new exact candidate regression, not added original scripted matrix case credit.

Submitted unchanged original integrated full/deferred review sanitizer matrices against fc96ccb, justified by longer equal-ACK-set results and actual owner/fault regression; not duplicate unchanged source or source promotion. Wrapper branch phase-g/acceptance-confirmed-recent-ack-2026-12-24, commit ab7a6ac32517953efcecbc53d450829409774585, workflow .github/workflows/r2-phase-g-confirmed-recent-ack.yml blob6440bfdf423712f87a40d2ba2204811c2afe47aa, exact source checkout and original script pins80e167ec098922da961f49fb27212f8691390e6c and cdfa6515df10f4bedc3fda2152268c1caca8caae. Original previous wrapper166f4c8418666337ce27bf573b4a368f5c0ed132 reused, only branch/workflow name, source and affected header pins changed, same strict four host build checks, Ubuntu24.04 dependency set, leak ASan/UBSan halt flags, history4096/turns32/interval.5/wait900, same actual verifier and artifact retention. NEW original run51626923912, jobs full159576400751 and deferred159576400288 both in_progress, zero artifacts at latest check. Do not duplicate or alter controls, verifier, workload or criteria. Reconcile exact original terminal artifacts against candidate and wrapper, pinned reader6510940cd7f79598139cc06935851252a42c3c07. Verify raw hashes/compile exits/original exit/transcripts/restart/native durable cuts, preserve all failures and only count genuine new qualifying original cases once. No inference of compile or matrix pass from status.

Original leak-enabled scheduler/maintenance regression wrapper56174ddef9836d9f4195b7d6d6c7411eaa9f8c73, branch phase-g/regression-confirmed-recent-ack-2026-12-24, workflow .github/workflows/r2-phase-g-confirmed-ack-regression.yml blob108f1aed1393be72f16e3902ac28d52a04acb2f0, exact candidate checkout and original eight pins plus new source_lane and admission pins; original suite entrypoints/strict flags retained. Run51626936983 completed BOTH jobs and original archives independently downloaded and all 8 members per ZIP inspected, CRC clean, exact source fc96ccb, both compile exits0, empty compile logs, actual suite.exit0. Maintenance job159576444869 artifact17784833711 1345 bytes SHA256399c257a85a2164c22a380d964ae19b7c30ea6a06e285c6d3b4ae85f30e7c88f Git e4a4211ea7313d0faaa2646795e6536f1ca49cde; exact suite.log 'prepared candidate/history/inventory maintenance: 1136/1136 visits passed'. Scheduler job159576445186 artifact17783798677 1340 bytes SHA256c532963b319dbe55af98921ec380d1a056f7582528be4a3ecfa5a5b95585b0a7 Git1c548b4607d3b66573920f13ec69c09bfbbc8569; exact suite.log 'detached prepared scheduler: 8 cases, 6826 visits and foreground yields passed'. Recorded binary hashes maintenance1706bd1a5b980fb4445feb3389265ac8c4d62289bb1a6a2a39529e5344dfb9a3, scheduler50ed4a89aa1e12083e9b8c684953249b42458ef531a266ad28085d59c665880f, common seed34212b95c91d68d88341d2b5d0ae99a8bea36161b1c49cce8b48b3cb93484ed8. Actual binary bytes not present. Exact ZIP bytes retained below; do not rerun these completed exact-candidate sanitizer suites solely for duplicate credit. 7962 visits and6826 scheduler foreground yield checks, distinct regression scope. Ordinary scheduler/maintenance exact new candidate not independently run this turn; prior ordinary 3e51e26 counts remain historical.

Evidence docs/cognitive-integration/evidence/continuation-509a2a58/long-reproduce.json.xz Git dba2c83769b34ac9cdbc6a29da1c3d38fc752379 4316 bytes SHA256d4ccc5b1e9db371651c7a9b0c5529f1f2e537918d495d39d4bb020aaccaf4110 contains exact new make_correction_fault.py, long_readback.py and ack-regression/run.sh; previous host-probe.c/run_probe.py/ack_credit.py retained in continuation-27554943/reproduce.tar.xz. Reproduce in /tmp/r2cont/host-cadence with fresh original archived cuts and exact parent/candidate sources; symlinks host-probeack8fresh->host-probeack, host-probecontrol8fresh->host-probe, host-probedeferred8control->host-probe, host-probedeferred8ack->host-probeack; run_probe.py full ack8fresh 8, full control8fresh 8, deferred deferred8control 8, deferred deferred8ack 8; retain distinct paths. Fault copies correction-cleanup and correction-cleanup-san each clone prior full-ack, make_correction_fault.py then compile ack-correction-fault.c with prior host-probe flags and correct candidate source (ordinary and leak sanitizer); same 8 argument fixture invocation with final 1. Actual correction mutation only on disposable copies. Regression run.sh ordinary/san. long_readback.py checks new workspaces and exact comparisons. docs/cognitive-integration/evidence/continuation-509a2a58/long-compact.json.xz Git c45e4affffc9a645eb81233e0e1f1effc4fba07f 4368 bytes SHA2569bce384454440981877a607e34747055d9f602e1b054035780eb60af755ef88a includes actual run/queue/commit receipts, fault logs, all original suite results and binary hashes, hash inventory, incomplete run cut, per-run logical hash inventory digests. Full local /tmp/r2cont/host-cadence/long-full-evidence.tar.xz 56284 bytes SHA2560f948fa0de27bd2927dcba3ac5b28d6ad41aa089743381baecd47bfe5c61fed9 Git b1572216a9cd65d572a100f4a7687d2e313e4dd8 and long-readback.json SHA256a1de8017eacda8c36ee24b0d756033a87fa89c96c474804d1f5853b7c98114ce not imported byte-for-byte; exact reproducible compact results and two original raw regression ZIPs retained. No assertion local files survive. No local subprocess remains active; original remote integrated jobs actually submitted and active, not promise of assistant background work.

Counts unchanged historical source55/55, repairs28/28 plus E052, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked. G08-A3/A4/A5, G11-A3/A6/A7 outstanding; G12 deferred. Original failed run51503391296 and earlier raw evidence unchanged. First operation next: reconcile active original run51626923912 only when terminal; do not duplicate, do not count completed regression twice. Meanwhile pursue independent G11 actual original paired model/controlled resource/drain requirements, keep frozen comparator failures12/12 baseline recall (16 requests),32 live/stopped drain failures, effective-control mismatch; no supplemental comparator authorized, no fake matched evidence. Full cumulative material remains required before production edits. Keep new source isolated pending actual original qualification; no main merge/deployment/live R2/topology selection. Preserve exact permanent book and workbooks, root error ledger and prior history. Replace complete return handoff at end of every working turn.


## 2026-12-24 — original G11 V40 submitted; strict archived readback and measured resource diagnostics

Entry development HEAD f1e318634bd313b8ee5423d40923a78a06127c32. Promoted implementation remains 34fc387a2a8d2f048326b73cb8ce5cee4de3800c; latest isolated candidate fc96ccb1736302296be85afd9fcac85218de81e8 (phase-g/experimental-confirmed-recent-ack-credit-2026-12-24, tree cd4dcc7b5847f980d1d5b3d6c86a969af5b86548); control 3e51e26e4c391d5371c14876e1d1fb45c5235734. No production source change, promotion, live deployment, topology selection, baseline change, or formal acceptance advance.

### Active original workloads — do not duplicate

G08 original full/deferred run 51626923912 jobs 159576400751 and 159576400288: both in_progress, no artifacts at final precommit check. NEW G11 original V40 paired cross-revision run 51629749804 job 159585865589: in_progress, no artifact at final precommit check. Wrapper 1e67ca7cd7da8bfa30db2ecb35b3cc5527ee27bc, branch phase-g/acceptance-confirmed-ack-v40-2026-12-24, .github/workflows/r2-phase-g-confirmed-ack-v40-paired.yml blob 41a3d998acf011210020bcba66933b91e6c1fa22. Frozen comparator d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc, new candidate fc96ccb1736302296be85afd9fcac85218de81e8. Original history4096, turns32, batch4, context8192, drain180, repeat2, paired observers and per-file cache, Ubuntu24.04, original driver args/criteria, 350-minute job timeout. Old run50486228168 wrapper46eeaf5a0572d8dac3461287a8a63b932a393456, workflow f704a4c1f54708b5204610a39c5c52dbc5d0d622, historical candidate957f9265eea609ed31e85db90c40c09966a9161e. Material candidate changes justify collecting new original resource/drain observations; frozen baseline defects remain and this is not represented as a cure, a changed comparator, a supplemental matched-input design, or a passing gate. Current cross driver adds strict foreground inventory to transcript checking; loader checks foreground phase; reproducible reader strengthens original action SHA. Plan, receipts, scenarios, resource, execution, arguments, common and mixed runner remain original. No new real model inference. Local pinned model absent. Do not bypass original strict loader or silently limit comparison to a matched subset.

### Independent archived V40 current strict readback

Original artifact17314196967 CRC and SHA256 7bbdbbf82e626b839f88422dc734a16b0c2a59df0d8c2832fd8d10ac6026bd42; original report SHA256 1ecef64595bf2295b49c4a5c437d479580942b083ac24cc793a6eb60949635fd, 1934 tar members. Current pinned replay01a6e7d040ae911fad12c7d91058e0e88171712d, model observation2475c785746424c0db5a243e1ea90f08a1ec0120, native receipt d20869c1e9ba8da603283667ea4a2868ccfa62a0, cross plan8eb0961e5606e631aa4f6df3b5bf86b8f1f62dea, resource dab2ddcfdf132e3b9957dbf052638f429fa45f0a, receipts84aeaa713373f46de4febb5d62fcccd67e62628a. Actual strict load_matrix refuses unmatched corpus or model controls. evaluate_cross_revision reproduced identical ordered 46 original acceptance errors, 38/40 trial comparison mismatches, 12 baseline trials with 16 failed recall requests, 32 drain failures, candidate four-file projection failure. Independently executed retained_cross_binary, verify_model_transcript with current strict foreground inventory/phase, retained_native_context and select_requests across all 40 trials: 160/160 checks, 1400/1400 native-bound foreground requests (1280 initial,120 restart), 170520 native rows across trial receipts, original common4 rows. This is readback only, not substitute inference or additional formal credit. Eight original unittest modules (cross_revision_plan, delivery_timeline, model_observation, model_quality, model_replay, native_conversation_receipt, resource_observation, workload_receipts): 70/70 passed in 7.737s. Full JSON SHA256 648f21509a89570ee7dfbc6b818ee0d04a02afa79a57ba1e6bd6039e56212b44; unittest log SHA256 19daebd99f7302c0a0d30d1015c455ca95d164c912a36808397058ffb383a91f. Archived raw zip remains prior retained original. Exact compact archived readback and repro scripts are retained in this commit.

### New detached physical resource observations

Actual original Linux per-file mincore condition_workload/cache_matches_storage and /proc resources/resource_delta/storage_snapshot, no global cache drop. Fresh private clones of original G08 full artifact17737049230 v69 and deferred17737253203 v95. Exact prior compiled ordinary host-probe control and host-probeack experiment, original scripted model and virtual pauses, actual child wall time and wait rusage CPU, original observer samples every .25s; no CPU isolation, not original integrated live workload. Prior source reconstruction and 651-file Git pin validation retained; source and binaries unchanged. 20 completed trials: 16 two-checkpoint alternating-order short probes plus four fresh eight-checkpoint full probes. All 20 cache states established (full2739 pages, deferred2916; zero resident on cold, all resident on warm). All completed exit0. Short 915 valid samples, no rejection; long619 valid samples, one rejected on warm experimental run at 9.486703485s: ValueError: physical workload database file is aliased: cognitive-queue.db-journal. Cause not established. First long diagnostic readback rejected zero-error assertion; diagnostic reader revised only to retain exact rejection and calculate original resource_delta on valid same-process samples. Original observer unchanged. No sample fabrication. First long cold control attempt interrupted by local wrapper after 6 commits (v75, tick535), no terminal resource receipt, excluded from 20 completions; no orphan process. 64 completed reasoning checkpoints total; 180/180 database integrity and 180/180 FK checks. Original native schemas/rows, prior assessment/synthesis/deferral/seal/retry and all 67 original recent ACKs preserved. All short model streams exact within scenario: full7f1b2a915631717f7709fb31e84958c6dce126b00089ec1a6737cd9a8f69bac8, deferred85c4dd1789e1f57f5cf49e21ba5b491d9ebaf9c4fd28a0069f8f9e957c5036ff. Each short68 refresh visits. Short full control226 ACK vs experiment225 (same admitted set; event175 pending experiment); short deferred277 exact identical ACK set. Thus short full elapsed/CPU ratios are unequal completed work. Eight short pairs elapsed experiment/control median0.8598684874 (7/8 lower), range0.6268102168–1.0183356474; CPU median0.8874780050 (6/8 lower), range0.5685900668–1.0897006533. Sampled peak RSS full12416–12468KiB, deferred12576–12616KiB. Short cognitive bytes increase full184320 control/180224 experiment; deferred204800 both. Cold read I/O approx8.35MB full/9.13MB deferred, warm zero in observed interval; best effort overlay counters, not SQLite cache hit rate.

Long full v69→77: cold control46.287713098s elapsed/34.787659s CPU, experiment39.514915348s/28.583984s, ratios0.853680441/0.821670237. Warm control36.052341020s/26.449887s, experiment36.304954214s/27.370216s, ratios1.007006846/1.034795196. Cold maintenance133→72, warm132→72. Both pairs identical complete 262 ACK identities, 72 new ACKs per run, exact same 8-request scripted model hash6a345b76e01ee6e143e8b8e8ca4ba353e8027f7917cadd70392295b0bf2f8e83,272 refresh, recent4279/4279. Cold experiment one extra admitted event212 pending, warm one extra event213 pending; not global drain. Cold lower CPU/elapsed; warm slightly higher; sample size and rejection preclude broad speed claim. Neither virtual pause nor detached replay establishes real-host acceptance.

Exact per-run elapsed, CPU, ACK, maintenance, cache receipt and database logical hash digest preserved in resource-runs.tsv. The local full evidence /tmp/r2cont/g11-current/full-evidence.tar.xz (192736 bytes SHA256 f6a2df02d609e04d4f65d545f7ea940135bdf5c6a9a5fb80e54bf57dc82e1d16) was assembled, but not imported byte-for-byte. Local resource-compact.json.xz 7876 bytes SHA256 21c0ecc0711120f775b836516a3288bcffc3b3a8aee4524dc51c3e0111494f02; inventory.json.xz 3852 bytes SHA256 d966e7b96b85ec411e7049c519da3ab5c7d43a2a46579911e82d055204a483ad; full short readback SHA256 3cc0a3c0d92ff8dce2746d35f3082b4c8c8384f36783f133a8c83f74f785fc91; long readback SHA256 5bf76396a6b6d5e25b76e1c0ed798fb30bb2198268a0ca7e76cf99aa24795606. Local full traces and inventory are not guaranteed across sessions. Durable scripts reproduce diagnostics from pinned original archive and prior pinned source/fixture; do not describe reruns as byte-identical performance receipts. Compact archive-readback.json.xz (3044 bytes SHA256 0f7ec3047f3ac2e5286f2bb1b2e4e76435aaf1efb8505243f06593018748b4ab, blob53409d2542b34c1685b86f9802f462a8bcf70e90); reproduce-small.json.xz (6432 bytes SHA256 a6cbfefcf9ab832188c8f092228a2b04a2dba34cd8b01c1519f037f02b2caf85, blob32f584b0cb766791ef47db97ed79f3deed70659c). Extract with Python lzma/json; reproduction includes readback.py, resource_probe.py, resource_readback.py, resource_long_probe.py, resource_long_readback.py, unittest invocation. Earlier continuation directories contain actual prior host-probe driver/repro and original artifact references. 

### Resume without restart

1. Check live development tip and current opening handoff. Reconcile actual original G08 run51626923912 jobs159576400751/159576400288 and G11 run51629749804 job159585865589 against exact pinned artifacts and original predicates when terminal. Preserve original failures. No duplicate runs; no new real paired inference unless original strict controls permit. Do not substitute a matched subset or interpret CI success as acceptance.
2. Continue original acceptance obligations G08-A3/A4/A5, G11-A3/A6/A7. Frozen baseline recall and effective-control failure remain blocker; no source modification to frozen baseline or altered predicate. Original 140 candidate-only real responses remain historical not matched.
3. Required cumulative reading resumed from character216000 through312000, contiguous four 24000-char slices of handoff.md at entry blob c021c3efd484501a5be103897a14de6ec3e5ba9e (704531 chars). Continue at312000 of that pinned version then read appended records; full cumulative handoff/log/closure/storage still incomplete. Prior permanent book, 5 volumes, guide, READ_FIRST, error and prior return handoff full reading retained. Do not claim full fresh reading. Complete cumulative reading before production edits.
4. Source55/55, historical repairs28/28 plus E052 separately resolved, individual40/42, matched36/42, formal9/11 (81.82%), prerequisites49 executed/5 partial/1 blocked; G12 deferred. No new formal gate credit. Existing source and permanent records unchanged.


## 2026-12-24 — exact G08 terminal reconciliation and recovered four-file adoption/delivery

Entry verified development HEAD 23a5f7f0612bc99db0444853d122187bb6dd2023. Promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c and isolated candidate fc96ccb1736302296be85afd9fcac85218de81e8 (phase-g/experimental-confirmed-recent-ack-credit-2026-12-24) unchanged. No production source change, promotion, deployment, live R2, main merge, topology choice, frozen comparator change, or criteria relaxation. No new demonstrated promoted defect; historical repairs28/28 and E052 resolved.

Original run51626923912 now BOTH terminal, full159576400751 and deferred159576400288, wrapper ab7a6ac32517953efcecbc53d450829409774585, exact source fc96ccb, original script80e167ec098922da961f49fb27212f8691390e6c and cdfa6515df10f4bedc3fda2152268c1caca8caae. Both actual matrix exit1, full and deferred three/one individually passed, four failed original deadline. All eight original actual compile exits0. Original four exact ZIPs downloaded, local CRC/size/SHA/Git/inner verified, and independent retention/readback run51636059664 job159606919655 completed at evidence branch02c6d7bc02931de12372263a4d6edaf4ff38a9e2 (workflow commit bc9a7afa24a4a49dcfecdf6150de70fbf825e0ef). Exact raw bytes and original metadata and pinned reader imported to development docs/cognitive-integration/evidence/continuation-51626923912/. Full17787009949 size9114003 SHA256 af76bf8a2081bab43ab9c8d21435031b309f420ce5105e781fe77c68eed70763 Git8765d83ca58ad916010a1855c7f7332c690631f2 inner4b7272b956efe1ffb6085c26753bbeb0b79bdb8c1dbb5769500cf9a869bd2e19; deferred17788596337 size9367832 SHA256364b9600cf2c4879617548828c5ec170d0db3255c90e20a5b0c61f74acd47261 Gitf56b62eefdcc4329fccd6a113eaf3afe96a893d1 inner e213ead00cd42a9cff72aa814f822372a0c8b0ee383dfc64828df06b856c5c76. Full compile17787683214 size717 SHA256f20ab91aab2b7d284858a310b71d890b29fe3474b05a916eb4ad2e0ab88ef138 Git75838e47de1475875c62af8cb72f39dc23242c49 inner6f92ddeb638f9922a756d560a54ec287df2dd71aa63bff599d38069b3c82cfc8; deferred compile17788791538 size713 SHA256725360d9f2d6e34eefe1e0f3c8e2a5487299be9db3496a5925e6bf9cc9ebca5c Gita5c3691741b937c4e3487351657c0948fcfc3d49 inner40144c2798d9ff4506feb1457989648452ec227eab9bea77b50d83d3d7f48eae. Pinned exact independent verifier6510940cd7f79598139cc06935851252a42c3c07 exit0 both, reproduces original failures not matched pass. Full original readback SHA256a0068c69d27b2dee2a27b6729db5a6b1317e67dc26baacfbb247ee31ab071dc5 Gitaf9831d4930599e06705987aa40c443a51734359; deferred8678bfce9357c6091e47f588db2dc80a400b0332b461ac30f37ee7797555edb3 Git20d0d53a1cfab7c83a64ccaa1edcc9940a57d7e8. Local separate reader derived from prior readback.py, only artifact IDs and revision substituted, verified all251 archived Python source pins, original native corpus/manifest/transport and original successful result predicates, 46 integrity and46 FK checks. Local full readback SHA2569d0064da99c83a3ff6b47e07fd3b7f0f0b96c94b72753bcfc94654ecc64a6c5b and deferred8bed7a26cdd15b93a5fe607e89f5a0dd28d0f28e33a3ad796bd3cc057438e8be not imported separately; pinned independent original readbacks are durable.

Full three-file v83 53 assessments/27 synthesis, decision applied,1 result53 sources, feedback+dispute true,4232 native/263 transcript,feed4275/4275. Full one-file v83 same semantic result,4232/263, feed340/4185,35 pending358 ACK. Full four-file v75/53 assessments/21 synthesis, no decision/result, current projection7244,4230/245,feed151/4185,1 pending201 ACK. Deferred three-file v137 105 assessments=52+53,27 syntheses,one deferral,decision applied,1 result53 sources,feedback+dispute true,4232/316,feed4274/4274. Deferred one-file v137 same semantic result,4232/317,feed490/4185,30 pending513 ACK. Deferred four-file v119 105 assessments,11 synthesis,one deferral,no decision/result, current projection11382,4230/289,feed243/4185,1 pending293 ACK. All original appended and foreground cohorts 34/34 acknowledged in each; global history separate. All deferred exact first-cut/prefix/seal/restart offers validated. Four-file previous full v69/15 synthesis and deferred v95/92 assessments/0 synthesis improved recorded work extent, not controlled proof of source speedup. Full four-file median same-process assessment offer gaps11.862s->10.899s, synthesis10.550->11.047; deferred review (all review offers excluding cross-process gap)10.610->8.223, new synthesis7.756 median. Actual distinct runs, no causal inference. All four individual successful cases repeat already qualified historical cases; do not double count. Current historical individual40/42 and matched36/42, formal9/11; no new original gate credit.

NEW actual latest full four-file stopped cut continuation. Exact candidate source reconstructed in /tmp/r2cont/host-cadence/experiment and all651 archived source paths independently matched parent61aa862 tree with five exact candidate substitutions: recurrent d31247fa14ddd4721415b8598ad9fac4abcd6160, host experiment4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c, scheduler e83a151b6289020860cb7dedacc24f3bead30114, admission47d09e581b5a78c127ec903da4fa5f50f4306d4a, source lane1e1d5bb5f01dc741261d5922d688ba3f0562dd4b. Initial pin walk erroneously included generated pycache, corrected by limiting to original tracked paths. No production code edits. Used previous actual host-probeack with original review_choice and original host tick virtual pause/foreground refusal rules, fresh clone17787009949, run_latest.py differs from run_probe.py only two artifact IDs. Requested 7 commits from v75; execution wrapper interrupted after 651 ticks, six actual synthesis commits v75->81, all27 synthesis now complete, six exact model calls, no DONE receipt, no adoption. No orphan process. Audit cursor48/48, no stage manifest. Interrupted projection head/applied8587 ACK8585. Trace SHA256 dd17138e3a83702dac9962b4d5d23488991ddfeb48399ba81fcb5b4f00603ea4, models4e7c5e67c96c47557fe4cf7753bca761fc09b1e53b71e8ec42eb7905c235dbba, stderr998483c4c8b09c82cdfb6987c7556adcde32cf5374e90a187603447bd34982a6. The failed streaming invocation refused before work; actual nonstreaming invocation interrupted. Partial trace retained locally; not a completed host probe and no timed acceptance.

Ordinary original cognitive_matched_reasoning_runtime.c build on disposable clone of that interrupted cut aborted at original build_offer assertion (exit134). Actual projection not fully acknowledged; r2_ci_prepared_extended_build_step explicitly returns WAIT for noncurrent cut. Not a proven production defect or a weakened assertion. NEW independent recovery driver latest-project.c uses actual r2_ci_prepared_recurrent_projection on two fresh clones; both ordinary and leak-san visit0 progress/delivery3 (applied-but-unacknowledged recovery), visit1 idle, zero native reads, unchanged thread, released owners. Then unmodified builder ordinary exit0, version81 unchanged, zero native reads, sealed adoption offer. Sanitizer build emitted same final JSON but execution wrapper interrupted batch before independent exit receipt; do not claim separately completed sanitizer build exit. Separate original leak-enabled adoption execution exit0. Both actual adoption fixtures v81->82 accepted, same manifest bdbdeaeaa1d10205919811e30b15d9ff419000a59d69bb3c2b47ab18c51fbf32, seal0bc7781b7018bef51dd0b2d1d02ebeb6b05bfa70bf9273da239d7f0496e2a486,80 native reads; original Python review_choice exact response matches. Then actual latest-deliver.c invokes original projection guard and r2_ci_prepared_extended_flight_stage/resume for receipt81, both ordinary and ASan/UBSan leak-enabled exit0, 243 visits,106 reads, one result,53 exact delivery-source rows, terminal decision state2. Same committed thread unchanged by delivery. Projection head=ACK=applied8773 digest8bd6be367b1bf72d0d38fc7d29db8ba48e2f8aedf520735392abe41a1c0abd24, exact canonical rows verified. Byte-identical ordinary/san adoption JSON SHA256f297980d500020c0f5874bc1bcc1a8e6940a57191f8a4ee45dec25ce61f6c37f; delivery logs3b3991956c19abdda2c9298b30eacb9c23211e0d0cf3e1c8d3c265c11b50960a; projection logs4f6445ecb8d33ae14851e10bdc98ec4ec2e047b385eaf33410f9576bf5660e63. Final readback four disposable workspaces x9 DB=36 integrity and36 FK passes; original native snapshot, owner history and conversation receipt preserved, previous reasoning/assessment/synthesis rows preserved. No new actual feedback/dispute or real model run in detached copies. Detached end-to-end terminal delivery outside original deadline; no original gate credit.

Reproduce from retained original archive and previous actual host-probe harness in evidence/continuation-27554943/reproduce.tar.xz; exact latest-terminal-compact.json.xz below contains run_latest.py, latest-project.c, latest-deliver.c, actual failure stdout/stderr, recovery/build/adoption/delivery receipts, host stderr and SHA inventory. Reconstruct candidate source with five exact blob substitutions from prior archive, strict GCC -std=c11 -Wall -Wextra -Werror -g -O0 -UNDEBUG -Iexperiment -Iexperiment/tests, link sqlite3 crypto json-c; san adds -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie, ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Compile original tests/cognitive_matched_reasoning_runtime.c and two drivers. For host continuation symlink host-probeacklatest->host-probeack; run_latest.py full acklatest 7 (original interrupted v81). Reproduce at that authentic cut, not directly by editing semantic rows; on fresh copies run project before build/adopt/deliver. Args: four 1 phase absolute native memory DB, split-projection.json, R2 native dir, workspace,queue,episodic,knowledge DBs,16 16 8 8 8. Original actual archived source and fixture preserved. Compact exact Git2465c6afb62d01e59c9c91784ca5994c60d5a212 SHA25660858da6624481493afbb3917db79495d994320fc35181b1beeedef20bc46dbe size5424, decompress lzma/json. Full local host trace/models and DB copies not imported byte-for-byte; compact exact receipts and harnesses retained. No guarantee local paths survive. No local subprocess remains.

NEXT: G08 run51626923912 fully reconciled and raw evidence now retained, do not repeat unchanged source. G11 original paired V40 run51629749804 job159585865589 still active with zero artifacts at last check, source fc96ccb and unchanged frozen d6c9e13; no duplicate. Reconcile terminal original G11 against exact original criteria, not job status. Frozen historical 12/12 recall failures,16 requests,32 drain failures and effective-control mismatch remain; paired real-model evidence still missing, no supplemental comparator authorized. Continue latest four-file deferred v119/11 pages and actual host timing/terminal owner scheduling, not detached replay alone; the recovered full terminal owner works, so target measurable remaining host opportunity/throughput rather than inventing a correctness repair. Native feedback and disputed follow-up for four-file still not verified in detached path. Complete required cumulative reading before production edits: prior pinned handoff c021c3efd484501a5be103897a14de6ec3e5ba9e (704531 chars) read through312000 previously and new contiguous slice312000–336000 this turn. Resume at336000 on that exact version, then appended records; whole implementation log/closure/storage reread incomplete. No claim complete fresh reread. Source55/55, historical repairs28/28 plus E052, individual40/42, matched36/42, formal9/11 (81.82%), prerequisites49 executed/5 partial/1 blocked unchanged; G08-A3/A4/A5 and G11-A3/A6/A7 open; G12 deferred. Replace complete return handoff each working turn. Preserve permanent book, five original workbooks, root error ledger and all prior evidence.


## 2026-12-24 — deferred four-file recovery, native recall, correction and disputed-feedback delivery

Continue without restart. Entry verified development HEAD a03088995577b245eaeadb5609da6aee6bd4419c, promoted implementation 34fc387a2a8d2f048326b73cb8ce5cee4de3800c unchanged, latest isolated candidate fc96ccb1736302296be85afd9fcac85218de81e8 (phase-g/experimental-confirmed-recent-ack-credit-2026-12-24). No production source change, promotion, deployment, live R2, main merge, topology choice, frozen baseline edit or criteria relaxation. Guide read completely again. Prior original G08 run51626923912 fully terminal and reconciled, full/deferred both exit1 and all raw exact archives already retained at evidence/continuation-51626923912/. Three-file and one-file completed adoption/delivery/feedback/dispute in both; four-file original deadline cuts full v75/53 assessments/21 synthesis, deferred v119/105 assessments/11 synthesis. These failures remain immutable. No duplicate original workload.

### Actual new deferred continuation

Previous local working directory /tmp/r2cont absent on entry; original mounted source17717950522 and deferred matrix17788596337 recovered and SHA256 rechecked (source b95c9c13caa2d3820333e9e8457b8f8bb15dee50dec09e0b2ce3ac1d1b4300e3; deferred364b9600cf2c4879617548828c5ec170d0db3255c90e20a5b0c61f74acd47261). Extracted original archive into /tmp/r2next/deferred and original source parent61aa862ebf8a9d7aad3fc561f88cfc5662d687d6 into /tmp/r2next/src/source. Reconstructed the one modified candidate header in actual dependency closure using exact patch: r2_ci_prepared_turn_admission.h old3301268e6f9f5678c0797e1fe04ad39ef5bc839c ->47d09e581b5a78c127ec903da4fa5f50f4306d4a. All 149 original cognitive_matched_reasoning_runtime.c dependencies and 151 original delivery harness dependencies independently checked against archived Git tree plus that exact candidate substitution. The other four parent-to-candidate changed headers (recurrent, scheduler, source lane, host experiment) are not in either dependency closure; this is exact scoped candidate owner source, NOT a full candidate checkout or host binary. No new production code. Strict compile gcc -std=c11 -Wall -Wextra -Werror -g -O0 -UNDEBUG -I. -Itests -lsqlite3 -lcrypto -ljson-c, sanitizer adds -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie and ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Four actual binary SHA256s: reasoning1008101f617481bc3dc602923302327ba26c30cbccb9f64f9e141703e3e2fc83; reasoning-san092796ced0c83f142d3c56199f87c116ebb9e29b98467acff693d8e851f1b904; deliver e16d2330a1158a49c73c9023452c49da24f09a9a6d8b71c1a50cc4a98f3d1e20; deliver-san290bbe5c17c4f257e1b95b910a66442185d80aa3412ce8db00bfcd37e6b720f8. Streaming executor refused before actual work; subsequent nonstreaming bounded calls succeeded.

Two independent fresh copies of original deferred four-file stopped workspace. Original unaltered reasoning fixture invoked in a fresh process for each of 16 remaining synthesis pages, 119->135, 72 native reads per page. Original Python review_choice(json.dumps(request),1,18,defer=True) verified every exact serialized response against original deferred policy. Original build fixture exit0 in both (version135 unchanged, 0 native reads); original adopt exit0 in both (135->136, 80 reads, accepted receipt135). Exact equal full 18 reasoning/build/adopt receipt objects per build, normalized canonical SHA2561d4097232c26285bd2a9026e5d9b741cffae7d5dc247c6f4b4d5a1e77e196b8f, 1232 native reads per build. Manifest71bd303effd224bd2bd654e6bec09ed07ac70d0e000edd5e8f1d1d6ddfb87b40 and seal e258d2f771718b0e393c076736e1db837d96254fad61b29d91b606af963cc123. All 105 original assessments, prior 11 synthesis rows, original deferral, deferral seal, retry, original reasoning and reasoning-source rows retained exactly. 27 synthesis final, original candidate thread1, one pending decision.

New local_deferred_deliver.c harness includes unchanged original reasoning fixture and original r2_ci_prepared_extended_lane.h; calls r2_ci_prepared_connections_state and exact original recovery owner r2_ci_prepared_recover_one_proof if necessary; actual r2_ci_prepared_extended_flight_stage/resume, checks released native and derived owners after each unit and unchanged thread. Receipt135. Both builds fresh process1 40 visits, 0 native reads, pending state1, zero result/delivery rows; actual separate reopen process2 203 visits, 106 native reads, state2 applied, one result and53 exact delivery-source rows. No projection recovery was necessary during these two owner loops. Same delivery JSONL byte-for-byte. Original native database logical contents and all queue rows unchanged. Canonical projection readback head=applied=ACK12720, digest f16f7bc995c43c3d39f7fe749548eab1a0a7d6474da90f827fb3cee967b312a7. Original and two resume copies 27 integrity and27 FK checks. Whole typed table inventory matches ordinary/san, not just counts.

### Actual downstream tests, separate copies

On each of the completed ordinary/sanitized resume stores, clone independently for correction and feedback, preserve the completed terminal copies and original archive. Unmodified original cognitive_matched_reasoning_runtime.c phases. Correction: cue45, current prior result1,53 historical roots,3/3 source revisions verified, feedback anchor19,4 native reads. Private fixture endpoint text correction uses original detached V37 correction wording " [corrected native endpoint]" on exactly one existing subject conversation; original native identity and all other native rows unchanged. Actual recall-revised returns state2 reconsider,2/3 verified,0 historical roots,0 feedback anchor,4 reads, original result1 retained. Both builds exit0 for both recall operations.

Feedback: adapted original detached V37 fixture's explicit append only to this longer archived corpus, next native event4273, separate next conversation id4248, user text "I changed my preference", assistant "acknowledged"; inserted original fixture event/turn columns in private SQLite clone under FK ON, no synthetic derived rows, no live experience or claim of integrated host feedback. Original archived native events/turns intact; private fixture only. Original recall same 3/3 and anchor19. feedback-offer original owner response {"proposal":null}, exact later native event4273 and prior19,17 reads, no classification manufactured. recall-pending state2, no current synthesis. feedback-save actual explicit contradictory classification v136->137, root4273,82 reads, receipt136 pending with original prior reasoning intact. Original fixture feedback-deliver-fail injects exact workspace ACK commit denial,6 native reads; durable destination contradiction exists exactly once while workspace receipt remains pending. recall-committed state3 disputed before independent ACK. Actual separate reopened feedback-deliver exits0, zero native reads, receipt136 applied state2. recall-disputed state3, no current synthesis/feedback anchor. Original adoption decision, stage/manifest/frame/verify, published result and delivery proof byte-logical rows immutable, prior reasoning rows retained, exact new negative classification polarity -1 bound to saved source revision and digest, no duplicate classification. Both builds performed eight downstream feedback phases exit0, full stdout objects equal and empty stderr; both correction pairs equal. Initial ordinary feedback diagnostic readback erroneously used rowid for WITHOUT ROWID table and failed before append or derived mutation; retained first recall log and recorded reader fault, corrected only reader ordering by declared primary key, fresh clone tested. No original source or assertion changed.

Independent final readback on six completed disposable workspaces (resume, correction, feedback x2 modes) ran 54 integrity and54 FK checks, all pass. Every table's typed sorted logical hash inventory and canonical projection receipt exactly match ordinary/san within each scope. Original projection reader r2_cognitive_layout_fixture.projection_receipt(require_current=True,verify_current_rows=True) passed all6, resume/correction current12720 as above, feedback current12817 digest828ee99e1aa7673cb11eed3a6a3efff4da571d51a8b1d324a87c0a08d1d699af. New native correction/append only on appropriate disposable copies, companion tables unchanged. Total new successful scoped executable invocations:36 reasoning/build/adopt +4 delivery +20 recall/correction/feedback =60. No assertion of full integrated host replay, deadline, model inference, or global historical drain. No credit for the initial diagnostic reader failure. No actual new production defect established. All scoped verification uses original owner paths but not original live workload timing.

### Durable reproduction and evidence

docs/cognitive-integration/evidence/continuation-a0308899/reproduce.json.xz 6460 bytes SHA256c28142319a7ca4cec9fabf6f819e90f929f8ef0ecfa4826dc471caf3260f4c22 Git12b32d7ef9e08d1a69df2e7c2cba1fd284b307c8 contains exact patch_admission.py, continue_deferred.py, deliver.sh, src/source/tests/local_deferred_deliver.c, verify_deferred.py, feedback.py, final_readback.py, compile flags, exact run commands and dependency inventory digest. Decode with Python lzma/json, restore files below /tmp/r2next, create src and deferred directories and extract exact original source/deferred tar.xz from pinned ZIPs. Compile as above from /tmp/r2next/src/source, outputs /tmp/r2next/reasoning, reasoning-san, deliver, deliver-san; execute ordinary and san in separate bounded batches using saved commands and sanitizer env. Check exact admission blob and all dependency paths against source.git-tree as described. Each new run begins with fresh disposable copy, do not alter original archives. deliver.sh accepts mode and visit limit. feedback.py creates separate clone per correction/feedback. No local files assumed to persist between sessions.

docs/cognitive-integration/evidence/continuation-a0308899/compact.json.xz 3748 bytes SHA256a8149be6068c981015a2a41923567456355c2dee44008f075049cf22be94ca6d Gitcb0776fff8f9ec3155ecebb3c8aa27f50b5ef0ad contains actual per-phase exit/result/elapsed/read/receipt hashes, all four binary hashes, exact final projection and inventory digests, all reproduced scope results, exact script/file hashes. Full local evidence /tmp/r2next/full-evidence.tar.xz 32352 bytes SHA256eec565906fbfd32ae03e6452659cf2659233b0c837445363ed7ec096bd2eb54e includes complete request/response receipts, all feedback logs, full independent inventories and scripts but is not imported byte-for-byte. Compact evidence and exact scripts imported, original archive durable. No local subprocess remains running. No claims that local paths survive. 

### Next executable operations

1. Verify live tip and reconcile exact original G11 paired V40 run51629749804 job159585865589, wrapper1e67ca7cd7da8bfa30db2ecb35b3cc5527ee27bc, source fc96ccb, unchanged frozen d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc; last check in_progress original workbook step, no artifact. No duplicate. When terminal, preserve exact raw ZIP, original report, resource/cache/real model transcripts and independently execute original predicates. Earlier frozen baseline recall12/12 failed (16 requests),32 live/stopped drain failures, mismatched effective controls, no authorized alternate comparator. No inference of acceptance from CI.
2. G08 four-file original timed full/deferred endpoints remain open. Latest deferred detached scope now includes actual synthesis/adoption/delivery/reopen/recall/correction/disputed-feedback owners. Do not re-execute the same detached owner tests merely to inflate counters. Diagnose original integrated host scheduling/throughput and source-refresh/owner work relative to model cadence, preserve original idle policy, foreground priority, durability, native correction semantics, original deadline and evidence. Focus measurable causal improvement instead of inventing an owner correctness fix already disproved by actual detached execution. No fresh unchanged original timed rerun. Full four-file detached terminal delivery verified prior turn; deferred now independently exercised through private feedback. Neither qualifies original timed matrix or actual paired real inference. Original full/deferred native artifact feedback for four-file remains absent in timed workload.
3. Guide read completely again. Cumulative handoff pinned c021c3efd484501a5be103897a14de6ec3e5ba9e (704531 chars), previous read through336000, this turn new contiguous336000–360000. Resume at360000 on that exact f1e318634bd313b8ee5423d40923a78a06127c32 version, then appended records. Complete full remaining cumulative handoff, implementation log, closure and storage documents before production edits. Prior permanent book, five volumes, READ_FIRST, error and previous return handoff fully read at established anchors, not fresh full reread this turn. Preserve permanent book blob26bf4de198326f798e39031d491e1e9ea0bde857 and five volumes and root error ledger byte-for-byte. Replace complete return handoff and append cumulative history each working turn, according to guide and creator's repeated instructions.
4. Counts unchanged source55/55, historical repairs28/28 plus E052 separately resolved, individual40/42, matched36/42, formal9/11=81.82%, prerequisites49 executed/5 partial/1 blocked. G08-A3/A4/A5 and G11-A3/A6/A7 open, G12 deferred. Do not conflate scoped detached successes with new original case or formal credit.
