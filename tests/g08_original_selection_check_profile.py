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
 ("r2_ci_history_epoch.h","5d638ff152804646a754ec4fb6be5da1e5843cbd",[]),
 ("r2_ci_cue_reconcile.h","aae563ca63a3c8febcfc0ecf459d327ae906d916",[]),
]
EXTRA = {
  "r2_ci_inventory_state.h": [
    [
      "r2_ci_inventory_present",
      "inventory_present",
      "db",
      "0",
      "0"
    ],
    [
      "r2_ci_inventory_boundary_tx",
      "inventory_boundary",
      "db,candidate,out",
      "candidate",
      "0"
    ],
    [
      "r2_ci_inventory_read_tx",
      "inventory_pass_row",
      "db,candidate,out",
      "candidate",
      "0"
    ]
  ],
  "r2_ci_inventory_native_state.h": [
    [
      "r2_ci_inventory_native_present",
      "native_present",
      "db",
      "0",
      "0"
    ],
    [
      "r2_ci_inventory_native_read_tx",
      "native_pass_row",
      "db,candidate,out",
      "candidate",
      "0"
    ]
  ],
  "r2_ci_history_epoch.h": [
    [
      "r2_ci_epoch_pending_max_tx",
      "pending_epoch",
      "db,kind,candidate,base,out",
      "kind",
      "0"
    ],
    [
      "r2_ci_history_epoch_read_tx",
      "history_epoch",
      "db,candidate,out",
      "candidate",
      "0"
    ]
  ],
  "r2_ci_cue_reconcile.h": [
    [
      "r2_ci_cue_coverage_tx",
      "cue_coverage",
      "db,candidate,pending,older",
      "candidate",
      "0"
    ]
  ],
  "r2_ci_candidate.h": [
    [
      "r2_ci_candidate_window_tx",
      "candidate_window",
      "db,candidate,before,through",
      "candidate",
      "0"
    ]
  ]
}

def main(root):
    for name,pin,specs in SPECS:
        p=root/name
        data=p.read_bytes()
        assert base["gitblob"](data)==pin,(name,base["gitblob"](data),pin)
        s=data.decode("utf-8")
        for spec in [*EXTRA.get(name, ()), *specs]: s=wrap(s,spec)
        p.write_bytes(s.encode("utf-8"))
    (root/"tests/g08_whole_trace_support.h").write_text(base["SUPPORT"])

if __name__=="__main__":
    main(Path(sys.argv[1]))
