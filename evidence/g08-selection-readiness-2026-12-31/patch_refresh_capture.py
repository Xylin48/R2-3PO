"""Adapt the disposable observer to stop on a real cursor prefix."""
from pathlib import Path
import sys

p=Path(sys.argv[1])
code=p.read_text()
anchor="*, entry_verified=63, entry_head=9334):"
assert code.count(anchor)==1
code=code.replace(anchor,"*, entry_verified=63, entry_head=9334, stop_after_refresh=None, allow_pending=False):")
anchor="                    try:\n                        uri ="
assert code.count(anchor)==1
code=code.replace(anchor,'''                    if stop_after_refresh is not None:
                        lines=log.read_text(errors="replace").splitlines()
                        reads=[line.split()[-9:] for line in lines if "G08_REFRESH " in line]
                        if any(int(r[4])>=stop_after_refresh for r in reads):
                            end_reason="selected-source-prefix-visible"
                            break
                    try:
                        uri =''')
code=code.replace('if line.split()[2] == "0"', 'if line.split()[2] == "0" and line.split()[1] == "r2_ci_prepared_extended_build_step"')
code=code.replace('and before["projection"]["current_rows_verified"]', 'and (allow_pending or before["projection"]["current_rows_verified"])')
p.write_text(code)
