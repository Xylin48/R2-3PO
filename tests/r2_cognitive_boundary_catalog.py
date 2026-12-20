"""G02 source-bound original application ownership and commit-order ledger.

This is the explicit application boundary trace, not a static SQL parser
or a claim about every intra-role statement. A checked schema establishes
the referenced role-local objects; only native execution establishes the
transaction/failure semantics. Do not treat an arrow as a distributed
atomic transaction.
"""
import hashlib
from pathlib import Path
import re

# Exact reviewed candidate source blobs, including the bounded host scheduling changes.
SOURCE_BLOBS = {
    "r2.c": "03179f6418049375eda4c25c09629e5a2ef6f74b",
    "Log.c": "377cb83f82b7cb2b18295945ac8f17a15f96542a",
    "r2_evidence_sqlite.h": "52677f63a26fc27ea0ab3cc0b85e1ffc74ae6b53",
    "r2_ci_runtime.h": "3a3b505d6380ef33aaa49e048dd51a2d65014b95",
    "r2_ci_scheduler_runtime.h": "4d9aca0498f036c04e5ec05dcb9cddabf34a15fa",
    "r2_ci_turn_bridge.h": "366ccbf68db6830dea3e4950ec9e4ae2a327cd8f",
    "r2_ci_turn_queue_scan.h": "9263c6b3f83523dc83375fa3a1128dc8c77c537e",
    "r2_ci_turn_feed.h": "c74d43c41b784b66309fe527cfb311a567c5415c",
    "r2_ci_coordinator.h": "8e9d04a8e950419ac4cbe0a6f38d7eedd1ea7eac",
    "r2_ci_consolidation.h": "a2c488656c9b5029a2dc0b455e47fb384eacea0f",
    "r2_ci_delivery.h": "f4d1490065dea1439ce8c1f1cbcf0cdaedaaae94",
    "r2_ci_concept_thread.h": "dab381abd13a58894b3fa81737e1abb9b356df8d",
    "r2_ci_reasoning_pending.h": "d3b930a551338488a444c3480bba5594d9d5ddb9",
    "r2_ci_knowledge_pending.h": "f8bea32ce7dc86e6cf12a2b71e4f28c45310cc91",
    "r2_ci_extended_transfer.h": "adadc377eeb9c75ca96b689f39e4a02b244f2b11",
}

