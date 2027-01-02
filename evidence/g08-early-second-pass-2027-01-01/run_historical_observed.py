"""Measure the exact historical source on its authenticated early second-pass cut."""
from pathlib import Path
import sys

from auth_second import authenticate
from run_second import run, save

root,raw,source=(Path(arg).resolve() for arg in sys.argv[1:])
output=root/"evidence"
work,info=authenticate(raw,root/"input")
save(output/"authenticated-input.json",info)
run(output/"historical-observed","historical-observed",source,work,info)
