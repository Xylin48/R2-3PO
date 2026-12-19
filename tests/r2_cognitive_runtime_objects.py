"""G02 original (three-file) schema ownership, reviewed at the exact source cut.

Names are from the original initializer DDL, including expansion of the
legacy (empty-prefix) stage macros and the audit/root/deferral macros.
The experimental r2w_/r2i_ names are not original schema objects.
The old history epoch triggers dropped by the initializer are not expected.
Implicit sqlite_autoindex objects are represented by their table SQL hash,
not treated as independently declared SQL programs.
"""
from collections import Counter, defaultdict
import hashlib
from pathlib import Path

REVIEWED_SOURCE = "cc70aff4733f31ca3194f7cc02c2c0b39bea3b0e"

# Pin the reviewed initializer sources, not the test driver's Git revision.
# A different candidate must reconcile source changes before claiming G02.
SOURCE_BLOBS = {
    "r2_ci_association.h": "877f76245cfa149a9dffb6ac4ee435b363749125",
    "r2_ci_audit_epoch.h": "53970e5af6120daca38d8ac8ed72144fc162c857",
    "r2_ci_basis_state.h": "8dcda7f47f6962bbc8e33334ed6b78e0a77e51c6",
    "r2_ci_candidate.h": "ef8db7263991c1a4a4f9e0445edafecf74286140",
    "r2_ci_candidate_cues.h": "8e387c021d0f7bc35a4f4afba8ab357366b6ee78",
    "r2_ci_concept_comparison_cursor.h": "fe9476334bc5b6de7129d03ed6567ad95155877b",
    "r2_ci_concept_rotation_cursor.h": "52e2d633f6ffe91677894dea8b14ed36681905be",
    "r2_ci_concept_rotation_gap.h": "73244db14a79ebe1cdb24cb0732acaa64cbd95e5",
    "r2_ci_concept_thread.h": "dab381abd13a58894b3fa81737e1abb9b356df8d",
    "r2_ci_consolidation.h": "a2c488656c9b5029a2dc0b455e47fb384eacea0f",
    "r2_ci_cue_reconcile.h": "87b457f27c389dff2f8566a2e793bd2bfab27bbb",
    "r2_ci_cumulative_manifest_store.h": "598fc368c93a16e68c608f8e043f8ce737d25217",
    "r2_ci_cumulative_review.h": "ca69c0e7b0ce578b18607b394e37603da992d2cc",
    "r2_ci_cumulative_synthesis.h": "5a2cb10d91c620167d147096919072991a7f3d71",
    "r2_ci_delivery.h": "f4d1490065dea1439ce8c1f1cbcf0cdaedaaae94",
    "r2_ci_episode_sqlite.h": "2f4453baf0762ce986193e9c02ab7ad30042a7b7",
    "r2_ci_extended_link_schema.h": "a9ae3aec182740c41d2d026ee527ec8aeabbb9e9",
    "r2_ci_extended_stage_schema.h": "a3c23fbcbe4bf0073bc0563a5d1c2bf0e69c722d",
    "r2_ci_extended_state.h": "64b7dc20b291e7519e7bdc13db84c46b97c1f577",
    "r2_ci_extended_synthesis.h": "6d7d9792830e81ae5f2284211272631a92d42016",
    "r2_ci_formation_queue.h": "0b3a3a627881c002f133bc01e6256a8bbd2a9d41",
    "r2_ci_formation_result.h": "2c2589e0243d8896d8f0d85c5a787262504c45db",
    "r2_ci_history_epoch.h": "149023c8cb2caec651470d62243eb7b9f33cc438",
    "r2_ci_history_focus.h": "7452f9e30dd281ead586682ef508503c300c1034",
    "r2_ci_history_reduce.h": "8679c5993d391549d556254cb8894d8ce23bc45b",
    "r2_ci_history_rotation.h": "4f585be9652a4b3bfb67cfaadf10729f38cee13a",
    "r2_ci_history_scan.h": "37ac460271813337e63695a157bdfb44c257b709",
    "r2_ci_inventory_native_state.h": "4626bb9acb7bf6b1a50a926d312253a1b89c635e",
    "r2_ci_inventory_state.h": "76095007b52ad0db6ed1a8c11404a92aa75c4cae",
    "r2_ci_knowledge_intent.h": "aff7d28397d76503a0fe11e5ff5511abc1637267",
    "r2_ci_knowledge_result.h": "260938bf13640e6e1e2eb2d7a38e7989d84c0985",
    "r2_ci_prospective.h": "5f10ed813d42e1dc8a5c713a0b594c33320c4fef",
    "r2_ci_prospective_scan.h": "d0cf2accf7968891fed2ad6f72ec227fdd720eb4",
    "r2_ci_reasoning_receipt.h": "e1cb47143ea200c3e1adcadbf1a414e0bcb37aec",
    "r2_ci_registry.h": "d1e8e9cff2c3f4e09acaee5db07ca781987f1f94",
    "r2_ci_relation_sqlite.h": "251414921d4c83c865a086e850ee92125139391a",
    "r2_ci_revision.h": "4c3a1151ac67e73e7b8ef5511f67a1f720c54116",
    "r2_ci_runtime.h": "3a3b505d6380ef33aaa49e048dd51a2d65014b95",
    "r2_ci_thread.h": "8945f3c3ec85f030586dd765817712de08c52745",
    "r2_ci_thread_reconcile.h": "40ec6b5a55715e9617c8e93d5181be3db1d8b091",
    "r2_ci_turn_feed.h": "c74d43c41b784b66309fe527cfb311a567c5415c",
    "r2_ci_turn_scan.h": "3cacdf8f3fd19f9785752125caf682d7d32b8435",
    "r2_ci_workspace.h": "2788d1db22db5e1a8e32bc37bbfd3c739bc270ea",
}

