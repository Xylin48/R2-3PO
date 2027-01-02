"""Same-worker, same-binary ABBA placement sensitivity diagnostic.

Only the disposable workspace's backing filesystem changes. The original
fixture runner, scheduler, SQL journal and synchronous policy, proof and
receipt owners, and diagnostic deadline remain unchanged. Volatile memory
is a diagnostic contrast, never a durability or qualification result.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import traceback

here=Path(__file__).resolve().parent
prior=here.parent/"g08-later-second-pass-2027-01-02"
sys.path.insert(0,str(prior))
from auth_second import authenticate
from authentic_boundary import inventory
import run_second
from run_second import save

ORDER=(("disk-a","disk"),("memory-a","memory"),("memory-b","memory"),("disk-b","disk"))
def command(*args):
    return subprocess.check_output(args,text=True).strip()

def mount_info(path):
    return json.loads(command("findmnt","--json","--target",str(path),"-o","TARGET,SOURCE,FSTYPE,OPTIONS"))["filesystems"][0]

def main(root,raw,source):
    output=root/"evidence"
    output.mkdir(exist_ok=True)
    original,info=authenticate(raw,root/"input")
    save(output/"authenticated-input.json",info)
    entry_pin=inventory(original)
    active=root/"active"
    active.mkdir()
    fixture=run_second.fixture
    compile_original=fixture.compile_core
    runtime_original=fixture.runtime_environment
    binary=compile_original(active,source_root=source,accelerate_reflection=False,
                             prepared_layout=True,accelerate_cognitive_model=True)
    fixed=root/"same-executable"
    shutil.copy2(binary,fixed)
    sha=hashlib.sha256(fixed.read_bytes()).hexdigest()
    shutil.rmtree(active)
    backing=mount_info(root)
    assert backing["fstype"]!="tmpfs"
    worker=dict(kernel=command("uname","-a"),cpu=command("lscpu"),compiler=command("cc","--version"),
                sqlite=command("pkg-config","--modversion","sqlite3"),disk=backing,order=ORDER,
                binary_sha256=sha,source_root=str(source),active_path=str(active))
    save(output/"worker.json",worker)
    cases=[]
    failure=False
    mounted=False
    medium=None

    def compile_same(base,**kwargs):
        nonlocal mounted
        assert base==active and kwargs==dict(source_root=source,accelerate_reflection=False,
                                            prepared_layout=True,accelerate_cognitive_model=True)
        work=base/"workspace"
        work.mkdir()
        if medium=="memory":
            subprocess.run(["sudo","mount","-t","tmpfs","-o",
                            f"size=256m,mode=0700,uid={os.getuid()},gid={os.getgid()}",
                            "tmpfs",str(work)],check=True)
            mounted=True
        m=mount_info(work)
        assert (m["fstype"]=="tmpfs")== (medium=="memory")
        assert medium=="memory" or m["fstype"]==backing["fstype"]
        save(base/"placement.json",dict(medium=medium,mount=m,dev=work.stat().st_dev,
                                        free_bytes=shutil.disk_usage(work).free,
                                        binary_sha256=sha))
        dest=base/"r2-offline-conversation"
        shutil.copy2(fixed,dest)
        assert hashlib.sha256(dest.read_bytes()).hexdigest()==sha
        return dest

    def runtime(work,*args,**kwargs):
        env=runtime_original(work,*args,**kwargs)
        env["R2_G08_VFS_PATH"]=str(work.parent/"dispatch-vfs.tsv")
        return env

    fixture.compile_core=compile_same
    fixture.runtime_environment=runtime
    try:
        for name,medium in ORDER:
            mounted=False
            retained=output/name
            case=dict(name=name,medium=medium)
            try:
                run_second.run(active,name+"-observed",source,original,info)
                assert inventory(original)==entry_pin
                case["status"]="completed"
            except Exception:
                failure=True
                case["status"]="failed"
                case["error"]=traceback.format_exc()
                print(case["error"],file=sys.stderr,flush=True)
            finally:
                try:
                    if active.is_dir():
                        shutil.copytree(active,retained)
                    else:
                        retained.mkdir()
                    save(retained/"case.json",case)
                finally:
                    if mounted:
                        subprocess.run(["sudo","umount",str(active/"workspace")],check=True)
                        mounted=False
                    if active.is_dir():
                        shutil.rmtree(active)
            cases.append(case)
            save(output/"completed.json",dict(cases=cases,binary_sha256=sha))
    finally:
        fixture.compile_core=compile_original
        fixture.runtime_environment=runtime_original
        if mounted:
            subprocess.run(["sudo","umount",str(active/"workspace")],check=True)
    assert hashlib.sha256(fixed.read_bytes()).hexdigest()==sha
    assert inventory(original)==entry_pin
    return failure

if __name__=="__main__":
    root,raw,source=(Path(p).resolve() for p in sys.argv[1:])
    raise SystemExit(main(root,raw,source))
