"""V40 live cognitive backlog as serialized to the existing model fixture.

The transcript is observed at HTTP request receipt, not at a durable
commit. A candidate number is not a review/session identity. Do not
infer monotone progress between offers or treat omitted metadata as
zero backlog. Computation happens after the measured process ends.
"""
import hashlib
import json

SCOPE = "actual private reasoning requests; sampled offered state, not accepted decisions or continuous fairness"
PHASES = ("initialization","initial_process","restart_process")


def natural(value):
    return type(value) is int and value >= 0


def positive(value):
    return natural(value) and value > 0


def hexdigest(value):
    return type(value) is str and len(value) == 64 and all(c in "0123456789abcdef" for c in value)


def count(obj, key):
    value = obj[key]
    if not natural(value):
        raise ValueError("invalid reasoning offer counter: "+key)
    return value


def flag(obj,key):
    value = obj[key]
    if type(value) is not bool:
        raise ValueError("invalid reasoning offer flag: "+key)
    return value


def inventory(stage):
    if stage is None:
        return None
    complete = flag(stage,"complete_observed_inventory")
    result = {"complete":complete,"epoch":None,"classification_rows":None,"comparison_rows":None,
              "dependencies":None,"roots":None,"native_validated":None,"native_attempted":None,
              "native_current":None,"native_admissible_roots":None}
    if not complete:
        return result
    epoch,classification,comparison,deps,roots = (count(stage,k) for k in
        ("epoch","classification_rows","comparison_rows","distinct_dependencies","distinct_life_log_roots"))
    validated = flag(stage,"native_sweep_validated")
    if not epoch or not deps or roots > deps:
        raise ValueError("invalid offered inventory denominator")
    result.update(epoch=epoch,classification_rows=classification,comparison_rows=comparison,
                  dependencies=deps,roots=roots,native_validated=validated)
    if validated:
        attempted,current,admissible = (count(stage,k) for k in
            ("native_dependencies_attempted","native_dependencies_current","admissible_life_log_roots"))
        if not attempted == deps or not 0 <= admissible <= min(roots,current) <= attempted or current > attempted:
            raise ValueError("invalid offered native sweep counters")
        result.update(native_attempted=attempted,native_current=current,native_admissible_roots=admissible)
    return result


def page(stage,total,done,*,complete_key):
    integrated = count(stage,"integrated_rationales")
    complete = flag(stage,complete_key)
    rows = stage["next_rationales"]
    if (type(rows) is not list or not 0 <= integrated <= done <= total or
            len(rows) > 2 or integrated+len(rows) > total or complete != (integrated == total) or
            (not complete and not rows)):
        raise ValueError("invalid offered synthesis page")
    # The production page is one or two prior reasoning receipts. No
    # inference from its text, and no copied original utterances here.
    identities = []
    for row in rows:
        event,receipt = count(row,"native_event"),count(row,"reasoning_receipt")
        if not event or not receipt:
            raise ValueError("invalid offered rationale identity")
        identities.append([event,receipt])
    if len({tuple(row) for row in identities}) != len(identities):
        raise ValueError("duplicate offered rationale")
    return {"integrated":integrated,"complete":complete,"page_rows":identities}


def extended(stage,slots):
    if stage is None:
        return None
    total,done,gaps,deferred,visited,review_pass = (count(stage,k) for k in
        ("distinct_native_roots","explicitly_assessed","unresolved_roots","deferred_roots","visited_roots","review_pass"))
    retry = flag(stage,"retry_available")
    if not total or review_pass not in (1,2) or not done+gaps+deferred == visited <= total:
        raise ValueError("invalid extended offer coverage")
    target,slot,event = None,None,None
    if "target_available" in stage:
        target = flag(stage,"target_available")
        slot,event = count(stage,"assessment_slot"),count(stage,"next_native_event")
        if not event or target != (slot > 0) or slot > slots or visited >= total:
            raise ValueError("invalid offered extended target")
    synthesis = page(stage,total,done,complete_key="synthesis_complete") if "integrated_rationales" in stage else None
    seal = stage.get("adoption_seal")
    if seal is not None and (not hexdigest(seal) or not synthesis or not synthesis["complete"] or gaps or deferred):
        raise ValueError("invalid offered adoption seal")
    if retry and (review_pass != 1 or visited != total or not deferred or gaps or seal is not None):
        raise ValueError("invalid offered retry")
    return {"total":total,"assessed":done,"gaps":gaps,"deferred":deferred,"visited":visited,
            "unvisited":total-visited,"unassessed":total-done,"review_pass":review_pass,
            "retry_available":retry,"target_available":target,"assessment_slot":slot,"next_native_event":event,
            "synthesis":synthesis,"adoption_offered":seal is not None}


