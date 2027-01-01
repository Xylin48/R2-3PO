"""Put HTTP observer timestamps and native readiness gates on one bounded clock."""
from collections import Counter
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import digest
from summarize_refresh import payloads


def correlate(archive, prefix, expected_origin):
    raw = archive.read(prefix+"native.log").decode(errors="replace").splitlines()
    requests = json.loads(archive.read(prefix+"model-transcript.json"))["records"]
    gates = [list(map(int,x)) for x in payloads(raw,"G08_GATE_CURSOR")]
    state = [list(map(int,x)) for x in payloads(raw,"G08_REASON_GATE")]
    starts = [int(x[0]) for x in payloads(raw,"G08_REASON_START")]
    returns = [int(x[0]) for x in payloads(raw,"G08_REASON_RETURN")]
    reason = [r for r in requests if r["stage"]=="concept_reasoning"]
    assert len(starts)==len(returns)==len(reason) and starts
    assert len(gates)==len(state)
    # The fixture begin timestamp lies after native call entry and before
    # native return. Intersect all measured intervals, retaining uncertainty.
    lower = max(a-r["request_elapsed_ns"] for a,r in zip(starts,reason,strict=True))
    upper = min(b-r["request_elapsed_ns"] for b,r in zip(returns,reason,strict=True))
    assert lower<=upper
    if expected_origin is not None:
        assert lower<=expected_origin<=upper
        lower=upper=expected_origin
    windows=[]
    begin=-1
    for start in starts:
        nearby=[(g,s) for g,s in zip(gates,state,strict=True) if begin<g[0]<=start]
        readiness=next(g[0] for g,s in nearby if g[1] and g[2]==1)
        last=nearby[-1]
        assert last[0][1] and last[0][2]==1 and last[1][-1]==1
        models=[]
        for request in requests:
            if request["stage"]!="formation":
                continue
            lo=lower+request["request_elapsed_ns"]
            hi=upper+request["request_elapsed_ns"]
            if hi>begin and lo<start:
                if hi<readiness:
                    relation="before-first-ready"
                elif lo>=readiness:
                    relation="after-first-ready"
                else:
                    relation="uncertain-at-readiness"
                models.append(dict(relation=relation,ordinal=request["ordinal"],
                                   emission_lower_ns=lo,emission_upper_ns=hi,
                                   returned=request["response"] is not None))
        windows.append(dict(first_ready_ns=readiness,ready_to_reason_ns=start-readiness,
                            ready_while_model_due=sum(g[1]>0 and g[2]==1 and s[-1]==1 for g,s in nearby),
                            refresh_while_model_due=sum(g[1]>0 and g[2]==0 and s[-1]==1 for g,s in nearby),
                            formation_by_readiness=Counter(r["relation"] for r in models),formation=models))
        begin=start
    return dict(origin_lower_ns=lower,origin_upper_ns=upper,windows=windows)


if __name__=="__main__":
    pair,cold,out=map(lambda x:Path(x).resolve(),sys.argv[1:])
    assert digest(pair)=="300c2018441d32a6916e6904f6971c3b97b939e9d9c256fb3b614746a5915ada"
    assert digest(cold)=="dcd1a88a5bb4c29b307c4b42de7b99091be57addf805b416617039db5284c175"
    with zipfile.ZipFile(pair) as z,zipfile.ZipFile(cold) as q:
        assert z.testzip() is None and q.testzip() is None
        origin=json.loads(z.read("evidence/observed/result.json"))["observer_start_ns"]
        result=dict(foreground_overlap=correlate(z,"evidence/observed/",origin),cold_recovery=correlate(q,"",None))
    out.write_text(json.dumps(result,indent=2)+"\n")
    print(json.dumps(result,indent=2))
