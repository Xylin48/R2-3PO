"""Reconcile every locally ready and model-due optional round with the native result."""
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import digest
from read_choice import parse
from summarize_refresh import payloads


def read(path, expected):
    assert digest(path)==expected
    with zipfile.ZipFile(path) as archive:
        assert archive.testzip() is None
        lines=archive.read("native.log").decode(errors="replace").splitlines()
    ticks=parse(lines)
    starts=[int(row[0]) for row in payloads(lines,"G08_REASON_START")]
    result=[]
    for i,tick in enumerate(ticks):
        if not tick["ready"] or not tick["due"]:
            continue
        end=ticks[i+1]["clock"] if i+1<len(ticks) else float("inf")
        result.append(dict(thread=tick["thread"],version=tick["version"],
             first_lane="formation" if tick["first"] else "reasoning",
             consumed_lane=("formation" if tick["chosen"] else "reasoning") if tick["used"] else None,
             reasoning_statuses=[result for _,result in tick["status_events"]],
             reason_transport_calls=sum(tick["clock"]<=stamp<end for stamp in starts),
             formation_offers=[event["offer"] for event in tick["formation"]]))
    return result


if __name__=="__main__":
    early,later,out=map(Path,sys.argv[1:])
    evidence=dict(early=read(early,"d6f936e4047393d37f7a69a3d94745babb3964c798900d96cef3f3e778ee5f2f"),
                  later=read(later,"53c055503b3495a59953174b2af6138061b0b9d15740c3ff7e1e9f25f48dbea0"))
    out.write_text(json.dumps(evidence,indent=2)+"\n")
    print(json.dumps(evidence,indent=2))
