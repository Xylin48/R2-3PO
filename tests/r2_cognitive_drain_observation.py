"""Bounded-memory summary of sampled V40 backlog drain observations."""
import math
import time

from r2_cognitive_resource_observation import RESOURCE_IDENTITY_FIELDS, resource_delta


class DrainObservation:
    """Only describes observed samples; it cannot prove absence of starvation.

    A fixed native cohort can have new observed revisions. Do not assume
    its acknowledged count is monotonic, or count an old completion as
    current. Times are elapsed milliseconds in one live process phase.
    """

    def __init__(self):
        self.samples = 0
        self.last_ms = None
        self.first_ms = None
        self.max_gap_ms = 0.0
        self.observer_sum_ms = 0.0
        self.observer_max_ms = 0.0
        self.cohorts = {}
        self.resource_peaks = {}
        self.resource_first = None
        self.resource_last = None
        self.events = None
        self.previous_sample_started_ms = None
        self.recent_priority_witness = None

    def _record_events(self, elapsed_ms, observer_ms, events):
        if events is None:
            assert self.events is None
            return
        if self.events is None:
            assert not self.samples
            self.events = {event: {"identity": None, "identity_changes": 0,
                                   "available_at_last_sample": False,
                                   "last_stages": {}, "first_seen": {}}
                           for event in events}
        assert set(events) == set(self.events)
        for event, observation in events.items():
            assert type(event) is int and event > 0
            state = self.events[event]
            if observation is None:
                state["available_at_last_sample"] = False
                state["last_stages"] = {}
                continue
            revision, digest = observation["revision"], observation["digest"]
            assert type(revision) is int and revision > 0
            assert isinstance(digest, str) and len(digest) == 64
            assert all(c in "0123456789abcdef" for c in digest)
            identity = (revision, digest)
            if state["identity"] != identity:
                if state["identity"] is not None:
                    state["identity_changes"] += 1
                state["identity"] = identity
                state["first_seen"] = {}
                state["last_stages"] = {}
            stages = {name: observation[name] for name in ("admitted", "published", "acknowledged")}
            assert all(type(value) is bool for value in stages.values())
            # Queue and index are separate snapshots. A published revision
            # can be visible before its admission is seen by this observer.
            # Do not manufacture a missing intermediate timestamp.
            for name, present in stages.items():
                if present and name not in state["first_seen"]:
                    state["first_seen"][name] = {
                        "sample_started_ms": elapsed_ms - observer_ms,
                        "sample_completed_ms": elapsed_ms,
                        "previous_negative_sample_started_ms":
                            self.previous_sample_started_ms if state["last_stages"].get(name) is False else None,
                        "present_at_initial_sample": self.samples == 0,
                    }
            state["available_at_last_sample"] = True
            state["last_stages"] = stages

    def record(self, elapsed_ms: float, observer_ms: float, progress: dict, resources: dict):
        assert math.isfinite(elapsed_ms) and math.isfinite(observer_ms)
        assert 0 <= observer_ms <= elapsed_ms
        # Reject a foreign measurement before updating any accepted sample.
        if self.resource_last is not None:
            resource_delta(self.resource_last, resources)
        for key, value in resources.items():
            if key == "storage_scope_sha256":
                assert type(value) is str and len(value) == 64 and all(c in "0123456789abcdef" for c in value)
            else:
                assert type(value) in (int, float) and math.isfinite(value) and value >= 0
        if self.last_ms is not None:
            assert elapsed_ms >= self.last_ms
            self.max_gap_ms = max(self.max_gap_ms, elapsed_ms - self.last_ms)
            assert set(progress['cohorts']) == set(self.cohorts)
        else:
            self.first_ms = elapsed_ms
            assert progress['cohorts']
        for name, values in progress['cohorts'].items():
            total, ack, remaining = (values[key] for key in ('total', 'acknowledged', 'remaining'))
            historical = values['historical_only']
            assert all(type(v) is int for v in (total, ack, remaining, historical))
            assert 0 <= ack <= total and remaining == total - ack and 0 <= historical <= remaining
            if name not in self.cohorts:
                self.cohorts[name] = {
                    'total': total, 'initial_acknowledged': ack, 'last_acknowledged': ack,
                    'initial_remaining': remaining, 'last_remaining': remaining,
                    'first_progress_ms': None, 'first_complete_ms': elapsed_ms if not remaining else None,
                    'pending_since_progress_ms': elapsed_ms if remaining else None,
                    'longest_sampled_pending_without_increase_ms': 0.0,
                    'positive_ack_delta': 0, 'negative_ack_delta': 0,
                    'ack_regression_samples': 0, 'reopened_samples': 0,
                    'peak_historical_only': historical,
                }
                continue
            state = self.cohorts[name]
            assert state['total'] == total, (name, state, values)
            previous_remaining = state['last_remaining']
            delta = ack - state['last_acknowledged']
            if previous_remaining:
                gap = elapsed_ms - state['pending_since_progress_ms']
                state['longest_sampled_pending_without_increase_ms'] = max(
                    state['longest_sampled_pending_without_increase_ms'], gap)
            if delta > 0:
                state['positive_ack_delta'] += delta
                if state['first_progress_ms'] is None:
                    state['first_progress_ms'] = elapsed_ms
            elif delta < 0:
                state['negative_ack_delta'] -= delta
                state['ack_regression_samples'] += 1
            if not previous_remaining and remaining:
                state['reopened_samples'] += 1
            if not remaining:
                if state['first_complete_ms'] is None:
                    state['first_complete_ms'] = elapsed_ms
                state['pending_since_progress_ms'] = None
            elif not previous_remaining or delta > 0:
                state['pending_since_progress_ms'] = elapsed_ms
            state['last_acknowledged'] = ack
            state['last_remaining'] = remaining
            state['peak_historical_only'] = max(state['peak_historical_only'], historical)
        self._record_events(elapsed_ms, observer_ms, progress.get("event_stages"))
        if self.recent_priority_witness is None and progress.get("recent_priority_witness") is not None:
            self.recent_priority_witness = {
                **progress["recent_priority_witness"],
                "sample_started_ms": elapsed_ms - observer_ms,
                "sample_completed_ms": elapsed_ms,
            }
        self.previous_sample_started_ms = elapsed_ms - observer_ms
        for key, value in resources.items():
            if key not in RESOURCE_IDENTITY_FIELDS and key != "io_counters_available":
                self.resource_peaks[key] = max(self.resource_peaks.get(key, 0), value)
        if self.resource_first is None:
            self.resource_first = dict(resources)
        self.resource_last = dict(resources)
        self.samples += 1
        self.last_ms = elapsed_ms
        self.observer_sum_ms += observer_ms
        self.observer_max_ms = max(self.observer_max_ms, observer_ms)

    def report(self):
        assert self.samples
        return {
            'scope': 'sampled live drain only; no proof of continuous fairness',
            'samples': self.samples, 'first_sample_ms': self.first_ms,
            'last_sample_ms': self.last_ms, 'max_sample_gap_ms': self.max_gap_ms,
            'observer_mean_ms': self.observer_sum_ms / self.samples,
            'observer_total_ms': self.observer_sum_ms,
            'observer_max_ms': self.observer_max_ms,
            'event_stage_scope': 'first sampled visibility of exact revision; not actual commit timestamps',
            'event_stages': self.events,
            'recent_priority_witness': self.recent_priority_witness,
            'resource_peaks': dict(self.resource_peaks),
            'resource_first': dict(self.resource_first),
            'resource_last': dict(self.resource_last),
            'resource_delta': resource_delta(self.resource_first, self.resource_last),
            'complete_at_last_sample': all(not state['last_remaining'] for state in self.cohorts.values()),
            'cohorts': {name: {key: value for key, value in state.items()
                               if key != 'pending_since_progress_ms'}
                        for name, state in self.cohorts.items()},
        }


