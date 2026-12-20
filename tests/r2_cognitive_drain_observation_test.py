"""Synthetic timing sequences for the live-drain observer (not R2 speed)."""
import unittest
from r2_cognitive_drain_observation import DrainObservation, observe_live_drain


def sample(observer, time, ack, total=4, historical=0, resource=10, cost=1):
    observer.record(time, cost, {'cohorts': {'history': {
        'total':total,'acknowledged':ack,'remaining':total-ack,'historical_only':historical}}},
        {'VmRSS_KiB':resource})


class DrainTest(unittest.TestCase):
    def test_progress_then_complete(self):
        obs = DrainObservation()
        for elapsed, ack in ((10,0),(20,0),(30,1),(50,1),(80,4),(100,4)):
            sample(obs,elapsed,ack,resource=elapsed)
        report = obs.report(); state = report['cohorts']['history']
        self.assertTrue(report['complete_at_last_sample'])
        self.assertEqual(state['first_progress_ms'],30)
        self.assertEqual(state['first_complete_ms'],80)
        self.assertEqual(state['longest_sampled_pending_without_increase_ms'],50)
        self.assertEqual(state['positive_ack_delta'],4)
        self.assertEqual(report['max_sample_gap_ms'],30)
        self.assertEqual(report['resource_peaks'],{'VmRSS_KiB':100})
        self.assertEqual(report['observer_mean_ms'],1)

    def test_stalled_pending(self):
        obs = DrainObservation()
        for t in (5,10,50,100): sample(obs,t,1)
        report = obs.report(); state = report['cohorts']['history']
        self.assertFalse(report['complete_at_last_sample'])
        self.assertIsNone(state['first_progress_ms'])
        self.assertIsNone(state['first_complete_ms'])
        self.assertEqual(state['longest_sampled_pending_without_increase_ms'],95)
        self.assertEqual(state['last_remaining'],3)

    def test_reopened_revision(self):
        obs = DrainObservation()
        sample(obs,5,4);sample(obs,10,3,historical=1);sample(obs,20,2,historical=2)
        sample(obs,40,3,historical=1);sample(obs,50,4)
        report = obs.report(); state = report['cohorts']['history']
        self.assertTrue(report['complete_at_last_sample'])
        self.assertEqual(state['first_complete_ms'],5)
        self.assertEqual(state['first_progress_ms'],40)
        self.assertEqual(state['reopened_samples'],1)
        self.assertEqual(state['negative_ack_delta'],2)
        self.assertEqual(state['positive_ack_delta'],2)
        self.assertEqual(state['peak_historical_only'],2)
        self.assertEqual(state['longest_sampled_pending_without_increase_ms'],30)

    def test_cohorts_independent(self):
        obs = DrainObservation()
        for t,h,a in ((5,0,1),(20,1,1),(30,2,1)):
            obs.record(t,1,{'cohorts':{
                'history':{'total':2,'acknowledged':h,'remaining':2-h,'historical_only':0},
                'appended':{'total':2,'acknowledged':a,'remaining':2-a,'historical_only':0}}}, {})
        report = obs.report()
        self.assertFalse(report['complete_at_last_sample'])
        self.assertEqual(report['cohorts']['history']['first_complete_ms'],30)
        self.assertIsNone(report['cohorts']['appended']['first_progress_ms'])
        self.assertEqual(report['cohorts']['appended']['longest_sampled_pending_without_increase_ms'],25)

    def test_zero_duration_single_sample(self):
        obs = DrainObservation();sample(obs,1,4)
        report = obs.report()
        self.assertEqual(report['samples'],1)
        self.assertEqual(report['max_sample_gap_ms'],0)
        self.assertTrue(report['complete_at_last_sample'])
        self.assertIsNone(report['cohorts']['history']['first_progress_ms'])

    def test_invalid_sequence(self):
        for t,ack,total,historical,cost in ((4,0,4,0,1),(10,0,5,0,1),(10,5,4,0,1),
                                             (10,3,4,2,1),(10,1,4,0,11),(float('nan'),1,4,0,1)):
            obs = DrainObservation();sample(obs,5,0)
            with self.subTest(t=t,ack=ack,total=total,historical=historical,cost=cost):
                with self.assertRaises(AssertionError): sample(obs,t,ack,total,historical,cost=cost)

    def test_live_loop_budget(self):
        now, calls = 0.0, 0
        def clock(): return now
        def sleep(seconds):
            nonlocal now
            now += seconds
        def collect():
            nonlocal now, calls
            now += .01
            calls += 1
            return {'cohorts': {'history': {'total':4,'acknowledged':0,'remaining':4,'historical_only':0}}}, {}
        report = observe_live_drain(.5, collect, lambda: True, clock=clock, sleep=sleep)
        self.assertEqual(calls,3)
        self.assertFalse(report['complete_at_last_sample'])
        self.assertAlmostEqual(report['last_sample_ms'],510)
        self.assertFalse(report['last_sample_within_deadline'])
        self.assertFalse(report['complete_at_last_sample_within_deadline'])
        self.assertAlmostEqual(report['observer_mean_ms'],10)

    def test_live_loop_complete_or_zero_budget(self):
        for duration, ack in ((60,4),(0,0)):
            now = 0.0
            def clock(): return now
            def sleep(seconds): self.fail('no sleep expected')
            def collect():
                nonlocal now
                now += .02
                return {'cohorts': {'history': {'total':4,'acknowledged':ack,'remaining':4-ack,'historical_only':0}}}, {}
            with self.subTest(duration=duration,ack=ack):
                report = observe_live_drain(duration, collect, lambda: True, clock=clock, sleep=sleep)
                self.assertEqual(report['samples'],1)
                self.assertEqual(report['complete_at_last_sample'],ack == 4)
                self.assertEqual(report['complete_at_last_sample_within_deadline'], ack == 4 and duration > 0)
                self.assertAlmostEqual(report['last_sample_ms'],20)

    def test_endpoint_and_frequent_fixed_windows(self):
        for interval, expected_calls in ((None, 2), (.25, 5)):
            now, calls = 0.0, 0
            def clock(): return now
            def sleep(seconds):
                nonlocal now
                now += seconds
            def collect():
                nonlocal now, calls
                calls += 1
                now += .01
                ack = 4 if calls >= 2 else 0
                return {'cohorts': {'history': {'total':4,'acknowledged':ack,
                    'remaining':4-ack,'historical_only':0}}}, {}
            with self.subTest(interval=interval):
                report = observe_live_drain(1, collect, lambda: True,
                    clock=clock, sleep=sleep, interval_seconds=interval, fixed_window=True)
                self.assertEqual(report['samples'], expected_calls)
                self.assertTrue(report['complete_at_last_sample'])
                self.assertAlmostEqual(report['last_sample_ms'],1010)
                self.assertFalse(report['complete_at_last_sample_within_deadline'])
                self.assertAlmostEqual(report['observer_total_ms'],10*expected_calls)
                self.assertFalse(report['process_exited'])

    def test_late_positive_sample_is_not_deadline_proof(self):
        for oversleep, sample_cost, expected in ((0.0, .01, False),
                                                  (.10, .01, False),
                                                  (0.0, 0.0, True)):
            now, calls = 0.0, 0
            def clock(): return now
            def sleep(seconds):
                nonlocal now
                now += seconds + oversleep
            def collect():
                nonlocal now, calls
                calls += 1
                if calls == 2:
                    now += sample_cost
                ack = 1 if calls >= 2 else 0
                return {'cohorts': {'history': {'total':1,'acknowledged':ack,
                    'remaining':1-ack,'historical_only':0}}}, {}
            with self.subTest(oversleep=oversleep, sample_cost=sample_cost):
                report = observe_live_drain(.5, collect, lambda: True, clock=clock,
                    sleep=sleep, interval_seconds=.5)
                self.assertEqual(report['samples'], 2)
                self.assertTrue(report['complete_at_last_sample'])
                self.assertEqual(report['last_sample_within_deadline'], expected)
                self.assertEqual(report['complete_at_last_sample_within_deadline'], expected)

    def test_sample_after_process_exit_is_not_accepted(self):
        now, alive, calls = 0.0, True, 0
        def clock(): return now
        def sleep(seconds):
            nonlocal now
            now += seconds
        def collect():
            nonlocal now, alive, calls
            calls += 1
            now += .01
            if calls == 2: alive = False
            ack = 4 if not alive else 0
            return {'cohorts': {'history': {'total':4,'acknowledged':ack,
                'remaining':4-ack,'historical_only':0}}}, {}
        report = observe_live_drain(1, collect, lambda: alive, clock=clock, sleep=sleep)
        self.assertEqual(report['samples'],1)
        self.assertTrue(report['process_exited'])
        self.assertFalse(report['complete_at_last_sample'])
        alive, calls = True, 1
        with self.assertRaises(RuntimeError):
            observe_live_drain(1, collect, lambda: alive, clock=clock, sleep=sleep)

    def test_event_stage_visibility_and_revision_change(self):
        obs = DrainObservation()
        def record(t, rev, admitted=False, published=False, ack=False):
            event = None if rev is None else {'revision':rev,'digest':('a' if rev==1 else 'b')*64,
                'admitted':admitted,'published':published,'acknowledged':ack}
            obs.record(t, 2, {'cohorts': {'history':{'total':1,'acknowledged':int(ack),
                'remaining':1-int(ack),'historical_only':0}},'event_stages':{37:event}}, {})
        record(10,1,False,True)
        record(30,1,True,True)
        record(50,1,True,True,True)
        state = obs.report()['event_stages'][37]
        self.assertEqual(state['first_seen']['admitted']['previous_negative_sample_started_ms'],8)
        self.assertTrue(state['first_seen']['published']['present_at_initial_sample'])
        self.assertEqual(state['first_seen']['acknowledged']['sample_completed_ms'],50)
        record(60,None)
        self.assertFalse(obs.report()['event_stages'][37]['available_at_last_sample'])
        record(70,2)
        record(90,2,True)
        state = obs.report()['event_stages'][37]
        self.assertEqual(state['identity_changes'],1)
        self.assertEqual(state['identity'],(2,'b'*64))
        self.assertEqual(set(state['first_seen']),{'admitted'})
        self.assertEqual(state['first_seen']['admitted']['previous_negative_sample_started_ms'],68)
        self.assertFalse(state['last_stages']['acknowledged'])

    def test_resource_intervals_distinguish_counter_and_storage_change(self):
        obs = DrainObservation()
        for elapsed, cpu, disk in ((10,1,200),(20,2,300),(30,3,100)):
            obs.record(elapsed,1,{'cohorts':{'history':{'total':1,'acknowledged':0,
                'remaining':1,'historical_only':0}}},
                {'process_start_ticks':7,'cpu_seconds':cpu,'sqlite_bytes':disk})
        report = obs.report()
        self.assertEqual(report['resource_delta']['counter_delta'],{'cpu_seconds':2})
        self.assertEqual(report['resource_delta']['storage_delta_bytes'],{'sqlite_bytes':-100})
        self.assertEqual(report['resource_peaks']['sqlite_bytes'],300)
        self.assertNotIn('process_start_ticks',report['resource_peaks'])
        self.assertEqual(report['resource_first']['sqlite_bytes'],200)
        self.assertEqual(report['resource_last']['sqlite_bytes'],100)

    def test_bounded_summary(self):
        obs = DrainObservation()
        for t in range(1,10001): sample(obs,t,0)
        report = obs.report()
        self.assertEqual(report['samples'],10000)
        self.assertEqual(report['cohorts']['history']['longest_sampled_pending_without_increase_ms'],9999)
        self.assertEqual(len(obs.cohorts),1)
        self.assertEqual(len(obs.resource_peaks),1)


    def test_rejected_resource_scope_does_not_contaminate_accepted_samples(self):
        obs = DrainObservation()
        progress = lambda ack: {'cohorts':{'history':{'total':2,'acknowledged':ack,
            'remaining':2-ack,'historical_only':0}}}
        identity = {'process_pid':42,'process_start_ticks':7,'storage_scope_sha256':'a'*64}
        obs.record(10,1,progress(0),{**identity,'cpu_seconds':1,'sqlite_bytes':100})
        for altered in ({'process_pid':43},{'storage_scope_sha256':'b'*64}):
            with self.assertRaisesRegex(ValueError, 'identities|layouts'):
                obs.record(20,1,progress(2),{**identity,**altered,'cpu_seconds':9,'sqlite_bytes':900})
            self.assertEqual(obs.report()['samples'],1)
            self.assertEqual(obs.report()['cohorts']['history']['last_acknowledged'],0)
            self.assertEqual(obs.report()['max_sample_gap_ms'],0)
        obs.record(30,1,progress(1),{**identity,'cpu_seconds':2,'sqlite_bytes':200})
        report=obs.report()
        self.assertEqual(report['samples'],2)
        self.assertEqual(report['cohorts']['history']['last_acknowledged'],1)
        self.assertEqual(report['resource_peaks'],{'cpu_seconds':2,'sqlite_bytes':200})
        self.assertEqual(report['resource_first']['storage_scope_sha256'],'a'*64)


if __name__ == '__main__': unittest.main()