# DDL source header stem, owning table, explicitly declared names.
INDEXES = (
    ("basis_state", "ci_basis_reaffirmation", "ci_basis_candidate"),
    ("candidate", "ci_candidate", "ci_candidate_subject ci_candidate_object"),
    ("candidate", "ci_candidate_evidence", "ci_candidate_evidence_cue ci_candidate_root_cue ci_candidate_history"),
    ("candidate_cues", "ci_candidate_cue", "ci_candidate_cue_recent ci_candidate_cue_source"),
    ("concept_comparison_cursor", "ci_concept_comparison_receipt", "ci_concept_comparison_semantic"),
    ("concept_thread", "ci_concept_checkpoint", "ci_concept_checkpoint_candidate"),
    ("consolidation", "ci_job", "ci_job_ready"),
    ("cue_reconcile", "ci_cue_event", "ci_cue_event_anchor"),
    ("episode_sqlite", "ci_member", "ci_member_ref_idx"),
    ("extended_link_schema", "ci_extended_result_v1", "ci_extended_result_candidate_v1"),
    ("extended_link_schema", "ci_extended_decision_v1", "ci_extended_decision_pending ci_extended_decision_pending_receipt_v1"),
    ("extended_state", "ci_extended_gap", "ci_extended_gap_ordinal_v1 ci_extended_gap_native_v1"),
    ("extended_state", "ci_concept_checkpoint", "ci_concept_checkpoint_review_v1"),
    ("formation_queue", "ci_formation_offer", "ci_formation_pending"),
    ("formation_result", "ci_formation_result", "ci_formation_candidate"),
    ("history_reduce", "ci_candidate_evidence", "ci_candidate_history_root"),
    ("history_epoch", "ci_revision_epoch_pending", "ci_revision_epoch_pending_read ci_revision_epoch_pending_order"),
    ("history_rotation", "ci_history_rotation_root", "ci_history_rotation_order"),
    ("inventory_state", "ci_inventory_source", "ci_inventory_source_page"),
    ("inventory_state", "ci_candidate_cue", "ci_candidate_cue_offer"),
    ("knowledge_intent", "ci_concept_knowledge_intent", "ci_concept_knowledge_pending"),
    ("knowledge_result", "ci_knowledge_result", "ci_knowledge_result_candidate"),
    ("prospective", "ci_trigger", "ci_trigger_state"),
    ("prospective_scan", "ci_trigger", "ci_trigger_kind ci_trigger_source"),
    ("reasoning_receipt", "ci_concept_reasoning", "ci_concept_reasoning_pending ci_concept_reasoning_thread_status"),
    ("relation_sqlite", "ci_relation", "ci_relation_from ci_relation_to"),
    ("thread", "ci_thread_dep", "ci_thread_dep_source"),
    ("thread", "ci_thread", "ci_thread_state"),
    ("thread_reconcile", "ci_thread_dep", "ci_thread_dep_owner"),
    ("turn_scan", "ci_turn_scan_gap", "ci_turn_scan_gap_pending"),
)
TRIGGERS = (
    ("audit_epoch", "ci_ref", "ci_ref_audit_i ci_ref_audit_replace_i ci_ref_audit_u ci_ref_audit_d"),
    ("audit_epoch", "ci_source_revision", "ci_source_revision_audit_observation"),
    ("audit_epoch", "ci_owner_probe", "ci_owner_probe_audit_observation"),
    ("audit_epoch", "ci_concept_checkpoint", "ci_concept_checkpoint_audit_i ci_concept_checkpoint_audit_u ci_concept_checkpoint_audit_d"),
    ("extended_state", "ci_concept_checkpoint",
     "ci_extended_review_edge_order ci_extended_review_edge_append "
     "ci_extended_review_edge_checkpoint_update ci_extended_review_edge_checkpoint_delete"),
    ("extended_state", "ci_extended_review_edge_v1", "ci_extended_review_edge_update ci_extended_review_edge_delete"),
    ("audit_epoch", "ci_concept_reasoning", "ci_concept_reasoning_audit_i ci_concept_reasoning_audit_u ci_concept_reasoning_audit_d ci_concept_reasoning_audit_replace_i ci_concept_reasoning_audit_replace_u"),
    ("audit_epoch", "ci_extended_gap", "ci_extended_gap_epoch_i ci_extended_gap_epoch_u ci_extended_gap_epoch_d"),
    ("cue_reconcile", "ci_formation_result", "ci_cue_event_capture"),
    ("cumulative_manifest_store", "ci_cumulative_manifest", "ci_cumulative_manifest_identity_capture"),
    ("cumulative_manifest_store", "ci_cumulative_manifest_identity", "ci_cumulative_manifest_identity_update ci_cumulative_manifest_identity_delete"),
    ("delivery", "ci_owner_probe", "ci_change_owner_insert ci_change_owner_update"),
    ("delivery", "ci_source_revision", "ci_change_record_insert ci_change_record_update"),
    ("extended_link_schema", "ci_extended_delivery_source_v1", "ci_ext_delivery_i ci_ext_delivery_u ci_ext_delivery_d ci_ext_delivery_frame_i_v2 ci_ext_delivery_frame_u_v2 ci_ext_delivery_key"),
    ("extended_link_schema", "ci_extended_delivery_proof_v1", "ci_ext_delivery_proof_i ci_ext_delivery_proof_u ci_ext_delivery_proof_d"),
    ("extended_stage_schema", "ci_extended_manifest_v1", "ci_extended_verify_header_i_v1 ci_extended_verify_header_u ci_extended_verify_header_d"),
    ("extended_stage_schema", "ci_extended_frame_v1", "ci_extended_frame_integer_i_v1 ci_extended_frame_integer_u_v1 ci_extended_verify_frame_i ci_extended_verify_frame_d ci_extended_verify_frame_u"),
    ("extended_state", "ci_extended_deferral_seal_v1", "ci_extended_deferral_seal_immutable_u ci_extended_deferral_seal_immutable_d ci_extended_deferral_seal_immutable_i"),
    ("extended_state", "ci_extended_retry_v1", "ci_extended_retry_immutable_u ci_extended_retry_immutable_d ci_extended_retry_immutable_i"),
    ("history_epoch", "ci_source_revision", "ci_hist_epoch_v2_revision_insert ci_hist_epoch_v2_revision_delete ci_hist_epoch_v3_revision_update"),
    ("history_epoch", "ci_owner_probe", "ci_hist_epoch_v2_owner_insert ci_hist_epoch_v2_owner_delete ci_hist_epoch_v2_owner_update"),
    ("history_epoch", "ci_candidate_evidence", "ci_hist_epoch_v2_evidence_insert ci_hist_epoch_v2_evidence_delete ci_hist_epoch_v2_evidence_update"),
    ("history_epoch", "ci_candidate", "ci_hist_epoch_v2_candidate_update ci_hist_epoch_v2_candidate_delete"),
    ("history_epoch", "ci_ref", "ci_hist_epoch_v2_ref_update ci_hist_epoch_v2_ref_delete"),
    ("inventory_native_state", "ci_candidate_evidence", "ci_inventory_member_evidence_insert ci_inventory_member_evidence_delete ci_inventory_member_evidence_update"),
    ("inventory_native_state", "ci_candidate_cue", "ci_inventory_member_cue_insert ci_inventory_member_cue_delete ci_inventory_member_cue_update"),
    ("inventory_native_state", "ci_formation_result", "ci_inventory_member_formation_insert ci_inventory_member_formation_delete ci_inventory_member_formation_update"),
    ("inventory_native_state", "ci_candidate", "ci_inventory_member_candidate_update ci_inventory_member_candidate_delete"),
    ("inventory_state", "ci_source_revision", "ci_inventory_revision_insert ci_inventory_revision_delete ci_inventory_revision_update_v2"),
    ("inventory_state", "ci_candidate_cue", "ci_inventory_cue_insert ci_inventory_cue_delete ci_inventory_cue_update"),
    ("inventory_state", "ci_formation_result", "ci_inventory_formation_insert ci_inventory_formation_delete ci_inventory_formation_update"),
)


