"""Profile the real 105/27 deferred cut under the later original control."""
from pathlib import Path
import sys
from authentic_boundary import inspect
from native_predecision import capture, read_native_base

root, archive, source = (Path(p).resolve() for p in sys.argv[1:])
raw, prior=inspect(root/"input",archive,"deferred",
    "e65943843b926eb33d4e1f57059bcea180e643ab0a7d1c1c8c08301a9d254253")
assert prior["native_revision"]=="29adb60577d41436d2277ab42bf0be74f4c830d6"
assert prior["inner_sha256"]=="eb6159bd9f7e380855a9f7f45b648ba544f2d64f040dcd2faf5862dc764421e0"
assert prior["counts"]==[(2,52),(56,53)] and prior["synthesis"]==[(56,27,53)]
assert prior["projection"]["head"]==17252
assert prior["projection"]["current_rows_verified"] and not prior["decisions"]
cut=prior["verify"][0][0] if prior["verify"] else 0
capture(root,raw,source,read_native_base(archive),entry_verified=cut,entry_head=17252)