def decoded_offer(data):
    candidate = count(data,"candidate")
    sources = count(data,"source_identities")
    included = count(data,"included_user_utterances")
    rows = data["utterances"]
    if (not candidate or not 0 < included <= 3 or sources < included or type(rows) is not list or
            len(rows) != included or [row["slot"] for row in rows] != list(range(1,included+1))):
        raise ValueError("invalid supplied reasoning slots")
    for row in rows:
        if not positive(row["native_event"]) or not positive(row["source_revision"]):
            raise ValueError("invalid supplied native identity")
    catalog = inventory(data.get("extended_inventory"))
    review = extended(data.get("extended_semantic_review"),included)
    if review is not None and catalog and catalog["complete"] and catalog["roots"] != review["total"]:
        raise ValueError("offered review and catalog denominators differ")
    cumulative = data.get("cumulative_synthesis")
    cumulative_page = None
    if cumulative is not None:
        total = count(cumulative,"total_rationales")
        cumulative_page = page(cumulative,total,total,complete_key="complete")
    return {"candidate":candidate,"source_identities":sources,"included_slots":included,
            "comparison_pending":flag(data,"comparison_reconciliation_pending"),
            "registry_incomplete":flag(data,"registry_review_incomplete"),
            "inventory":catalog,"extended":review,"cumulative_page":cumulative_page}


def observed_rows(records):
    rows = []
    for record in records:
        if record["stage"] != "concept_reasoning":
            continue
        payload = record["request"]
        # The original host sends the serialized offer as its user
        # message. Use only what was actually present in that request.
        messages = payload["messages"]
        text = messages[-1]["content"]
        size = sum(len(m["content"].encode("utf-8")) for m in messages)
        request_digest = hashlib.sha256(json.dumps(payload,ensure_ascii=True,sort_keys=True,
            separators=(",",":"),allow_nan=False).encode("ascii")).hexdigest()
        values = None
        try:
            data = json.loads(text)
            values = decoded_offer(data)
            status = "decoded"
        except (KeyError,TypeError,ValueError,AttributeError,IndexError):
            # Historical binaries may use an older offer format. A
            # missing/unreadable field is not a zero measurement.
            status = "unavailable"
        rows.append({"ordinal":record["ordinal"],"phase":record["phase"],
            "elapsed_ns":record["request_elapsed_ns"],"request_sha256":request_digest,
            "request_text_bytes":size,"response_observed":record["response"] is not None,
            "status":status,"offer":values})
    return rows


def metrics(rows):
    decoded = [r["offer"] for r in rows if r["status"] == "decoded"]
    reviews = [r["extended"] for r in decoded if r["extended"] is not None]
    catalogs = [r["inventory"] for r in decoded if r["inventory"] is not None]
    pages = [r["synthesis"] for r in reviews if r["synthesis"] is not None]
    pages += [r["cumulative_page"] for r in decoded if r["cumulative_page"] is not None]
    return {"requests":len(rows),"decoded":len(decoded),"unavailable":len(rows)-len(decoded),
            "responses_observed":sum(r["response_observed"] for r in rows),
            "distinct_candidate_numbers":len({r["candidate"] for r in decoded}),
            "extended_offers":len(reviews),"inventory_offers":len(catalogs),
            "comparison_pending_offers":sum(r["comparison_pending"] for r in decoded),
            "inventory_incomplete_offers":sum(not r["complete"] for r in catalogs),
            "native_sweep_not_validated_offers":sum(r["native_validated"] is False for r in catalogs),
            "max_included_slots":max((r["included_slots"] for r in decoded),default=None),
            "max_synthesis_page_rows":max((len(p["page_rows"]) for p in pages),default=None),
            "max_unvisited_roots":max((r["unvisited"] for r in reviews),default=None),
            "max_unassessed_roots":max((r["unassessed"] for r in reviews),default=None),
            "max_deferred_roots":max((r["deferred"] for r in reviews),default=None),
            "max_unresolved_roots":max((r["gaps"] for r in reviews),default=None)}