def generated_triggers():
    # R2_CI_AUDIT_RECORD and R2_CI_AUDIT_RECEIPT_TABLE, original roles.
    for table in ("ci_inventory_source", "ci_extended_session", "ci_extended_assessment",
                  "ci_extended_synthesis", "ci_extended_gap", "ci_concept_reasoning_source",
                  "ci_concept_knowledge_intent", "ci_cumulative_assessment", "ci_cumulative_synthesis",
                  "ci_extended_deferred_v1"):
        yield "audit_epoch", table, " ".join(table + "_audit_" + suffix for suffix in ("i", "u", "d"))
    for table in ("ci_concept_reasoning", "ci_concept_reasoning_source", "ci_concept_knowledge_intent",
                  "ci_cumulative_assessment", "ci_cumulative_synthesis", "ci_extended_assessment",
                  "ci_extended_synthesis", "ci_extended_deferral_seal_v1"):
        yield "audit_epoch", table, " ".join(table + "_deferred_audit_" + suffix for suffix in ("i", "u", "d"))
    for table in ("ci_extended_assessment", "ci_extended_synthesis", "ci_extended_deferred_v1"):
        yield "audit_epoch", table, " ".join(table + "_audit_replace_" + suffix for suffix in ("i", "u"))
    for table in ("ci_extended_deferred_v1", "ci_extended_assessment"):
        yield "audit_epoch", table, " ".join(table + "_root_epoch_" + suffix
                                             for suffix in ("i", "u", "d", "replace_i", "replace_u"))
    # R2_CI_STAGE_MUTATIONS with the original empty prefix in BOTH files.
    for table in ("ci_extended_manifest_v1", "ci_extended_frame_v1"):
        yield "extended_stage_schema", table, " ".join(table + "_stage_epoch_" + suffix + "_v1"
                                                       for suffix in ("i", "u", "d"))