# These are the owning objects relevant to the cross-role contract, not a
# replacement for the complete table/index/trigger/FK declaration inventory.
NATIVE = ("r2_memory.db", "r2_log_events r2_log_conversations r2_log_pending_conversations")
BOUNDARIES = (
    ("enrollment",
     (("r2_ci_runtime.h", "r2_ci_runtime_prepare"), ("r2_ci_runtime.h", "r2_ci_runtime_set_publish"),
      ("r2_ci_scheduler_runtime.h", "r2_ci_scheduler_open_native_bound")),
     (("index", "ci_consolidation_meta ci_change_meta ci_runtime_set_v1"),
      ("queue", "ci_queue_meta"), ("workspace", "ci_workspace_meta ci_delivery")),
     "Preflight paths and existing bindings; initialize index, queue, workspace; bind recurrent owners; publish index identity then native witness."),
    ("native_turn_acceptance_and_archive",
     (("Log.c", "log_conversation_turn_with_evidence"),
      ("Log.c", "log_publish_conversation_archive_locked"),
      ("Log.c", "log_publish_one_turn_source_locked"),
      ("Log.c", "r2_log_replay_conversation_archives"),
      ("Log.c", "r2_log_conversation_before"),
      ("r2_evidence_sqlite.h", "r2_evidence_read_snapshot_budget_mode_sqlite")),
     (NATIVE, ("r2_memory.db", "r2_log_pending_turn_links r2_log_pending_turn_sources r2_log_pending_learning r2_log_pending_self_reports")),
     "Atomically accept the event and exact pending conversation with applicable learning, self-report, selected evidence links and sampled source intents; "
     "publish archive in a separate transaction; replay pending archive, links and sampled sources (each event, edge and acknowledgement commits atomically), in bounded scheduler pages or through the full startup drain; "
     "native continuity and evidence reads retain pending identity."),
    ("structured_self_report_revision",
     (("Log.c", "log_begin_structured"), ("Log.c", "log_save_structured_revision_locked"),
      ("Log.c", "r2_log_ack_self_report"), ("r2.c", "publish_structured_self_report")),
     (("r2_memory.db", "r2_log_events r2_log_links r2_log_structured_revisions r2_log_beliefs "
        "r2_log_continuity r2_log_pending_self_reports r2_log_self_report_records"),),
     "Commit the typed historical revision with the original event and extraction receipt; "
     "only update the latest projection when eligible, then acknowledge the staged extraction."),
    ("historical_admission",
     (("r2_ci_turn_bridge.h", "r2_ci_turn_publish_checked"),
      ("r2_ci_turn_queue_scan.h", "r2_ci_turn_queue_scan_step_readers")),
     (NATIVE, ("index", "ci_source_revision ci_turn_scan ci_turn_feed"), ("queue", "ci_job")),
     "Resolve authoritative native turn; commit checked index revision; enqueue exact input in queue; advance selected scan only after visit."),
    ("deferred_gap_repair",
     (("r2_ci_turn_feed.h", "r2_ci_turn_gap_repair_observed"), ("r2_ci_turn_feed.h", "r2_ci_turn_gap_repair")),
     (NATIVE, ("index", "ci_turn_feed ci_turn_scan ci_turn_gap_progress ci_source_revision"), ("queue", "ci_job")),
     "Check generation, bounds and selected feed; resolve original source; refresh revision and admit job before saving repaired gap."),
    ("consolidation",
     (("r2_ci_coordinator.h", "r2_ci_coordinator_tick"),
      ("r2_ci_consolidation.h", "r2_ci_job_process_revised_checked"),
      ("r2_ci_consolidation.h", "r2_ci_job_replay_ack_checked")),
     (NATIVE, ("queue", "ci_job ci_job_claim_owner"),
      ("index", "ci_source_revision ci_ref ci_episode ci_member ci_turn_receipt")),
     "Claim queue input; verify native source; commit destination episode/member/receipt; re-read exact destination receipt before ACK; defer or supersede unresolved input."),
    ("change_journal_delivery",
     (("r2_ci_delivery.h", "r2_ci_delivery_step_using"),),
     (("index", "ci_change_meta ci_change"), ("workspace", "ci_delivery ci_thread ci_thread_dep")),
     "Read bound index change and workspace cursor; reconcile selected dependent threads; compare and save cursor only after successful reconciliation."),
    ("foreground_read_and_offer",
     (("r2.c", "r2_cognitive_turn_metadata"), ("r2.c", "r2_cognitive_formation_publish")),
     (NATIVE, ("index", "ci_source_revision ci_ref ci_episode ci_relation"), ("queue", "ci_formation_offer")),
     "Native retrieval selects exact source IDs from the original event/archive/pending owners; read bound derived metadata; authoritative pending-turn acceptance precedes optional formation offer even if archive publication remains pending; failure cannot undo native commit."),
    ("formation_commit_ack",
     (("r2_ci_scheduler_runtime.h", "r2_ci_scheduler_formation_next_mode"),
      ("r2_ci_scheduler_runtime.h", "r2_ci_scheduler_formation_accept")),
     (NATIVE, ("queue", "ci_formation_offer"), ("index", "ci_formation_result ci_candidate ci_candidate_evidence ci_candidate_cue")),
     "Read exact pending offer, replay existing result or prepare actual model input; commit checked formation result; recheck binding before queue finish."),
    ("concept_checkpoint",
     (("r2.c", "r2_cognitive_reasoning_tick"), ("r2.c", "r2_cognitive_reasoning_tick_impl"),
      ("r2_ci_concept_thread.h", "r2_ci_concept_checkpoint_save_using")),
     (NATIVE, ("queue", "ci_queue_meta"), ("index", "ci_source_revision ci_candidate ci_candidate_evidence"),
      ("workspace", "ci_thread ci_concept_checkpoint ci_concept_reasoning ci_concept_reasoning_source")),
     "Select bound workspace thread and observed index/native review; prepare exact model input; commit checked checkpoint/accepted reasoning in workspace."),
    ("classification_commit_ack",
     (("r2_ci_reasoning_pending.h", "r2_ci_reasoning_pending_step_range"),),
     (NATIVE, ("queue", "ci_queue_meta"), ("workspace", "ci_concept_reasoning ci_concept_reasoning_source"),
      ("index", "ci_source_revision ci_candidate ci_candidate_evidence ci_basis_reaffirmation")),
     "Replay the exact index result or refresh the considered native sources without publishing temporary outages; "
     "commit destination classification; ACK workspace only after checked binding."),
    ("knowledge_commit_ack",
     (("r2_ci_knowledge_pending.h", "r2_ci_knowledge_pending_step_sweep_range"),),
     (NATIVE, ("queue", "ci_queue_meta"), ("workspace", "ci_concept_knowledge_intent ci_concept_reasoning"),
      ("index", "ci_source_revision ci_knowledge_result ci_knowledge_result_source")),
     "Read workspace intent; re-read exact destination or verify fresh native sources without publishing temporary outages; "
     "commit result; finish workspace intent only after checked destination."),
    ("extended_stage_and_publish_ack",
     (("r2_ci_extended_transfer.h", "r2_ci_extended_transfer_step_range"),),
     (NATIVE, ("queue", "ci_queue_meta"),
      ("workspace", "ci_extended_decision_v1 ci_extended_manifest_v1 ci_extended_frame_v1 ci_extended_verify_v1"),
      ("index", "ci_extended_manifest_v1 ci_extended_frame_v1 ci_extended_verify_v1 ci_extended_result_v1 ci_extended_delivery_source_v1 ci_extended_delivery_proof_v1")),
     "Read accepted sealed source; exact result replay or staged destination header/frames; verify durable manifest and native freshness; commit result/proof before workspace finish."),
)


