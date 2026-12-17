"""Parse opt-in connection profiles without treating missing counters as zero."""
import re

ROLES = frozenset(("native-memory","native-memory-retrieval","foreground-queue",
                   "foreground-index","derived-workspace","derived-queue","derived-index",
                   "derived-single","derived-episodic","derived-knowledge"))
PROFILE_FIELDS = ("statements","readonly","elapsed_ns","vm_steps","fullscan_steps","sorts")
CACHE_FIELDS = ("cache_hits","cache_misses","cache_writes","cache_spills")
FIELDS = {"role","valid","cache_valid","cache_bytes",*PROFILE_FIELDS,*CACHE_FIELDS}
ROW_FIELD = "readonly_rows"
TRANSACTION_FLAGS = ("transaction_valid","transaction_open_start","transaction_open_end")
TRANSACTION_COUNTERS = ("transaction_spans","transaction_partial_ends","transaction_total_ns",
                        "transaction_max_ns","transaction_begin_statement_ns")
TRANSACTION_FIELDS = set(TRANSACTION_FLAGS+TRANSACTION_COUNTERS)


def summarize_sqlite_profiles(log: str, enabled: bool) -> dict | None:
    lines = re.findall(r"^\[R2 SQLite Profile\] ([^\r\n]+)$", log, re.MULTILINE)
    if not enabled:
        if lines:
            raise ValueError("unexpected SQLite profiles in uninstrumented trial")
        return None
    groups = {}
    for line in lines:
        pairs = [word.split("=",1) for word in line.split()]
        fields = dict(pairs)
        if len(pairs) != len(fields) or fields.keys() not in (FIELDS, FIELDS | {ROW_FIELD},
                FIELDS | {ROW_FIELD} | TRANSACTION_FIELDS):
            raise ValueError("invalid SQLite profile fields")
        role = fields.pop("role")
        if role not in ROLES:
            raise ValueError("unknown SQLite profile role")
        v = {key:int(value) for key,value in fields.items()}
        if (v["valid"] not in (0,1) or v["cache_valid"] not in (0,1) or
                any(v[key]<0 for key in PROFILE_FIELDS) or v["readonly"]>v["statements"] or
                v.get(ROW_FIELD,0)<0 or
                any((v[key]<0 if v["cache_valid"] else v[key]!=-1)
                    for key in (*CACHE_FIELDS,"cache_bytes"))):
            raise ValueError("invalid SQLite profile counters")
        if "transaction_valid" in v and (
                any(v[key] not in (0,1) for key in TRANSACTION_FLAGS) or
                any(v[key]<0 for key in TRANSACTION_COUNTERS) or
                v["transaction_partial_ends"]>v["transaction_open_start"] or
                v["transaction_max_ns"]>v["transaction_total_ns"] or
                (not v["transaction_spans"] and (v["transaction_max_ns"] or v["transaction_total_ns"])) or
                (v["transaction_valid"] and not v["valid"])):
            raise ValueError("invalid SQLite transaction observation")
        groups.setdefault(role,[]).append(v)
    if len(groups.get("native-memory",[])) != 1:
        raise ValueError("native-memory profile missing or duplicated")
    for role in ("derived-workspace","derived-queue","derived-index",
                 "derived-single","derived-episodic","derived-knowledge"):
        if len(groups.get(role,[]))>1:
            raise ValueError("duplicate scheduler connection profile")
    result = {}
    for role, records in sorted(groups.items()):
        available = sum(v["valid"] for v in records)
        cache_available = sum(v["cache_valid"] for v in records)
        result[role] = {
            "connections":len(records),"profile_available":available,"cache_available":cache_available,
            "profile_totals":({key:sum(v[key] for v in records) for key in PROFILE_FIELDS}
                              if available==len(records) else None),
            "readonly_result_rows":(sum(v[ROW_FIELD] for v in records)
                                    if available==len(records) and all(ROW_FIELD in v for v in records) else None),
            "cache_totals":({key:sum(v[key] for v in records) for key in CACHE_FIELDS}
                            if cache_available==len(records) else None),
            "max_connection_end_cache_bytes":(max(v["cache_bytes"] for v in records)
                                               if cache_available==len(records) else None),
        }
        observed_transactions = sum(v.get("transaction_valid",0) for v in records)
        result[role]["transaction_available"] = observed_transactions
        # A measured zero is distinct from an old profile without fields.
        result[role]["explicit_transactions"] = (
            {**{key:sum(v[key] for v in records) for key in TRANSACTION_COUNTERS
                if key!="transaction_max_ns"},
             "transaction_max_ns":max(v["transaction_max_ns"] for v in records),
             "connections_open_at_start":sum(v["transaction_open_start"] for v in records),
             "connections_open_at_end":sum(v["transaction_open_end"] for v in records),
             "scope":"completed observed autocommit-off/on spans; begin statement time is not internal lock wait"}
            if observed_transactions==len(records) else None)
        totals = result[role]["cache_totals"]
        requests = totals["cache_hits"]+totals["cache_misses"] if totals is not None else 0
        result[role]["page_cache_hit_fraction"] = totals["cache_hits"]/requests if requests else None
    return result