# Each line: table, ordered source columns, referenced table, ordered
# referenced columns, optional ON DELETE action. All ON UPDATE actions
# in the reviewed original DDL are NO ACTION. Composite keys stay grouped.
FOREIGN_KEYS = """
ci_association edge_ref ci_relation edge_ref
ci_extended_audit_cursor thread ci_thread id
ci_extended_root_cursor_v1 thread ci_thread id
ci_extended_progress_cache_v1 thread ci_thread id
ci_extended_progress_rebuild_v1 thread ci_thread id
ci_extended_rank_cursor_v1 thread ci_thread id
ci_extended_gap_cursor_v1 thread ci_thread id
ci_basis_reaffirmation candidate ci_candidate id
ci_basis_reaffirmation subject ci_ref id
ci_basis_reaffirmation object ci_ref id
ci_candidate subject ci_ref id
ci_candidate object ci_ref id
ci_candidate_evidence candidate ci_candidate id
ci_candidate_evidence evidence ci_ref id
ci_candidate_evidence root ci_ref id
ci_candidate_cue candidate ci_candidate id
ci_candidate_cue source ci_ref id
ci_candidate_cue anchor ci_ref id
ci_candidate_cue queue,offer ci_formation_result queue,offer
ci_concept_comparison_receipt receipt ci_concept_reasoning id
ci_concept_comparison_receipt thread,version ci_concept_checkpoint thread,version
ci_concept_comparison_receipt receipt,slot ci_concept_reasoning_source receipt,slot
ci_concept_rotation_receipt thread,version ci_concept_checkpoint thread,version
ci_concept_rotation_receipt receipt,slot ci_concept_reasoning_source receipt,slot
ci_concept_rotation_gap receipt ci_concept_reasoning id
ci_concept_rotation_gap thread,version ci_concept_checkpoint thread,version
ci_concept_checkpoint thread ci_thread id
ci_job_claim_owner job ci_job id
ci_turn_receipt episode ci_episode id
ci_cue_event queue,offer ci_formation_result queue,offer
ci_cue_reconcile_candidate candidate ci_candidate id
ci_cumulative_manifest_source manifest ci_cumulative_manifest id
ci_cumulative_manifest_page manifest ci_cumulative_manifest id
ci_cumulative_session thread,start_version ci_concept_checkpoint thread,version
ci_cumulative_step thread,version ci_concept_checkpoint thread,version
ci_cumulative_step thread,start_version ci_cumulative_session thread,start_version
ci_cumulative_assessment receipt,slot ci_concept_reasoning_source receipt,slot
ci_cumulative_assessment thread,version ci_cumulative_step thread,version
ci_cumulative_assessment thread,start_version ci_cumulative_session thread,start_version
ci_cumulative_synthesis receipt ci_concept_reasoning id
ci_cumulative_synthesis prior_receipt ci_cumulative_synthesis receipt
ci_cumulative_synthesis thread,version ci_cumulative_step thread,version
ci_cumulative_synthesis thread,start_version ci_cumulative_session thread,start_version
ci_cumulative_synthesis_source synthesis ci_cumulative_synthesis receipt
ci_cumulative_synthesis_source assessment_receipt,assessment_slot ci_cumulative_assessment receipt,slot
ci_episode anchor_ref ci_ref id
ci_member episode_id ci_episode id
ci_member ref_id ci_ref id
ci_extended_result_v1 candidate ci_candidate id
ci_extended_result_v1 manifest ci_extended_manifest_v1 id
ci_extended_decision_v1 receipt ci_concept_reasoning id
ci_extended_decision_v1 manifest ci_extended_manifest_v1 id
ci_extended_delivery_epoch_v1 manifest ci_extended_manifest_v1 id
ci_extended_delivery_source_v1 manifest,position ci_extended_frame_v1 manifest,position
ci_extended_delivery_proof_v1 manifest ci_extended_result_v1 manifest
ci_extended_frame_v1 manifest ci_extended_manifest_v1 id
ci_extended_verify_v1 manifest ci_extended_manifest_v1 id
ci_extended_session thread,start_version ci_concept_checkpoint thread,version
ci_extended_assessment thread,start_version ci_extended_session thread,start_version
ci_extended_assessment thread,version ci_concept_checkpoint thread,version
ci_extended_assessment receipt,slot ci_concept_reasoning_source receipt,slot
ci_extended_gap thread ci_thread id
ci_extended_deferred_v1 thread ci_thread id
ci_extended_deferred_v1 thread,version ci_concept_checkpoint thread,version
ci_extended_deferred_v1 receipt,slot ci_concept_reasoning_source receipt,slot
ci_extended_deferral_seal_v1 receipt ci_extended_deferred_v1 receipt
ci_extended_retry_v1 thread ci_thread id
ci_extended_retry_v1 thread,version ci_concept_checkpoint thread,version
ci_extended_retry_v1 receipt ci_concept_reasoning id
ci_extended_synthesis receipt ci_concept_reasoning id
ci_extended_synthesis prior_receipt ci_extended_synthesis receipt
ci_extended_synthesis thread,start_version ci_extended_session thread,start_version
ci_extended_synthesis thread,version ci_concept_checkpoint thread,version
ci_formation_result candidate ci_candidate id
ci_history_focus candidate ci_candidate id
ci_history_reduction candidate ci_candidate id
ci_history_rotation_pass candidate ci_candidate id
ci_history_rotation_root candidate ci_candidate id
ci_history_rotation_root root ci_ref id
ci_history_completed candidate ci_history_scan candidate
ci_inventory_native_pass candidate ci_candidate id CASCADE
ci_inventory_native_source candidate ci_candidate id CASCADE
ci_inventory_native_source source ci_ref id CASCADE
ci_inventory_pass candidate ci_candidate id CASCADE
ci_inventory_source candidate ci_candidate id CASCADE
ci_inventory_source source ci_ref id CASCADE
ci_concept_knowledge_intent receipt ci_concept_reasoning id
ci_knowledge_result candidate ci_candidate id
ci_knowledge_result basis ci_basis_reaffirmation id
ci_knowledge_result_source result ci_knowledge_result id
ci_knowledge_result_source source ci_ref id
ci_trigger thread ci_thread id
ci_concept_reasoning thread,version ci_concept_checkpoint thread,version
ci_concept_reasoning_source receipt ci_concept_reasoning id
ci_relation edge_ref ci_ref id
ci_relation from_ref ci_ref id
ci_relation to_ref ci_ref id
ci_thread_dep thread ci_thread id
ci_turn_feed scan_id ci_turn_scan_queue scan_id
ci_turn_gap_progress queue ci_turn_feed queue CASCADE
ci_turn_scan_gap scan_id ci_turn_scan id
ci_turn_scan_queue scan_id ci_turn_scan id
"""


