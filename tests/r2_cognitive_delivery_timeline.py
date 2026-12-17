"""V40 native delivery age across foreground, restart and live drain.

The native writer's client-observed acquisition/commit-return bounds are
not SQLite internal commit timestamps. Sampling is conservative and
queue/index reads are separate snapshots. No new database polls, no
post-shutdown observations, no claim of continuous fairness.
"""
import math

SCOPE = "live exact-revision visibility across one workload clock; native commit bounds, not derived commit timestamps"
STAGES = ("admitted", "published", "acknowledged")
PHASES = ("foreground", "before-drain", "restart", "restart-foreground", "drain")


def number(value):
    return type(value) in (int, float) and math.isfinite(value) and value >= 0


def digest(value):
    return type(value) is str and len(value) == 64 and all(c in "0123456789abcdef" for c in value)


def window(value):
    return (type(value) is dict and set(value) == {"phase", "started_ms", "completed_ms"}
            and value["phase"] in PHASES and number(value["started_ms"])
            and number(value["completed_ms"]) and value["started_ms"] <= value["completed_ms"])


def event_summary(events, historical):
    acknowledged, unavailable, pending, ages, pending_ages = 0, 0, 0, [], []
    for event in events.values():
        last, current = event["last_sample"], event["current"]
        if current is None:
            unavailable += 1
            continue
        if current["acknowledged"]:
            acknowledged += 1
        else:
            pending += 1
            pending_ages.append(max(0, last["started_ms"] - event["native_commit_return_ms"]))
        ack = event["first_visible"].get("acknowledged")
        if ack is not None:
            ages.append(max(0, ack["completed_ms"] - event["native_acquired_ms"]))
    return {"appended_total": len(events), "acknowledged_last": acknowledged,
            "unavailable_last": unavailable, "sampled_pending_last": pending,
            "max_ack_visibility_age_upper_ms": max(ages, default=None),
            "max_pending_observation_age_lower_ms": max(pending_ages, default=None),
            "historical_pending_age_since_start_ms": historical["latest_pending_sample_started_ms"]}


class DeliveryTimeline:
    def __init__(self):
        self.events = {}
        self.last = None
        self.samples = 0
        self.historical = None

    def record(self, phase, started_ms, completed_ms, progress, appended):
        sample = {"phase": phase, "started_ms": started_ms, "completed_ms": completed_ms}
        if not window(sample) or (self.last and started_ms < self.last["completed_ms"]):
            raise ValueError("invalid workload sample order")
        h = progress["cohorts"]["historical"]
        total, remaining = h["total"], h["remaining"]
        if (type(total) is not int or type(remaining) is not int or not 0 <= remaining <= total
                or self.historical is not None and self.historical["total"] != total):
            raise ValueError("historical cohort identity changed")
        stages = progress["event_stages"]
        ids = set(appended)
        if (any(type(i) is not int or i <= 0 or i not in stages for i in ids)
                or not set(self.events) <= ids or progress["cohorts"]["appended"]["total"] != len(ids)):
            raise ValueError("appended native observation inventory changed")
        if self.historical is None:
            self.historical = {"total": total, "latest_pending_sample_started_ms": None,
                               "first_complete_sample": None}
        self.historical["last_remaining"] = remaining
        if remaining:
            self.historical["latest_pending_sample_started_ms"] = started_ms
        elif self.historical["first_complete_sample"] is None:
            self.historical["first_complete_sample"] = sample.copy()
        for event in sorted(ids):
            observation = stages[event]
            state = self.events.setdefault(event, {"identity": None, "identity_changes": 0,
                "current": None, "first_visible": {}, "last_sample": None})
            state["last_sample"] = sample.copy()
            if observation is None:
                state["current"] = None
                continue
            revision, fingerprint = observation["revision"], observation["digest"]
            if type(revision) is not int or revision <= 0 or not digest(fingerprint):
                raise ValueError("invalid observed native revision")
            current = {name: observation[name] for name in STAGES}
            if any(type(v) is not bool for v in current.values()):
                raise ValueError("invalid observed delivery stage")
            identity = [revision, fingerprint]
            if identity != state["identity"]:
                state["identity_changes"] += int(state["identity"] is not None)
                state["identity"] = identity
                state["first_visible"] = {}
            for name, seen in current.items():
                if seen and name not in state["first_visible"]:
                    state["first_visible"][name] = sample.copy()
            state["current"] = current
        self.last = sample
        self.samples += 1

    def report(self, writer):
        if not self.samples or self.last["phase"] != "drain":
            raise ValueError("no live drain endpoint")
        expected = writer_inventory(writer)
        if set(expected) != set(self.events):
            raise ValueError("live delivery observations do not cover native writer inventory")
        events = {str(event): {**state, "native_acquired_ms": expected[event][0],
                               "native_commit_return_ms": expected[event][1]}
                  for event, state in self.events.items()}
        return {"scope": SCOPE, "samples": self.samples, "last_sample": self.last,
                "historical": self.historical, "events": events,
                "summary": event_summary(events, self.historical)}


