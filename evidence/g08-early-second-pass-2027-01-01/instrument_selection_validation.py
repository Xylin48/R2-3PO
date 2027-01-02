"""Time individual validation operations without changing the reserved snapshots."""
from pathlib import Path
import sys

path = Path(sys.argv[1]) / "r2_ci_prepared_concept_selection.h"
source = path.read_text()
first = source.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_snapshot_using_tx(")
last = source.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_payload(", first)
body = source[first:last]
probes = {
    "selection_continuation": "r2_ci_concept_continuation_work_tx(&b,work,s->thread,&v)",
    "selection_decision_pending": "r2_ci_decision_thread_pending_query(work,s->thread)",
    "selection_rotation": "r2_ci_concept_rotation_traversal_read_tx(work,s->thread,s->version,rotation)",
    "selection_comparison_cursor": "r2_ci_concept_comparison_cursor_read_tx(work,s->thread,s->version,v.saved.candidate,0,&comparison)",
    "selection_review": "r2_ci_concept_review_owned_tx(index,v.saved.candidate,&v.current,\n        layout,expected,&tokens)",
    "selection_extended_attention": "r2_ci_extended_attention_using_tx(work,index,s->thread,s->version,&v.current,0,1,\n        layout,expected,&attention)",
    "selection_scope_inputs": "r2_ci_extended_scope_inputs(work,index,R2_CI_STAGE_NAMES_LEGACY,\n            attention.progress.session.candidate,&scopes)",
    "selection_gap_current": "r2_ci_extended_gap_work_current(work,s->thread,&s->gap_cursor)",
    "selection_gap_replay": "r2_ci_extended_gap_resume_tx(work,s->thread,&proof)",
    "selection_root_current": "r2_ci_extended_root_work_current(work,s->thread,lane,c,0)",
    "selection_root_replay": "r2_ci_extended_root_resume_tx(work,s->thread,lane,&proof)",
    "selection_rank_read": "r2_ci_extended_rank_load_tx(work,s->thread,&rank)",
    "selection_workspace_binding": "r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding)",
    "selection_snapshot": "r2_ci_prepared_selection_snapshot_using_tx(p,c->selection,\n            r2_ci_prepared_knowledge_read_bound,cut,c->finish?&snapshot:NULL)",
}

for label, expression in probes.items():
    assert body.count(expression) == 1, label
    body = body.replace(expression, f'G08_VALIDATION_PHASE("{label}", {expression})')

step = body.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_step(")
checks = (
    ("selection_before_observe", "rc=r2_ci_prepared_selection_check(p,quota,s,0,NULL)"),
    ("selection_after_observe", "return r2_ci_prepared_selection_check(p,quota,s,0,NULL)"),
    ("selection_finish_after_observe", "rc=r2_ci_prepared_selection_check(p,quota,s,1,&review)"),
)
steps = body[step:]
for label, statement in checks:
    assert steps.count(statement) == 1, label
    start = statement.index("r2_ci_prepared_selection_check")
    steps = steps.replace(statement, statement[:start] + f'G08_VALIDATION_PHASE("{label}", {statement[start:]})')

macro = r'''
#define G08_VALIDATION_PHASE(label, expression) __extension__ ({ \
    G08Scope measured __attribute__((cleanup(g08_stop))); \
    g08_start(&measured, (label), 0); \
    (expression); \
})

'''
path.write_text(source[:first] + macro + body[:step] + steps +
                "#undef G08_VALIDATION_PHASE\n" + source[last:])