def source_receipt(root):
    root = Path(root)
    observed, differences = {}, []
    for path, expected in sorted(SOURCE_BLOBS.items()):
        file = root / path
        if not file.is_file() or file.is_symlink():
            observed[path] = None
        else:
            data = file.read_bytes()
            observed[path] = hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()
        if observed[path] != expected:
            differences.append({"path": path, "reviewed_blob": expected, "actual_blob": observed[path]})
    return {"reviewed_revision": REVIEWED_SOURCE, "observed_blobs": observed,
            "differences": differences, "status": "matched" if not differences else "different"}


def declared_objects(tables):
    result = {role: {("table", name): {"owner": name, **detail}
                     for name, detail in names.items()} for role, names in tables.items()}
    for kind, groups in (("index", INDEXES), ("trigger", (*TRIGGERS, *generated_triggers()))):
        for stem, owner, names in groups:
            source = "r2_ci_" + stem + ".h"
            roles = [role for role in tables if owner in tables[role]]
            if not roles or source not in SOURCE_BLOBS:
                raise ValueError("unmapped original schema declaration: " + owner)
            for role in roles:
                for name in names.split():
                    key = (kind, name)
                    if key in result[role]:
                        raise ValueError("duplicate role-local schema declaration: " + name)
                    result[role][key] = {"owner": owner, "source": source}
    return result


