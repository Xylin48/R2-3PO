"""Exact original selection-check instrumentation, on disposable sources only."""
import hashlib
import runpy
import sys
from pathlib import Path

# Reuse the tested wrapper generator and bounded nested trace format,
# without invoking the earlier whole-host overlay or its broad replay.
base=runpy.run_path(str(Path(__file__).with_name("g08_original_later_whole_profile.py")))
wrap=base["wrap"]
SPECS=[
("r2_ci_prepared_concept_selection.h","c74571a737cf1a8a321c084a4152a326d2846b7d",[
("r2_ci_prepared_selection_check","selection_check","p,quota,s,finish,out","finish","0"),
("r2_ci_prepared_selection_check_read","selection_callback","index,context,cut","0","0"),
("r2_ci_prepared_selection_snapshot_using_tx","selection_snapshot","p,s,layout,expected,snapshot","0","0")]),
("r2_ci_prepared_read.h","920c95e53d59eb9e7edec0ff3ae7205ca46e16c4",[
("r2_ci_prepared_read_current_mode","current_read","source,knowledge,m,proof,read,scoped,context,classify_open","classify_open","0")]),
("r2_ci_prepared_open.h","e3e08bdb10c906f5dbd6d3c2c278eb694bfddb23",[
("r2_ci_prepared_open_state_owned_using_tx","open_owned","source,target,m,full_history,proof,authenticated_current","full_history","0")]),
("r2_ci_prepared_cut.h","7991b69e87598719b02bd32d911b7ff7f28b3cca",[
("r2_ci_prepared_current_proof_tx","current_proof","source,target,m,p,out","0","0"),
("r2_ci_prepared_cut_phase_hit_tx","phase_hit","source,target,m,p,phase","phase","0"),
("r2_ci_prepared_cut_roles_snapshot_tx","role_pair","source,target,m,out","0","0")]),
("r2_ci_prepared_role.h","572801b42acb9395d0fe5dffcb1b52c5e17b0c2f",[
("r2_ci_prepared_catalog_hash_role","catalog","db,out,role","role","0"),
("r2_ci_prepared_role_identity_tx","role","db,m,role,out","role","0")]),
("r2_ci_prepared_aux_binding.h","f12458ea1415e7722bc282fcf3d2fe851579a721",[
("r2_ci_prepared_workspace_binding_proof_tx","workspace_binding","work,source,m,quota,proof,out","0","0"),
("r2_ci_prepared_workspace_identity_tx","workspace_identity","work,source,m,quota,out","0","0"),
("r2_ci_prepared_aux_integrity_mode_tx","workspace_integrity","db,m,queue,proof,writer","writer","0")]),
("r2_ci_concept_review.h","848bd0d062d672400b110a768c9531056ff24162",[
("r2_ci_concept_review_owned_tx","concept_review","db,candidate,out,layout,expected,projected","0","0")]),
("r2_ci_metacognition.h","1d96823a67831190fb8084a3105c9f249c937930",[
("r2_ci_meta_review_using_tx","meta_review","db,candidate,out,layout,expected","0","0")]),
("r2_ci_candidate.h","36de271c20f63a61a5fcc662b78201dc517bcb81",[
("r2_ci_candidate_review_tx","candidate_review","db,candidate,registry,out","registry","0")]),
("r2_ci_extended_assessment.h","f8bb115dc6a1b039b730046166c77e37233630d6",[
("r2_ci_extended_attention_using_tx","extended_attention","work,index,thread,version,review,publish_cache,review_observed_here,layout,expected,out","publish_cache","0"),
("r2_ci_extended_progress_named_tx","extended_progress","work,names,thread,version,review,out","names","0")]),
("r2_ci_inventory_state.h","ce6262a3611f150d2ac40633b6555fd81022ea96",[
("r2_ci_inventory_observed_tx","inventory_observed","db,candidate,out","0","0")]),
("r2_ci_inventory_native_state.h","4626bb9acb7bf6b1a50a926d312253a1b89c635e",[
("r2_ci_inventory_native_observed_owned_tx","native_inventory_observed","db,catalog,out,layout,expected,projected","0","0")]),
("r2_ci_extended_state.h","431caeaec2fced245293e76aa7219439a35b8d90",[
("r2_ci_extended_root_next_tx","root_next","index,expected,after,out","0","0")]),
("r2_ci_extended_gap_verify.h","6c1a8ab963b963567f4886192380d098983de92e",[
("r2_ci_extended_scope_inputs","scope_inputs","work,index,names,candidate,out","names","0"),
("r2_ci_extended_gap_resume_tx","gap_resume","work,thread,c","0","0")]),
("r2_ci_extended_root_verify.h","0db19e79f882e36748670dbd12927d0c291a458a",[
("r2_ci_extended_root_resume_tx","root_resume","work,thread,lane,c","lane","0")]),
("r2_ci_extended_rank_verify.h","350e612eb6bb179d9bb7614aea1202fd1cf15fb2",[
("r2_ci_extended_rank_load_tx","rank_load","work,thread,c","0","0")]),
("r2_ci_concept_thread.h","dab381abd13a58894b3fa81737e1abb9b356df8d",[
("r2_ci_concept_continuation_work_tx","continuation","binding,work,thread,v","0","0")]),
("r2_ci_concept_rotation_gap.h","73244db14a79ebe1cdb24cb0732acaa64cbd95e5",[
("r2_ci_concept_rotation_traversal_read_tx","rotation","work,thread,version,after","0","0")]),
("r2_ci_concept_comparison_cursor.h","fe9476334bc5b6de7129d03ed6567ad95155877b",[
("r2_ci_concept_comparison_cursor_read_tx","comparison_cursor","work,thread,version,candidate,semantic,after","semantic","0")]),
 ("r2_ci_extended_progress_cache.h","9916e962193525a4bbc1e24989e1d636391c72a1",[]),
]
# Additional scopes are confined to the original extended-progress call path.
EXTENDED = {
  "r2_ci_extended_assessment.h": [
    [
      "r2_ci_extended_assessment_hash",
      "assessment_hash",
      "s,a,out",
      "a?a->ordinal:0",
      "0"
    ],
    [
      "r2_ci_extended_assessment_read_tx",
      "assessment_read",
      "work,s,ordinal,out",
      "ordinal",
      "0"
    ],
    [
      "r2_ci_extended_progress_base_tx",
      "progress_base",
      "work,thread,version,review,out",
      "version",
      "0"
    ]
  ],
  "r2_ci_extended_state.h": [
    ["r2_ci_extended_deferred_scan_range_tx","deferral_aggregate","work,version,p,append,page","p?p->deferred_fence:0","p?p->deferred:0"],
    [
      "r2_ci_extended_review_edges_present",
      "review_edges_present",
      "work,objects",
      "0",
      "0"
    ],
    [
      "r2_ci_extended_session_hash",
      "session_hash",
      "s,out",
      "s?s->start:0",
      "0"
    ],
    [
      "r2_ci_extended_session_read_at_tx",
      "session_read",
      "work,thread,start,out",
      "start",
      "0"
    ],
    [
      "r2_ci_extended_intervening_review_tx",
      "intervening_review",
      "work,s,version",
      "version",
      "0"
    ],
    [
      "r2_ci_extended_gap_fence_tx",
      "gap_fence",
      "work,s,version,out",
      "version",
      "0"
    ],
    [
      "r2_ci_extended_retry_read_tx",
      "retry_read",
      "work,s,version,basis_fence,out",
      "version",
      "0"
    ],
    [
      "r2_ci_extended_retry_plan_tx",
      "retry_plan",
      "work,s,version,out",
      "version",
      "0"
    ],
    [
      "r2_ci_extended_gap_progress_tx",
      "gap_progress",
      "work,version,p",
      "version",
      "0"
    ],
    [
      "r2_ci_extended_deferred_progress_tx",
      "deferred_progress",
      "work,version,p",
      "version",
      "0"
    ],
    [
      "r2_ci_extended_session_plan_with_retry_tx",
      "session_plan",
      "work,thread,version,review,out,retry",
      "version",
      "0"
    ]
  ],
  "r2_ci_extended_progress_cache.h": [
    [
      "r2_ci_extended_progress_cache_hash",
      "cache_hash",
      "domain,a,b,fields,count,out",
      "count",
      "0"
    ],
    [
      "r2_ci_extended_progress_cache_scope_named",
      "cache_scope",
      "work,names,version,p,out",
      "names",
      "0"
    ],
    [
      "r2_ci_extended_progress_cache_proof",
      "cache_proof",
      "scope,epoch,version,p,out",
      "version",
      "0"
    ],
    [
      "r2_ci_extended_progress_cache_read_named_tx",
      "cache_read",
      "work,names,version,p",
      "names",
      "0"
    ]
  ]
}

