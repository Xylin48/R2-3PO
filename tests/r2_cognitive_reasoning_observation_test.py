"""Detached tests for live-offer measurements, not model execution."""
from copy import deepcopy
import json
import unittest

from r2_cognitive_reasoning_observation import (
    summarize_reasoning, valid_reasoning_observation, has_completed_review_offer)


def offer(candidate=3, *, done=0, deferred=0, gaps=0, review_pass=1,
          total=53, integrated=None, retry=False):
    visited=done+deferred+gaps
    data = {"candidate":candidate,"source_identities":5,"included_user_utterances":1,
            "comparison_reconciliation_pending":False,"registry_review_incomplete":False,
            "utterances":[{"slot":1,"native_event":101,"source_revision":1,"user_text":"observed"}],
            "extended_inventory":{"complete_observed_inventory":True,"epoch":8,"classification_rows":54,
                "comparison_rows":0,"distinct_dependencies":total+1,"distinct_life_log_roots":total,
                "native_sweep_validated":True,"native_dependencies_attempted":total+1,
                "native_dependencies_current":total+1,"admissible_life_log_roots":total}}
    stage = {"distinct_native_roots":total,"explicitly_assessed":done,"unresolved_roots":gaps,
             "deferred_roots":deferred,"visited_roots":visited,"review_pass":review_pass,"retry_available":retry}
    if visited < total:
        stage.update(target_available=True,assessment_slot=1,next_native_event=101)
    if integrated is not None:
        stage.update(integrated_rationales=integrated,synthesis_complete=integrated==total,
                     next_rationales=[{"native_event":101+i,"reasoning_receipt":i+1}
                                      for i in range(integrated,min(total,integrated+2))])
        if integrated == total:
            stage["adoption_seal"]="a"*64
    data["extended_semantic_review"]=stage
    return data


def record(data, ordinal=0, phase="initial_process", response=True):
    return {"ordinal":ordinal,"phase":phase,"stage":"concept_reasoning",
            "request_elapsed_ns":ordinal*1000000,
            "request":{"model":"fixture","messages":[{"role":"system","content":"policy"},
                {"role":"user","content":json.dumps(data) if not isinstance(data,str) else data}]},
            "response":{"message":{"content":"{}"}} if response else None}


def model_receipt(records):
    phases={}
    for row in records:
        p=phases.setdefault(row["phase"],{"requests":0,"by_stage":{"concept_reasoning":0}})
        p["requests"]+=1
        p["by_stage"]["concept_reasoning"]+=1
    return {"requests":len(records),"phases":phases,"reasoning_offers":summarize_reasoning(records)}


def empty_model_observation():
    return model_receipt([])


def full_review_model(candidate=3,deferred=False):
    rows=[]
    if deferred:
        rows.append(record(offer(candidate,done=52,deferred=1,retry=True),0))
    rows.append(record(offer(candidate,done=53,integrated=53,review_pass=2 if deferred else 1),
                       len(rows),"restart_process"))
    return model_receipt(rows)


class ReasoningOfferTests(unittest.TestCase):
    def test_live_offers_do_not_treat_retry_as_regression_or_omission_as_zero(self):
        data=offer(done=16,deferred=1)
        data["comparison_reconciliation_pending"]=True
        rows=[record(data,0),record(offer(done=52,deferred=1,retry=True),1),
              record(offer(review_pass=2),2,"restart_process",False),
              record(offer(done=53,review_pass=2,integrated=52),3,"restart_process"),
              record(offer(done=53,review_pass=2,integrated=53),4,"restart_process")]
        model=model_receipt(rows)
        self.assertTrue(valid_reasoning_observation(model,strict=True))
        self.assertTrue(has_completed_review_offer(model,3,53,deferred=True))
        self.assertFalse(has_completed_review_offer(model,3,53,deferred=False))
        summary=model["reasoning_offers"]["summary"]
        self.assertEqual((summary["requests"],summary["responses_observed"],summary["max_deferred_roots"],
                          summary["max_unvisited_roots"],summary["max_synthesis_page_rows"],
                          summary["comparison_pending_offers"]),(5,4,1,53,1,1))
        self.assertEqual(model["reasoning_offers"]["rows"][0]["offer"]["extended"]["unassessed"],37)
        self.assertFalse(valid_reasoning_observation(model,strict=True,enabled=False))

    def test_unknown_historical_metadata_and_invalid_current_payload(self):
        missing=model_receipt([record("not JSON")])
        self.assertTrue(valid_reasoning_observation(missing))
        self.assertFalse(valid_reasoning_observation(missing,strict=True))
        self.assertIsNone(missing["reasoning_offers"]["summary"]["max_unvisited_roots"])
        data=offer()
        data["extended_semantic_review"]["visited_roots"]=10
        invalid=model_receipt([record(data)])
        self.assertFalse(valid_reasoning_observation(invalid,strict=True))
        self.assertEqual(invalid["reasoning_offers"]["summary"]["unavailable"],1)

    def test_tampered_summary_stage_inventory_and_time_refused(self):
        rows=[record(offer(),0),record(offer(done=1),1,"restart_process")]
        model=model_receipt(rows)
        for mutate in (
            lambda m:m["reasoning_offers"]["summary"].update(extended_offers=0),
            lambda m:m["reasoning_offers"]["rows"][0]["offer"]["extended"].update(unassessed=1),
            lambda m:m["reasoning_offers"]["rows"][1].update(elapsed_ns=-1),
            lambda m:m["phases"]["restart_process"]["by_stage"].update(concept_reasoning=0),
            lambda m:m["reasoning_offers"]["rows"][1].update(ordinal=0)):
            bad=deepcopy(model)
            mutate(bad)
            self.assertFalse(valid_reasoning_observation(bad,strict=True))
        self.assertTrue(valid_reasoning_observation(empty_model_observation(),strict=True,enabled=False))


if __name__ == "__main__":
    unittest.main()