def declared_foreign_keys(tables):
    result = {role: [] for role in tables}
    for line in FOREIGN_KEYS.strip().splitlines():
        source, cols, target, references, *delete = line.split()
        roles = [role for role in tables if source in tables[role]]
        if not roles or len(cols.split(",")) != len(references.split(",")):
            raise ValueError("unmapped original FK declaration: " + line)
        for role in roles:
            if target not in tables[role]:
                raise ValueError("original FK crosses physical owner: " + line)
            result[role].append((source, tuple(cols.split(",")), target,
                                 tuple(references.split(",")), "NO ACTION", delete[0] if delete else "NO ACTION"))
    return result


def actual_foreign_keys(edges):
    groups = defaultdict(list)
    for edge in edges:
        groups[edge["source"], edge["fk"]].append(edge)
    result = []
    for (source, _), group in groups.items():
        group.sort(key=lambda edge: edge["column_position"])
        target, update, delete = (group[0][key] for key in ("target", "on_update", "on_delete"))
        if any(edge["column_position"] != i or
               (edge["target"], edge["on_update"], edge["on_delete"]) != (target, update, delete)
               for i, edge in enumerate(group)):
            raise ValueError("inconsistent actual composite foreign key")
        result.append((source, tuple(e["source_column"] for e in group), target,
                       tuple(e["target_column"] for e in group), update, delete))
    return result


