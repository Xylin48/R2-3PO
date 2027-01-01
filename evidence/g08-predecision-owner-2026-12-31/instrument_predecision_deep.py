"""Diagnostic overlay for the disposable original control snapshot."""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
scopes = {
    "r2_ci_prepared_extended_build.h": ["r2_ci_prepared_extended_build_step", "r2_ci_prepared_extended_build_scoped_tx"],
    "r2_ci_extended_audit_cursor.h": ["r2_ci_extended_audit_durable_owned_snapshot_tx", "r2_ci_extended_audit_epochs", "r2_ci_extended_audit_resume_tx"],
    "r2_ci_extended_audit.h": ["r2_ci_extended_audit_begin_owned_tx", "r2_ci_extended_audit_dependency_mode", "r2_ci_extended_audit_synthesis_mode"],
    "r2_ci_extended_manifest.h": ["r2_ci_extended_manifest_export_completed_owned_tx", "r2_ci_extended_manifest_export_next_owned_tx"],
    "r2_ci_extended_stage.h": ["r2_ci_stage_begin_named_tx", "r2_ci_stage_append_expected_named_tx", "r2_ci_stage_verify_durable_named_tx"],
    "r2_ci_extended_decision.h": ["r2_ci_extended_offer_owned_tx"],
    "r2_ci_prepared_cut.h": ["r2_ci_prepared_current_proof_tx"],
    "r2_ci_prepared_aux_binding.h": ["r2_ci_prepared_workspace_reserve_current", "r2_ci_prepared_workspace_write_begin_tx", "r2_ci_prepared_workspace_write_end_tx"],
    "r2_ci_prepared_open.h": ["r2_ci_prepared_open_state_owned_tx"],
    "r2_ci_concept_thread.h": ["r2_ci_concept_continuation_work_tx"],
    "r2_ci_concept_review.h": ["r2_ci_concept_review_owned_tx"],
}
for name, functions in scopes.items():
    path = root / name
    code = path.read_text()
    first = code.index("#include")
    code = code[:first] + '#include "g08_owner_clock.h"\n' + code[first:]
    for func in functions:
        pattern = rf"(?m)^(static inline [^\n]*\b{func}\([^{{;]*?\)\s*\{{)"
        root_scope = int(func == "r2_ci_prepared_extended_build_step")
        code, matches = re.subn(pattern, rf"\1\n    G08_SCOPE({root_scope});", code)
        if matches != 1:
            raise ValueError((name, func, matches))
    if name == "r2_ci_prepared_extended_build.h":
        for db, statement, label in (
            ("source", "BEGIN IMMEDIATE;", "source-reserve"),
            ("knowledge", "BEGIN;", "knowledge-read-begin"),
            ("work", "COMMIT;", "workspace-commit"),
        ):
            prev = f'sqlite3_exec({db},"{statement}",NULL,NULL,NULL)'
            assert code.count(prev) == 1, label
            code = code.replace(prev, f'g08_sql({db},"{statement}","{label}")')
    path.write_text(code)
