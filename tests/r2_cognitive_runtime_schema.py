"""Source-declared table ownership for the current original three-role runtime.

This inventory follows r2_ci_runtime_prepare and the scheduler's subsequent
r2_ci_runtime_set_publish, including delegated initializers. It does not
substitute for SQLite's actual table, FK, index or compiled program catalog.
Internal SQLite tables such as sqlite_sequence are excluded by that catalog.
"""

from r2_cognitive_topology_inventory import name_key

# Reviewed against source checkpoint ca99e7ee9e23ad58c7aa2ce57386d3996721fd5a.
# Shared schema declarations are deliberately listed in both owning roles.
STAGE = ("r2_ci_extended_stage_schema.h", "r2_ci_extended_stage_init",
         "ci_extended_manifest_v1 ci_extended_frame_v1 ci_extended_verify_v1 ci_extended_stage_epoch_v1")
MANIFEST = ("r2_ci_cumulative_manifest_store.h", "r2_ci_manifest_store_init",
            "ci_cumulative_manifest ci_cumulative_manifest_source ci_cumulative_manifest_page ci_cumulative_manifest_identity")
DECLARATIONS = {
    "workspace": (
        ("r2_ci_workspace.h", "r2_ci_workspace_db_init", "ci_workspace_meta ci_workspace_item"),
        ("r2_ci_thread.h", "r2_ci_thread_init", "ci_thread ci_thread_dep"),
        ("r2_ci_delivery.h", "r2_ci_delivery_workspace_init", "ci_delivery"),
        ("r2_ci_prospective.h", "r2_ci_trigger_init", "ci_trigger"),
        ("r2_ci_concept_thread.h", "r2_ci_concept_thread_init", "ci_concept_checkpoint"),
        ("r2_ci_reasoning_receipt.h", "r2_ci_reasoning_init", "ci_concept_reasoning ci_concept_reasoning_source"),
        ("r2_ci_concept_rotation_cursor.h", "r2_ci_concept_rotation_cursor_init", "ci_concept_rotation_receipt"),
        ("r2_ci_concept_rotation_gap.h", "r2_ci_concept_rotation_gap_init", "ci_concept_rotation_gap"),
        ("r2_ci_concept_comparison_cursor.h", "r2_ci_concept_comparison_cursor_init", "ci_concept_comparison_receipt"),
        ("r2_ci_knowledge_intent.h", "r2_ci_knowledge_intent_init", "ci_concept_knowledge_intent"),
        ("r2_ci_cumulative_review.h", "r2_ci_cumulative_init",
         "ci_cumulative_session ci_cumulative_step ci_cumulative_assessment"),
        ("r2_ci_cumulative_synthesis.h", "r2_ci_synthesis_init", "ci_cumulative_synthesis ci_cumulative_synthesis_source"),
        MANIFEST,
        ("r2_ci_extended_state.h", "r2_ci_extended_init", "ci_extended_session ci_extended_assessment ci_extended_gap "
         "ci_extended_deferred_v1 ci_extended_deferral_seal_v1 ci_extended_retry_v1 ci_extended_review_edge_v1"),
        ("r2_ci_extended_synthesis.h", "r2_ci_extended_synthesis_init", "ci_extended_synthesis"),
        ("r2_ci_audit_epoch.h", "r2_ci_audit_workspace_init", "ci_extended_audit_epoch ci_extended_audit_cursor "
         "ci_extended_root_epoch_v1 ci_extended_root_cursor_v1 ci_extended_progress_cache_v1 "
         "ci_extended_progress_rebuild_v1 ci_extended_rank_cursor_v1 ci_extended_gap_epoch_v1 ci_extended_gap_cursor_v1"),
        STAGE,
        ("r2_ci_extended_link_schema.h", "r2_ci_extended_decision_schema", "ci_extended_decision_v1"),
        ("r2_ci_history_scan.h", "r2_ci_history_scan_init", "ci_history_scan ci_history_completed"),
    ),
    "queue": (
        ("r2_ci_consolidation.h", "r2_ci_queue_init", "ci_queue_meta ci_job ci_job_claim_owner"),
        ("r2_ci_formation_queue.h", "r2_ci_formation_queue_init", "ci_formation_offer"),
    ),
    "index": (
        ("r2_ci_episode_sqlite.h", "r2_ci_init", "ci_ref ci_episode ci_member"),
        ("r2_ci_revision.h", "r2_ci_revision_init", "ci_source_revision"),
        ("r2_ci_registry.h", "r2_ci_registry_init", "ci_owner_probe"),
        ("r2_ci_consolidation.h", "r2_ci_consolidation_init", "ci_consolidation_meta ci_turn_receipt"),
        ("r2_ci_delivery.h", "r2_ci_delivery_init", "ci_change_meta ci_change"),
        ("r2_ci_turn_scan.h", "r2_ci_turn_scan_init", "ci_turn_scan ci_turn_scan_gap ci_turn_scan_queue"),
        ("r2_ci_turn_feed.h", "r2_ci_turn_feed_init", "ci_turn_feed ci_turn_gap_progress"),
        ("r2_ci_relation_sqlite.h", "r2_ci_relation_init", "ci_relation"),
        ("r2_ci_association.h", "r2_ci_assoc_init", "ci_association"),
        ("r2_ci_candidate.h", "r2_ci_candidate_init", "ci_candidate ci_candidate_evidence"),
        ("r2_ci_formation_result.h", "r2_ci_formation_index_init", "ci_formation_result"),
        ("r2_ci_candidate_cues.h", "r2_ci_candidate_cues_init", "ci_candidate_cue"),
        ("r2_ci_cue_reconcile.h", "r2_ci_cue_reconcile_init", "ci_cue_event ci_cue_reconcile_state ci_cue_reconcile_candidate"),
        ("r2_ci_history_epoch.h", "r2_ci_history_epoch_init", "ci_history_epoch ci_history_epoch_barrier ci_history_candidate_epoch ci_revision_epoch_pending ci_revision_epoch_checked"),
        ("r2_ci_history_focus.h", "r2_ci_history_focus_init", "ci_history_focus"),
        ("r2_ci_history_rotation.h", "r2_ci_history_rotation_init", "ci_history_rotation_pass ci_history_rotation_root"),
        ("r2_ci_history_reduce.h", "r2_ci_history_reduce_init", "ci_history_reduction"),
        ("r2_ci_inventory_state.h", "r2_ci_inventory_init", "ci_inventory_extra_epoch ci_inventory_pass ci_inventory_source"),
        ("r2_ci_inventory_native_state.h", "r2_ci_inventory_native_init",
         "ci_inventory_membership_epoch ci_inventory_native_pass ci_inventory_native_source"),
        ("r2_ci_audit_epoch.h", "r2_ci_audit_index_init", "ci_extended_audit_epoch"),
        ("r2_ci_basis_state.h", "r2_ci_basis_init", "ci_basis_reaffirmation"),
        ("r2_ci_knowledge_result.h", "r2_ci_knowledge_result_init", "ci_knowledge_result ci_knowledge_result_source"),
        MANIFEST,
        STAGE,
        ("r2_ci_extended_link_schema.h", "r2_ci_extended_result_schema", "ci_extended_result_v1"),
        ("r2_ci_extended_link_schema.h", "r2_ci_extended_observation_schema",
         "ci_extended_delivery_epoch_v1 ci_extended_delivery_source_v1 ci_extended_delivery_proof_v1"),
        ("r2_ci_runtime.h", "r2_ci_runtime_set_publish", "ci_runtime_set_v1"),
    ),
}
APPLICATION_IDS = {"workspace": 1379021655, "queue": 1379021656, "index": 1379021641}