def boundary_catalog(source_root, derived_catalogs, native_catalogs=None):
    root = Path(source_root).resolve(strict=True)
    sources, texts, errors = {}, {}, []
    for name, expected in SOURCE_BLOBS.items():
        path = root / name
        if not path.is_file() or path.is_symlink():
            errors.append("missing reviewed boundary source: " + name)
            continue
        data = path.read_bytes()
        actual = hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()
        sources[name] = {"expected_blob": expected, "actual_blob": actual}
        texts[name] = data.decode("utf-8")
        if actual != expected:
            errors.append("boundary source review differs: " + name)
    catalogs = dict(derived_catalogs)
    if native_catalogs is not None:
        catalogs.update(native_catalogs)
    rows = []
    for label, symbols, references, order in BOUNDARIES:
        locations, checked, unobserved, missing = [], [], [], []
        for name, symbol in symbols:
            matches = list(re.finditer(r"\b" + re.escape(symbol) + r"\s*\(", texts.get(name, "")))
            if not matches:
                errors.append(label + ": missing source symbol " + symbol)
            else:
                locations.append({"path": name, "symbol": symbol,
                                  "first_reference_line": texts[name].count("\n", 0, matches[0].start()) + 1})
        for role, names in references:
            for name in names.split():
                item = {"role": role, "table": name}
                if role not in catalogs:
                    unobserved.append(item)
                elif name not in catalogs[role]["tables"]:
                    missing.append(item)
                else:
                    checked.append(item)
        if missing:
            errors.append(label + ": missing role-local boundary object")
        rows.append({"boundary": label, "source_locations": locations, "transaction_order": order,
                     "observed_tables": checked, "unobserved_tables": unobserved, "missing_tables": missing})
    if any(row["unobserved_tables"] for row in rows) and native_catalogs is not None:
        errors.append("incomplete boundary owner catalog")
    return {"status": "different" if errors else "matched",
            "scope": "reviewed original cross-owner boundaries and role-local catalog references; not exhaustive intra-owner SQL or executed transaction proof",
            "native_catalog_observed": native_catalogs is not None,
            "source_receipts": sources, "boundaries": rows, "errors": errors}
