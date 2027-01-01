"""Authenticate the frame-73 producer cut and continue only its unverified tail."""
from pathlib import Path
import json
import sys
import zipfile

from authentic_boundary import boundary, digest, encode
import native_predecision

root, archive, source, donor = (Path(p).resolve() for p in sys.argv[1:])
assert digest(archive) == "1ed90c74c338648fab32970e818e4c1b86bdc57a5b81916a092e9348120be40f"
with zipfile.ZipFile(archive) as z:
    assert z.testzip() is None
    producer = json.loads(z.read("native/result.json"))
    stopped = json.loads(z.read("native/stop.json"))
    assert producer["exit_status"] == stopped["status"] == 0
    assert producer["after"]["verify"] == [[73,0]] and producer["admitted"] == 10
    members = [name for name in z.namelist() if name.startswith("native/workspace/")]
    assert members
    z.extractall(root/"prior", members)
work = root/"prior/native/workspace"
before = boundary(work)
assert json.loads(encode(before)) == producer["after"]
assert before["protected_sha256"] == "25203b1bef58bab3b0d4ac4962686d9742093060c7553aff210d7f632606061e"
assert before["projection"]["head"] == 9570 and before["projection"]["current_rows_verified"]
assert not before["decisions"]
base = native_predecision.read_native_base(donor)
native_predecision.capture(root,work,source,base,entry_verified=73,entry_head=9570)
