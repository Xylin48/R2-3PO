"""Execute the original bounded later-cut runner with an output-only trace path."""
from pathlib import Path
import runpy
import sys

prior=Path(__file__).resolve().parents[1]/"g08-later-second-pass-2027-01-02"
sys.path.insert(0,str(prior))
import run_second
original_env=run_second.fixture.runtime_environment

def diagnostic_environment(work,*args,**kwargs):
    env=original_env(work,*args,**kwargs)
    env["R2_G08_VFS_PATH"]=str(Path(work).resolve().parent/"dispatch-vfs.tsv")
    return env

run_second.fixture.runtime_environment=diagnostic_environment
entry=prior/"measure_ordinary_lanes.py"
sys.argv[0]=str(entry)
runpy.run_path(str(entry),run_name="__main__")
