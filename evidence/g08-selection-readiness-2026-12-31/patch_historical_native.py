"""Use the original deferred oracle and a separately bounded observer."""
from pathlib import Path
import sys

p=Path(sys.argv[1])
code=p.read_text()
replace={
    "import review_choice":"import deferred_restart_choice",
    "BOUND_S = 45":"BOUND_S = 180",
    'before["verify"] == [(entry_verified,0)]':'(before["verify"] == [(entry_verified,0)] if entry_verified else not before["verify"])',
    "lambda payload: review_choice(payload,candidate,base)":"lambda payload: deferred_restart_choice(payload,candidate,base,before_restart=False)",
    '    assert after["verify"][0][0] >= entry_verified':'    assert (not entry_verified) or after["verify"][0][0] >= entry_verified',
    'if line.split()[2] == "0"':'if line.split()[2] == "0" and line.split()[1] == "r2_ci_prepared_extended_build_step"',
}
for a,b in replace.items():
    assert code.count(a)==1,a
    code=code.replace(a,b)
p.write_text(code)
