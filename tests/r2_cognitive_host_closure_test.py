#!/usr/bin/env python3
"""Scoped regressions of actual host closure source, not executable acceptance."""
import ast
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "tests"


def functions(path, names, namespace):
    """Compile actual selected definitions without importing the full core fixture."""
    tree = ast.parse(path.read_text(encoding="utf-8"))
    selected = []
    for node in tree.body:
        if isinstance(node, ast.FunctionDef) and node.name in names:
            selected.append(node)
        elif isinstance(node, ast.Assign) and any(
                isinstance(t, ast.Name) and t.id in names for t in node.targets):
            selected.append(node)
    future = ast.parse("from __future__ import annotations").body
    exec(compile(ast.Module(body=future + selected, type_ignores=[]), str(path), "exec"), namespace)
    assert names <= namespace.keys()
    return namespace


class HostClosureTests(unittest.TestCase):
    def test_optional_rotation_against_original(self):
        # Execute the actual two experimental dispatch blocks and original
        # reference helper. Only the callbacks and owner state are stubs.
        source = (ROOT / "r2_ci_scheduler_runtime.h").read_text()
        original = source[source.index("typedef int (*R2CIOptionalTick)"):
                          source.index("/* Production consumes a one-candidate")]
        blocks = {}
        for mode in ("single", "prepared"):
            source = (TESTS / ("r2_ci_" + mode + "_host_experiment.h")).read_text()
            start = source.index("    if(!h->maintenance_due) {")
            end = source.index("    if(r2_cognitive_scheduler_yield(NULL)) {", start)
            blocks[mode] = source[start:end]
        code = r"""
#include <assert.h>
#include <stdint.h>
typedef struct {
    int formation_first,maintenance_due,optional,formation,reasoning,calls[2],count;
    int recovery_pause,inject_recovery;
    uint64_t work_ms;
} R2CISchedulerRuntime;
enum { R2_CI_IDLE_PAUSE_MS = 1000 };
static uint64_t r2_log_elapsed_ms(void) { return 7; }
static int form(R2CISchedulerRuntime *h,uint64_t now)
{ (void)now; h->calls[h->count++]=1;
  if(h->inject_recovery) {h->recovery_pause=1;return 0;} return h->formation; }
static int reason(R2CISchedulerRuntime *h,uint64_t now)
{ (void)now; h->calls[h->count++]=0;
  if(h->inject_recovery) {h->recovery_pause=1;return 0;} return h->reasoning; }
static int oldform(R2CISchedulerRuntime *h,uint64_t now,uint64_t *last,int *attempted)
{ (void)last;(void)attempted;return form(h,now); }
static int oldreason(R2CISchedulerRuntime *h,uint64_t now,uint64_t *last,int *attempted)
{ (void)last;(void)attempted;return reason(h,now); }
""" + original
        for mode, block in blocks.items():
            code += ("\n#define r2_" + mode + "_host_formation_tick form\n#define r2_" +
                     mode + "_host_reasoning_tick reason\nstatic unsigned " + mode +
                     "(R2CISchedulerRuntime *h,uint64_t now) {\n" +
                     ("uint64_t started=2;\n" if mode == "prepared" else "") +
                     block + "return 0;\n}\n")
        code += r"""
int main(void) {
    for(int first=0;first<2;first++) for(int f=0;f<2;f++) for(int r=0;r<2;r++) {
        R2CISchedulerRuntime old={.formation_first=first,.formation=f,.reasoning=r};
        R2CISchedulerRuntime a=old,b=old;
        uint64_t last=0;int attempted=0;
        int used=r2_ci_scheduler_optional_tick(&old,0,&last,&attempted,
            &old.formation_first,oldform,oldreason);
        assert(single(&a,0)==0 && prepared(&b,0)==0);
        R2CISchedulerRuntime variants[]={a,b};
        for(unsigned i=0;i<2;i++) {
            R2CISchedulerRuntime *v=&variants[i];
            assert(v->formation_first==old.formation_first && v->count==old.count);
            assert(v->calls[0]==old.calls[0] && v->calls[1]==old.calls[1]);
            assert(v->maintenance_due==used && v->optional==used);
        }
        if(used) {
            single(&a,1);prepared(&b,1);
            assert(a.count==old.count && b.count==old.count);
        }
    }
    for(int first=0;first<2;first++) {
        R2CISchedulerRuntime h={.formation_first=first,.formation=1,.reasoning=1,.inject_recovery=1};
        assert(prepared(&h,0)==R2_CI_IDLE_PAUSE_MS);
        assert(h.count==1 && h.calls[0]==first && h.recovery_pause);
        assert(h.maintenance_due==1 && h.optional==0 && h.formation_first==first);
        assert(h.work_ms==5);
        /* The next clean slice owes maintenance, not another optional attempt. */
        h.recovery_pause=0;h.inject_recovery=0;
        assert(prepared(&h,1)==0 && h.count==1);
    }
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "policy.c"
            binary = path.with_suffix("")
            path.write_text(code)
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(path), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_pending_placement_and_owner_first(self):
        observed = []
        fixture = SimpleNamespace(REPLY="fixture reply", runtime_environment=lambda *args: {
            "R2_COGNITIVE_WORKSPACE": "legacy", "R2_COGNITIVE_QUEUE": "legacy",
            "R2_COGNITIVE_INDEX": "legacy"})
        for prepared, single, owner_first in ((False, False, False), (True, False, False),
                                               (False, True, True)):
            commands = []
            def popen(argv, **kw):
                output, env = kw["stdout"], kw["env"]
                self.assertEqual("R2_TEST_PREPARED_LAYOUT" in env, prepared)
                self.assertEqual("R2_TEST_SINGLE_LAYOUT" in env, single)
                self.assertEqual("R2_COGNITIVE_QUEUE" in env, not (prepared or single))
                def emit(line):
                    output.write(line + "\n")
                    output.flush()
                emit("R2-3PO ONLINE")
                emit("Recurrent storage coordinator attached")
                if prepared:
                    emit("[R2 Prepared Scheduler]")
                if single:
                    emit("[R2 Single Scheduler]")
                proc = SimpleNamespace(code=None)
                def write(command):
                    commands.append(command.strip())
                    if command.startswith("talk "):
                        emit("R2-3PO: " + fixture.REPLY)
                    elif command == "diary\n":
                        emit("Diary operation completed.")
                    elif command == "exit\n":
                        emit("[R2-3PO shut down.]")
                        proc.code = 0
                proc.stdin = SimpleNamespace(write=write, flush=lambda: None, close=lambda: None)
                proc.poll = lambda: proc.code
                proc.wait = lambda **kw: proc.code
                proc.kill = lambda: None
                return proc
            def progress(workspace, cohorts, **flags):
                observed.append((cohorts, flags))
                return {"cohorts": {"pending": {"remaining": 0}}}
            ns = functions(TESTS / "r2_cognitive_compatibility.py", {"run_case"}, {
                "fixture": fixture, "os": os, "subprocess": SimpleNamespace(Popen=popen, PIPE=None, STDOUT=None),
                "CONTEXT": 8192, "await_condition": lambda proc, log, cb, *args, **kw: self.assertTrue(cb()),
                "turn_processed": lambda *args, **kw: True, "owner_write_processed": lambda *args: True,
                "owner_diary_processed": lambda *args: True})
            with tempfile.TemporaryDirectory() as directory, patch.dict(sys.modules, {
                    "r2_cognitive_workload_progress": SimpleNamespace(progress=progress)}):
                path = Path(directory)
                ns["run_case"](path / "binary", path, "url", "final", True, True, path / "log",
                               10, ("action", "name", "data", "diary"), prepared_layout=prepared,
                               single_layout=single, pending_ids={7, 8}, owner_before_marker=owner_first)
            self.assertEqual(commands, (["talk action", "diary", "talk final", "exit"] if owner_first
                                        else ["talk final", "talk action", "diary", "exit"]))
            self.assertEqual(observed[-1], ({"pending": {7, 8}},
                {"prepared_layout": prepared, "single_layout": single}))

    def test_exact_model_boundary(self):
        receipt = functions(TESTS / "r2_cognitive_workload_receipts.py", {"digest", "foreground_request"},
                            {"json": json, "hashlib": hashlib})
        ns = functions(TESTS / "r2_cognitive_prepared_host_runtime.py",
                       {"matched_request", "comparable_model_controls"},
                       {"fixture": SimpleNamespace(REPLY="answer"), "foreground_request": receipt["foreground_request"]})
        payload = {"model": "fixture", "options": {"num_ctx": 8192}, "messages": [
            {"role": "system", "content": "policy"}, {"role": "user", "content": "prior"},
            {"role": "assistant", "content": "answer"}, {"role": "user", "content": "followup"}]}
        match = ns["matched_request"]
        good = match([payload], "followup", "policy", prior="prior")
        with self.assertRaises(AssertionError):
            match([payload, payload], "followup", "policy", prior="prior")
        false = {**payload, "messages": [{"role": "system", "content": "policy prior answer"},
                                        payload["messages"][-1]]}
        with self.assertRaises(AssertionError):
            match([false], "followup", "policy", prior="prior")
        changed = match([{**payload, "options": {"num_ctx": 4096}}], "followup", "policy", prior="prior")
        compare = ns["comparable_model_controls"]
        self.assertNotEqual(compare({"a": good}), compare({"a": changed}))

    def test_cadence_trace(self):
        ns = functions(TESTS / "r2_cognitive_mixed_workload.py",
                       {"SCHEDULER_KEYS", "EXPERIMENTAL_SCHEDULER_KEYS", "scheduler_metrics"}, {"re": re})
        for layout, label, fields in (("three-file", "Cognitive", "SCHEDULER_KEYS"),
            ("one-file", "Single", "EXPERIMENTAL_SCHEDULER_KEYS"),
            ("four-file", "Prepared", "EXPERIMENTAL_SCHEDULER_KEYS")):
            values = {key: 0 for key in ns[fields]}
            values.update(slices=3, fast_slices=2, foreground_skips=1)
            def log():
                return "[R2 " + label + " Scheduler] " + " ".join(f"{k}={v}" for k,v in values.items())
            self.assertEqual(ns["scheduler_metrics"](log(), True, layout), values)
            values["fast_slices"] = 4
            with self.assertRaises(AssertionError):
                ns["scheduler_metrics"](log(), True, layout)

    def test_matched_host_archive_requires_exact_source_pairs_in_answer(self):
        receipts = functions(TESTS / "r2_cognitive_workload_receipts.py", {"digest", "foreground_request"},
                             {"json": json, "hashlib": hashlib})
        scenarios = functions(TESTS / "r2_cognitive_workload_scenarios.py",
                              {"HISTORICAL", "historical_sources", "scenario_source_slots", "scenario_receipt"}, {})
        fixture = SimpleNamespace(REPLY="answer", CONVERSATION_OPENING="answer policy")
        ns = functions(TESTS / "r2_cognitive_prepared_host_runtime.py",
                       {"matched_request", "matched_archive_request"},
                       {"fixture": fixture, "foreground_request": receipts["foreground_request"],
                        "scenario_receipt": scenarios["scenario_receipt"]})
        rows = {3: ("conversation", "conversation_turn", "r2_talk", *scenarios["HISTORICAL"][0]),
                4: ("conversation", "conversation_turn", "r2_talk", *scenarios["HISTORICAL"][1])}
        sources = scenarios["historical_sources"](rows, {3, 4})
        marker = "What did I tell you about Ternwick?"
        def payload(text, role="system"):
            return {"model": "fixture", "options": {"num_ctx": 8192}, "messages": [
                {"role": "system", "content": fixture.CONVERSATION_OPENING},
                {"role": role, "content": text}, {"role": "user", "content": marker}]}
        pairs = ["\n".join(pair) for pair in scenarios["HISTORICAL"].values()]
        match = ns["matched_archive_request"]
        both = payload("\n".join(pairs))
        good = match([both], marker, "ambiguous_recall", sources)
        self.assertEqual([s["event"] for s in good["scenario"]["native_sources"]], [3, 4])
        self.assertTrue(match([payload(pairs[0])], marker, "archive_recall", sources)["scenario"]["passed"])
        for requests in ([payload(pairs[0])], [payload("\n".join(pairs), "assistant")], [both, both]):
            with self.assertRaises(AssertionError):
                match(requests, marker, "ambiguous_recall", sources)

    def test_archive_seed_preserves_native_identity_and_prior_rows(self):
        scenarios = functions(TESTS / "r2_cognitive_workload_scenarios.py",
                              {"HISTORICAL", "historical_sources"}, {})
        original = {1: ("conversation", "conversation_turn", "r2_talk", "old", "reply")}
        rows = dict(original)
        generation = b"g" * 16
        def append(workspace, cohort, first, count, *, overrides):
            self.assertEqual((cohort, first, count), ("historical", 0, 2))
            self.assertEqual(overrides, scenarios["HISTORICAL"])
            rows.update({3+i: ("conversation", "conversation_turn", "r2_talk", *pair)
                         for i, pair in overrides.items()})
            return SimpleNamespace(ids=(3, 4))
        ns = functions(TESTS / "r2_cognitive_prepared_host_runtime.py", {"seed_archive_sources"},
                       {**scenarios, "append_native": append,
                        "native_snapshot": lambda workspace: (dict(rows), generation)})
        self.assertEqual({item["event"] for item in ns["seed_archive_sources"](None).values()}, {3, 4})
        self.assertEqual(rows[1], original[1])
        rows.clear()
        rows.update(original)
        def changed(*args, **kwargs):
            result = append(*args, **kwargs)
            rows[1] = ("conversation", "conversation_turn", "r2_talk", "changed", "reply")
            return result
        ns["append_native"] = changed
        with self.assertRaises(AssertionError):
            ns["seed_archive_sources"](None)


if __name__ == "__main__":
    unittest.main()