def assessment_sql(text):
    """Time the exact prepare and step calls without altering the SQL or result."""
    start = text.index("static inline int r2_ci_extended_assessment_read_tx(")
    end = text.index("\n}", start) + 2
    body = text[start:end]
    prepare = "    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);"
    body = base["once"](body, prepare,
        '    uint32_t prepare_id=g08_whole_enter("assessment_prepare",ordinal);\n'
        + prepare + '\n    g08_whole_leave(prepare_id,rc,0,0);')
    first = "    if(rc==SQLITE_OK) rc=sqlite3_step(st);"
    body = base["once"](body, first, '''    if(rc==SQLITE_OK) {
        uint32_t step_id=g08_whole_enter("assessment_step",ordinal);
        rc=sqlite3_step(st);
        g08_whole_leave(step_id,rc,0,0);
    }''')
    last = "        rc=ok?sqlite3_step(st):SQLITE_ERROR;"
    body = base["once"](body, last, '''        if(ok) {
            uint32_t done_id=g08_whole_enter("assessment_done",ordinal);
            rc=sqlite3_step(st);
            g08_whole_leave(done_id,rc,0,0);
        } else rc=SQLITE_ERROR;''')
    return text[:start] + body + text[end:]

def extended_state_sql(text):
    """Time the actual SQLite calls in deferred, retry and scan readers."""
    scopes = {
        "r2_ci_extended_deferred_progress_tx": "deferral_presence",
        "r2_ci_extended_deferred_scan_range_tx": "deferral_scan",
        "r2_ci_extended_retry_read_tx": "retry_receipt",
    }
    for name, scope in scopes.items():
        start = text.index("static inline int " + name + "(")
        end = text.index("\n}", start) + 2
        body = text[start:end]
        for api, suffix in (("sqlite3_prepare_v2", "_prepare"), ("sqlite3_step", "_step"),
                            ("r2_ci_scalar", "_schema")):
            body = body.replace(api + "(", "g08_sql" + suffix + '("' + scope + suffix + '",')
        text = text[:start] + body + text[end:]
    start = text.index("static inline int r2_ci_extended_retry_read_tx(")
    helpers = r"""
static inline int g08_sql_prepare(const char *scope,sqlite3 *db,const char *sql,int size,sqlite3_stmt **out,const char **tail)
{
    uint32_t id=g08_whole_enter(scope,0);
    int rc=sqlite3_prepare_v2(db,sql,size,out,tail);
    g08_whole_leave(id,rc,0,0);
    return rc;
}
static inline int g08_sql_step(const char *scope,sqlite3_stmt *stmt)
{
    uint32_t id=g08_whole_enter(scope,0);
    int rc=sqlite3_step(stmt);
    g08_whole_leave(id,rc,0,0);
    return rc;
}
static inline int g08_sql_schema(const char *scope,sqlite3 *db,const char *sql,int64_t *out)
{
    uint32_t id=g08_whole_enter(scope,0);
    int rc=r2_ci_scalar(db,sql,out);
    g08_whole_leave(id,rc,0,0);
    return rc;
}
"""
    return text[:start] + helpers + "\n" + text[start:]


def main(root):
    for name,pin,specs in SPECS:
        p=root/name
        data=p.read_bytes()
        assert base["gitblob"](data)==pin,(name,base["gitblob"](data),pin)
        s=data.decode("utf-8")
        if name=="r2_ci_extended_assessment.h": s=assessment_sql(s)
        if name=="r2_ci_extended_state.h": s=extended_state_sql(s)
        for spec in [*EXTENDED.get(name, ()), *specs]: s=wrap(s,spec)
        p.write_bytes(s.encode("utf-8"))
    (root/"tests/g08_whole_trace_support.h").write_text(base["SUPPORT"])

if __name__=="__main__":
    main(Path(sys.argv[1]))