def declared_tables():
    result = {}
    for role, declarations in DECLARATIONS.items():
        tables = {}
        for path, initializer, names in declarations:
            for name in names.split():
                if name in tables:
                    raise ValueError("duplicate source declaration in " + role + ": " + name)
                tables[name] = {"source": path, "initializer": initializer}
        result[role] = tables
    return result


def compare_runtime_inventory(catalog, *, source_root=None, complete_objects=False):
    """Retain exact table differences and unresolved actual catalog evidence.

    This is an acceptance-fixture comparison, not a runtime initializer or
    migration. A matching result does not establish application SQL parity.
    """
    expected = declared_tables()
    if set(catalog["roles"]) != set(expected):
        raise ValueError("original schema inventory requires all three roles")
    roles, errors, collisions = {}, [], {}
    for role, declarations in expected.items():
        actual = catalog["roles"][role]
        tables = actual["tables"]
        missing = sorted(set(declarations) - set(tables))
        extra = sorted(set(tables) - set(declarations))
        if missing or extra or len(tables) != len(set(tables)):
            errors.append(role + ": table inventory differs")
        if actual["application_id"] != APPLICATION_IDS[role] or actual["user_version"] != 1:
            errors.append(role + ": application/schema version differs")
        table_keys = {name_key(name) for name in tables}
        unresolved_fk = [edge for edge in actual["foreign_keys"] if name_key(edge["target"]) not in table_keys]
        if (unresolved_fk or actual["compile_failures"] or actual["unresolved_schema_accesses"] or
                actual["unobserved_schema_programs"]):
            errors.append(role + ": unresolved catalog dependencies")
        roles[role] = {"source_tables": declarations, "actual_table_count": len(tables),
                       "missing": missing, "extra": extra, "unresolved_foreign_keys": unresolved_fk}
        for name in declarations:
            collisions.setdefault(name, []).append(role)
    shared = {name: sorted(owners) for name, owners in collisions.items() if len(owners) > 1}
    observed_shared = {name: sorted(owners) for name, owners in catalog["table_name_collisions"].items()}
    if shared != observed_shared:
        errors.append("original role-local table collisions differ")
    report = {"errors": errors, "roles": roles, "source_table_name_collisions": shared,
              "scope": "source table ownership and actual catalog completeness; not native application equivalence"}
    if complete_objects:
        from r2_cognitive_runtime_objects import compare_schema_ownership, source_receipt
        ownership = compare_schema_ownership(catalog, expected)
        report["explicit_schema_ownership"] = ownership
        errors.extend(ownership["errors"])
        if source_root is None:
            raise ValueError("complete original catalog comparison requires exact initializer source root")
        source = source_receipt(source_root)
        report["initializer_source"] = source
        if source["status"] != "matched":
            errors.append("original reviewed initializer sources differ")
        report["scope"] = "original explicit schema object/FK ownership and source binding; not native executable equivalence"
    report["status"] = "matched" if not errors else "different"
    return report
