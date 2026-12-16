"""G11 exact selected owner SQL plans and cold/warm query timings.

Use read-only connections on the stopped private workload, after measured
host execution. Verify the exact adjacent C literals in each archived source
revision. No inferred production query, write, or model call is performed.
"""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import re
import sqlite3
import time

from r2_cognitive_cache_protocol import condition_payloads, established_cache, PAYLOAD_SUFFIXES

SPECS = (
    ("native_keyword_scan", "r2.c", "native", (
        "SELECT id,memory,category,updated_at,created_at FROM memories",)),
    ("native_recent", "r2.c", "native", (
        "SELECT memory,category,updated_at,created_at FROM memories ",
        "ORDER BY updated_at DESC,id DESC LIMIT ?")),
    ("exact_revision", "r2_ci_revision.h", "episodic", (
        "SELECT observation,revision,status,known,format,digest FROM main.ci_source_revision WHERE generation=?1 AND owner=?2 AND native_id=?3;",)),
    ("exact_job", "r2_ci_consolidation.h", "queue", (
        "SELECT id FROM main.ci_job WHERE generation=?1 AND owner=?2 AND native_id=?3 AND revision=?4 AND digest=?5 AND method=1;",)),
    ("exact_episode", "r2_ci_consolidation.h", "episodic", (
        "SELECT q.episode,e.id,r.id,m.ref_id,r.generation,r.owner,r.native_id FROM main.ci_turn_receipt q ",
        "LEFT JOIN main.ci_episode e ON e.id=q.episode AND e.kind='conversation_turn' LEFT JOIN main.ci_ref r ON r.id=e.anchor_ref ",
        "LEFT JOIN main.ci_member m ON m.episode_id=e.id AND m.ref_id=e.anchor_ref AND m.role=1 ",
        "WHERE q.generation=?1 AND q.owner=?2 AND q.native_id=?3 AND q.revision=?4 AND q.digest=?5 AND q.method=1;")),
    ("incident_relations", "r2_ci_relation_sqlite.h", "knowledge", (
        "WITH endpoint AS (SELECT id FROM main.ci_ref WHERE generation=?1 AND owner=?2 AND native_id=?3) ",
        "SELECT edge_ref FROM main.ci_relation WHERE from_ref=(SELECT id FROM endpoint) AND edge_ref>?4 ",
        "UNION SELECT edge_ref FROM main.ci_relation WHERE to_ref=(SELECT id FROM endpoint) AND edge_ref>?4 ",
        "ORDER BY edge_ref LIMIT ?5;")),
)


def source_statement(root, path, parts):
    raw = (Path(root) / path).read_bytes()
    text = raw.decode("utf-8")
    pattern = r"\s*".join(re.escape(json.dumps(part)) for part in parts)
    matches = list(re.finditer(pattern, text))
    if len(matches) != 1:
        raise ValueError("exact reviewed SQL literal sequence differs: " + path)
    return {"path": path, "line": text.count("\n", 0, matches[0].start()) + 1,
            "source_sha256": hashlib.sha256(raw).hexdigest(),
            "sql": "".join(parts), "sql_sha256": hashlib.sha256("".join(parts).encode()).hexdigest()}


def owner_path(workspace, layout, role):
    if role == "native":
        return workspace / "R2/r2_memory.db"
    from r2_cognitive_layout_fixture import physical_paths
    paths = physical_paths(layout)
    if layout == "one-file":
        return workspace / paths["combined"]
    if layout == "three-file":
        return workspace / paths["queue" if role == "queue" else "index"]
    if layout == "four-file":
        return workspace / paths[role]
    raise ValueError("disabled layout has no derived query owner")


def row_digest(rows):
    values = [[{"blob": item.hex()} if type(item) is bytes else item for item in row] for row in rows]
    return hashlib.sha256(json.dumps(values, ensure_ascii=True, allow_nan=False,
                         separators=(",", ":")).encode("ascii")).hexdigest()