def report_from_rows(rows):
    return {"scope":SCOPE,"rows":rows,"summary":metrics(rows),
            "phases":{phase:metrics([r for r in rows if r["phase"] == phase]) for phase in PHASES}}


def summarize_reasoning(records):
    return report_from_rows(observed_rows(records))


def has_completed_review_offer(model, candidate, total, *, deferred=False):
    """Require the actual completed offer in addition to durable review proof."""
    rows = [row["offer"]["extended"] for row in model["reasoning_offers"]["rows"]
            if row["status"] == "decoded" and row["offer"]["candidate"] == candidate
            and row["offer"]["extended"] is not None]
    completed = any(r["review_pass"] == (2 if deferred else 1) and r["total"] == total
                    and r["assessed"] == r["visited"] == total and not r["gaps"] and not r["deferred"]
                    and r["adoption_offered"] and r["synthesis"] and r["synthesis"]["complete"]
                    and r["synthesis"]["integrated"] == total for r in rows)
    return completed and (not deferred or any(r["review_pass"] == 1 and r["total"] == total
                and r["deferred"] > 0 and r["retry_available"] for r in rows))


def valid_reasoning_observation(model, *, strict=False, enabled=True):
    """Validate the receipt's denominators against retained stage counts.

    The full transcript hash is still an independent artifact. This
    routine checks its summary, not the truth of model interpretations.
    """
    try:
        report = model["reasoning_offers"]
        rows,phases = report["rows"],model["phases"]
        if type(rows) is not list or report["scope"] != SCOPE:
            return False
        prior,elapsed,phase_index = -1,-1,-1
        for row in rows:
            if (not natural(row["ordinal"]) or row["ordinal"] <= prior or row["ordinal"] >= model["requests"] or
                    row["phase"] not in PHASES or PHASES.index(row["phase"]) < phase_index or
                    not natural(row["elapsed_ns"]) or row["elapsed_ns"] < elapsed or
                    not hexdigest(row["request_sha256"]) or not positive(row["request_text_bytes"]) or
                    type(row["response_observed"]) is not bool):
                return False
            prior,elapsed,phase_index = row["ordinal"],row["elapsed_ns"],PHASES.index(row["phase"])
            offer = row["offer"]
            if row["status"] == "unavailable":
                if strict or offer is not None:
                    return False
                continue
            if row["status"] != "decoded" or not positive(offer["candidate"]) or not (
                    1 <= offer["included_slots"] <= min(3,offer["source_identities"])) or any(
                    type(offer[k]) is not bool for k in ("comparison_pending","registry_incomplete")):
                return False
            r = offer["extended"]
            if r is not None:
                if (not all(natural(r[k]) for k in ("total","assessed","gaps","deferred","visited",
                        "unvisited","unassessed","review_pass")) or not r["total"] or r["review_pass"] not in (1,2) or
                        r["assessed"]+r["gaps"]+r["deferred"] != r["visited"] or
                        r["unvisited"] != r["total"]-r["visited"] or r["unassessed"] != r["total"]-r["assessed"]):
                    return False
            for p in (offer["cumulative_page"], r["synthesis"] if r else None):
                if p is not None and (not natural(p["integrated"]) or type(p["complete"]) is not bool or
                        type(p["page_rows"]) is not list or len(p["page_rows"]) > 2 or any(
                        type(v) is not list or len(v) != 2 or not all(positive(n) for n in v) for v in p["page_rows"])):
                    return False
        if not enabled and rows:
            return False
        if not natural(model["requests"]) or sum(p["requests"] for p in phases.values()) != model["requests"]:
            return False
        for phase in PHASES:
            wanted = phases.get(phase,{}).get("by_stage",{}).get("concept_reasoning",0)
            if report["phases"][phase]["requests"] != wanted:
                return False
        return report == report_from_rows(rows)
    except (KeyError,TypeError,ValueError,AttributeError,OverflowError):
        return False