def fk_detail(row):
    source, columns, target, target_columns, update, delete = row
    return {"source": source, "columns": list(columns), "target": target,
            "target_columns": list(target_columns), "on_update": update, "on_delete": delete}


def compare_schema_ownership(catalog, tables):
    """Compare role-local explicit schema programs and grouped FK declarations.

    Real SQLite catalog compilation, schema hashes and table/application
    identity checks are separate existing evidence. This does not prove
    SQL body equivalence or native executable correctness.
    """
    expected, expected_fks = declared_objects(tables), declared_foreign_keys(tables)
    errors, roles = [], {}
    namespace = defaultdict(list)
    for role, declarations in expected.items():
        actual = catalog["roles"][role]
        found = {(item["type"], item["name"]): item["owner"] for item in actual["schema_objects"]}
        missing = sorted(set(declarations) - set(found))
        extra = sorted(set(found) - set(declarations))
        different = sorted(key for key in set(found) & set(declarations)
                           if found[key].lower() != declarations[key]["owner"].lower())
        if missing or extra or different or len(found) != len(actual["schema_objects"]):
            errors.append(role + ": explicit schema objects or owners differ")
        wanted_fks, observed_fks = Counter(expected_fks[role]), Counter(actual_foreign_keys(actual["foreign_keys"]))
        absent_fks = list((wanted_fks - observed_fks).elements())
        extra_fks = list((observed_fks - wanted_fks).elements())
        if absent_fks or extra_fks:
            errors.append(role + ": foreign key declarations differ")
        def detail(key):
            return {"type": key[0], "name": key[1], **declarations[key]}
        roles[role] = {
            "expected_objects": [detail(key) for key in sorted(declarations)],
            "actual_schema_sha256": actual["schema_sha256"],
            "missing_objects": [detail(key) for key in missing],
            "extra_objects": [{"type": key[0], "name": key[1], "owner": found[key]} for key in extra],
            "different_owners": [{**detail(key), "actual_owner": found[key]} for key in different],
            "expected_foreign_keys": [{**fk_detail(row), "source_header": tables[role][row[0]]["source"]}
                                      for row in expected_fks[role]],
            "missing_foreign_keys": [fk_detail(row) for row in absent_fks],
            "extra_foreign_keys": [fk_detail(row) for row in extra_fks],
        }
        for (kind, name), item in declarations.items():
            namespace[("trigger" if kind == "trigger" else "relation") + ":" + name.lower()].append(
                (role, kind, name, item["owner"].lower()))
    shared = {key: sorted(items) for key, items in namespace.items()
              if len({item[0] for item in items}) > 1}
    observed = {key: sorted((item["role"], item["type"], item["name"], item["owner"].lower())
                            for item in items)
                for key, items in catalog["schema_object_name_collisions"].items()}
    if shared != observed:
        errors.append("original role-local schema object namespaces differ")
    return {"status": "matched" if not errors else "different", "errors": errors, "roles": roles,
            "source_schema_object_name_collisions": shared,
            "scope": "explicit original tables/indexes/triggers and grouped SQLite FK ownership; not C transaction equivalence"}
