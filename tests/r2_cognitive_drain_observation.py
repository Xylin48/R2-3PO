"""Bounded-memory summary of sampled V40 backlog drain observations."""
import math
import time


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

    def record(self, elapsed_ms: float, observer_ms: float, progress: dict, resources: dict):
        assert math.isfinite(elapsed_ms) and math.isfinite(observer_ms)
        assert 0 <= observer_ms <= elapsed_ms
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
        for key, value in resources.items():
            assert type(value) in (int, float) and math.isfinite(value) and value >= 0
            self.resource_peaks[key] = max(self.resource_peaks.get(key, 0), value)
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
            'observer_max_ms': self.observer_max_ms,
            'resource_peaks': dict(self.resource_peaks),
            'complete_at_last_sample': all(not state['last_remaining'] for state in self.cohorts.values()),
            'cohorts': {name: {key: value for key, value in state.items()
                               if key != 'pending_since_progress_ms'}
                        for name, state in self.cohorts.items()},
        }


def observe_live_drain(seconds, sample, is_running, *, clock=time.monotonic, sleep=time.sleep):
    """Sample a live phase once even for a zero drain budget.

    The last sample may finish after the requested deadline; its measured
    overhead and actual elapsed time are reported. Never count shutdown
    progress as a live observation.
    """
    assert math.isfinite(seconds) and seconds >= 0
    started = clock()
    deadline = started + seconds
    observer = DrainObservation()
    while is_running():
        before = clock()
        progress, resources = sample()
        after = clock()
        observer.record((after - started) * 1000, (after - before) * 1000,
                        progress, resources)
        if all(not values['remaining'] for values in progress['cohorts'].values()):
            break
        remaining = deadline - after
        if remaining <= 0:
            break
        sleep(min(.25, remaining))
    return observer.report()