def observe_live_drain(seconds, sample, is_running, *, clock=time.monotonic, sleep=time.sleep,
                       interval_seconds=.25, fixed_window=False, on_sample=None):
    """Sample a live phase once even for a zero drain budget.

    None for interval_seconds selects quiet endpoint-only observation.
    Fixed windows retain equal requested observation periods even after
    an early completion. No post-exit sample can satisfy live acceptance.
    """
    assert math.isfinite(seconds) and seconds >= 0
    assert interval_seconds is None or (math.isfinite(interval_seconds) and interval_seconds > 0)
    assert type(fixed_window) is bool
    if interval_seconds is None:
        assert fixed_window
    started = clock()
    deadline = started + seconds
    observer = DrainObservation()
    interrupted = False
    last_sample_within_deadline = False
    while is_running():
        before = clock()
        progress, resources = sample()
        after = clock()
        if not is_running():
            interrupted = True
            break
        observer.record((after - started) * 1000, (after - before) * 1000,
                        progress, resources)
        # A sample crossing the deadline may describe the endpoint, but
        # cannot prove that the exact observed state existed within budget.
        last_sample_within_deadline = before <= deadline and after <= deadline
        if on_sample is not None:
            on_sample(before, after, progress)
        if not fixed_window and all(not values['remaining'] for values in progress['cohorts'].values()):
            break
        remaining = deadline - after
        if remaining <= 0:
            break
        sleep(remaining if interval_seconds is None else min(interval_seconds, remaining))
    if not observer.samples:
        raise RuntimeError("Process exited without a complete live drain sample")
    result = observer.report()
    result.update({
        "requested_duration_ms": seconds * 1000,
        "sampling_interval_ms": None if interval_seconds is None else interval_seconds * 1000,
        "fixed_window": fixed_window,
        "last_sample_within_deadline": last_sample_within_deadline,
        "complete_at_last_sample_within_deadline":
            last_sample_within_deadline and result["complete_at_last_sample"],
        "process_exited": interrupted or not is_running(),
    })
    return result