def writer_inventory(writer):
    result = {}
    for row in writer["windows"]:
        acquired, committed, ids = row["acquired_ms"], row["committed_ms"], row["event_ids"]
        if (not number(acquired) or not number(committed) or acquired > committed
                or type(ids) is not list or len(ids) != row["rows"] or not ids
                or any(type(i) is not int or i <= 0 for i in ids)
                or len(set(ids)) != len(ids) or set(ids).intersection(result)):
            raise ValueError("invalid native writer event inventory")
        result.update({i: (acquired, committed) for i in ids})
    if writer["rows"] != len(result):
        raise ValueError("native writer row total differs")
    return result


def valid_delivery_timeline(receipt, writer, live):
    """Validate retained live samples against exact appended writer IDs.

    This does not prove actual scheduling order or exact commit latency.
    """
    try:
        if (type(receipt) is not dict or receipt["scope"] != SCOPE
                or type(receipt["samples"]) is not int or receipt["samples"] <= 0
                or not window(receipt["last_sample"]) or receipt["last_sample"]["phase"] != "drain"):
            return False
        expected = writer_inventory(writer)
        events, h, last = receipt["events"], receipt["historical"], receipt["last_sample"]
        if set(events) != {str(i) for i in expected}:
            return False
        if (h["total"] != live["cohorts"]["historical"]["total"]
                or h["last_remaining"] != live["cohorts"]["historical"]["last_remaining"]):
            return False
        pending_at = h["latest_pending_sample_started_ms"]
        if pending_at is not None and (not number(pending_at) or pending_at > last["started_ms"]):
            return False
        complete = h["first_complete_sample"]
        if complete is not None and (not window(complete) or complete["completed_ms"] > last["completed_ms"]):
            return False
        for event, value in events.items():
            if (value["native_acquired_ms"], value["native_commit_return_ms"]) != expected[int(event)]:
                return False
            if value["last_sample"] != last or last["started_ms"] < value["native_commit_return_ms"]:
                return False
            identity, current, visible = value["identity"], value["current"], value["first_visible"]
            if type(value["identity_changes"]) is not int or value["identity_changes"] < 0:
                return False
            if identity is None:
                if current is not None or visible or value["identity_changes"]:
                    return False
            elif (type(identity) is not list or len(identity) != 2 or type(identity[0]) is not int
                    or identity[0] <= 0 or not digest(identity[1])):
                return False
            if (type(visible) is not dict or not set(visible) <= set(STAGES)
                    or any(not window(v) or v["completed_ms"] > last["completed_ms"]
                           or v["completed_ms"] < value["native_acquired_ms"] for v in visible.values())):
                return False
            if current is not None and (type(current) is not dict or set(current) != set(STAGES)
                    or any(type(v) is not bool or v and k not in visible for k, v in current.items())):
                return False
            # Drain observer sees the same final sample and exact revision.
            observed = live["event_stages"].get(event, live["event_stages"].get(int(event)))
            if current is None:
                if observed is None or observed["available_at_last_sample"]:
                    return False
            elif (observed is None or not observed["available_at_last_sample"]
                    or list(observed["identity"]) != identity or observed["last_stages"] != current):
                return False
        summary = event_summary(events, h)
        cohort = live["cohorts"]["appended"]
        return (receipt["summary"] == summary and summary["appended_total"] == cohort["total"]
                and summary["acknowledged_last"] == cohort["last_acknowledged"]
                and summary["sampled_pending_last"] + summary["unavailable_last"] == cohort["last_remaining"])
    except (KeyError, TypeError, ValueError, AttributeError):
        return False