def query_observation(workspace, path, sql, parameters, state):
    payloads = [path.with_name(path.name + suffix) for suffix in PAYLOAD_SUFFIXES
                if path.with_name(path.name + suffix).exists()]
    cache = condition_payloads(workspace, payloads, state)
    started = time.monotonic_ns()
    with closing(sqlite3.connect(path.absolute().as_uri() + "?mode=ro", uri=True, timeout=5,
                                 cached_statements=0)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("PRAGMA foreign_keys=ON")
        connected = time.monotonic_ns()
        rows = db.execute(sql, parameters).fetchall()
        finished = time.monotonic_ns()
        plan = [list(row) for row in db.execute("EXPLAIN QUERY PLAN " + sql, parameters)]
    return {"cache": cache, "connection_setup_ns": connected - started,
            "query_ns": finished - connected, "rows_returned": len(rows),
            "typed_rows_sha256": row_digest(rows), "query_plan": plan}


def observe_query_plans(workspace, layout, source_root):
    workspace = Path(workspace).absolute()
    from r2_cognitive_compatibility import native_snapshot
    native, generation = native_snapshot(workspace)
    if not native:
        raise ValueError("query plan needs actual native conversation evidence")
    from r2_cognitive_workload_scenarios import HISTORICAL
    matches = [event for event, row in native.items() if tuple(row[-2:]) == HISTORICAL[0]]
    event = matches[0] if len(matches) == 1 else min(native)
    key = (generation, 2, event)
    if layout != "disabled":
        index = owner_path(workspace, layout, "episodic")
        with closing(sqlite3.connect(index.as_uri() + "?mode=ro", uri=True)) as db:
            rev = db.execute("SELECT revision,digest FROM main.ci_source_revision WHERE generation=? AND owner=? AND native_id=?",
                             key).fetchall()
        if (generation is None or len(rev) != 1 or type(rev[0][0]) is not int or
                rev[0][0] <= 0 or type(rev[0][1]) is not bytes or len(rev[0][1]) != 32):
            raise ValueError("query plan needs a resolved actual native source revision")
        exact = (*key, *rev[0])
    else:
        exact = None
    params = {"native_keyword_scan": (), "native_recent": (8,),
              "exact_revision": key, "exact_job": exact, "exact_episode": exact,
              "incident_relations": (*key, 0, 9)}
    observations = []
    for label, path, role, parts in SPECS:
        if layout == "disabled" and role != "native":
            continue
        statement = source_statement(source_root, path, parts)
        owner = owner_path(workspace, layout, role)
        cold, warm = (query_observation(workspace, owner, statement["sql"], params[label], state)
                      for state in ("cold", "warm"))
        # The same query must return exactly the same result multiset/order
        # and compiled plan from the same stopped file in both conditions.
        if (cold["typed_rows_sha256"] != warm["typed_rows_sha256"] or
                cold["rows_returned"] != warm["rows_returned"] or cold["query_plan"] != warm["query_plan"]):
            raise ValueError("cold/warm stopped query semantics or plan differ: " + label)
        observations.append({"query": label, "owner": role, "source": statement,
                             "path": str(owner.relative_to(workspace)), "native_event": event if role != "native" else None,
                             "cold": cold, "warm": warm,
                             "matched_cache": established_cache(cold["cache"], "cold") and
                                              established_cache(warm["cache"], "warm")})
    return {"status": "matched" if all(row["matched_cache"] for row in observations) else "cache-not-established",
            "queries": observations, "scope": "selected exact original read-only SQL on stopped private trial; not exhaustive query tracing or whole-process latency"}


def query_plan_errors(receipt, layout):
    expected = [label for label, _, role, _ in SPECS if layout != "disabled" or role == "native"]
    if type(receipt) is not dict or receipt.get("status") != "matched":
        return ["cold/warm selected query-plan evidence incomplete"]
    rows = receipt.get("queries")
    if type(rows) is not list or [row.get("query") for row in rows] != expected:
        return ["selected query-plan inventory differs"]
    for row in rows:
        cold, warm = row.get("cold", {}), row.get("warm", {})
        if (not established_cache(cold.get("cache"), "cold") or
                not established_cache(warm.get("cache"), "warm") or
                row.get("matched_cache") is not True or
                not cold.get("query_plan") or cold.get("query_plan") != warm.get("query_plan") or
                cold.get("typed_rows_sha256") != warm.get("typed_rows_sha256") or
                any(type(value.get("query_ns")) is not int or value["query_ns"] < 0 or
                    type(value.get("connection_setup_ns")) is not int or value["connection_setup_ns"] < 0
                    for value in (cold, warm))):
            return ["selected query-plan or cache receipt differs: " + row["query"]]
    return []
