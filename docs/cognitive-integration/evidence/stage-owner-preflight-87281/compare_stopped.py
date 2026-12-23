from pathlib import Path
from contextlib import closing
import hashlib, json, os, sqlite3, subprocess, tempfile, tarfile, zipfile
base=Path(__file__).parent
archive=Path('/mnt/data/github-actions-artifact-17614444754.zip')
assert hashlib.file_digest(archive.open('rb'),'sha256').hexdigest()=='feed900267688ea907adeb4385d29846dc7d788796685e65d118adf4db1829bb'
mode=os.environ.get('BUILD_MODE','ordinary'); suffix='-san' if mode=='san' else ''
for n in ('control','candidate'):
    with tempfile.TemporaryDirectory(prefix='r2-stopped-preparation-') as tmp:
        d=Path(tmp)
        with zipfile.ZipFile(archive) as z: assert z.testzip() is None; z.extractall(d)
        with tarfile.open(d/'matched.tar.xz') as tar:tar.extractall(d,filter='data')
        w=d/'matched/run/full-review/four-file/workspace'; native=w/'R2/r2_memory.db'; work=w/'cognitive-workspace.db'; queue=w/'cognitive-queue.db'; idx=w/'cognitive-prepared'; marker=w/'R2/.r2-cognitive-set-v1'; manifest=idx/'split-projection.json'
        def raw(p): return hashlib.file_digest(p.open('rb'),'sha256').hexdigest()
        def snapshot():
            with closing(sqlite3.connect(work.as_uri()+'?mode=ro',uri=True)) as db:
                return [db.execute(q).fetchall() for q in ('select * from ci_thread order by id','select * from ci_concept_checkpoint order by thread,version','select * from ci_concept_reasoning order by id','select * from ci_extended_assessment order by thread,start_version,ordinal','select * from ci_extended_synthesis order by thread,start_version,through_count','select * from ci_extended_decision_v1 order by receipt')]
        with closing(sqlite3.connect(work.as_uri()+'?mode=ro',uri=True)) as db:
            thread,version=db.execute('select id,version from ci_thread').fetchone();quota=db.execute('select q1,q2,q3,q4,q5 from ci_workspace_meta').fetchone()
        before=snapshot(); original={str(p.relative_to(w)):raw(p) for p in (native,marker,manifest,queue)}
        args=[str(base/(n+'-stopped-host'+suffix)),str(manifest),str(w/'R2'),str(work),str(queue),str(idx/'episodic.db'),str(idx/'knowledge.db'),str(native),str(thread),str(version),*map(str,quota)]
        proc=subprocess.run(args,capture_output=True,text=True,timeout=45)
        print(n,mode,'exit',proc.returncode,flush=True);print(proc.stdout,end='',flush=True);print(proc.stderr,end='',flush=True)
        assert proc.returncode==0,(n,proc.returncode,proc.stderr)
        assert snapshot()==before
        assert original=={str(p.relative_to(w)):raw(p) for p in (native,marker,manifest,queue)}
        for p in w.rglob('*.db'):
            with closing(sqlite3.connect(p.as_uri()+'?mode=ro',uri=True)) as db: assert db.execute('pragma integrity_check').fetchall()==[('ok',)] and db.execute('pragma foreign_key_check').fetchall()==[]
        with closing(sqlite3.connect(work.as_uri()+'?mode=ro',uri=True)) as db:
            assert db.execute('select position,seal is not null from ci_extended_manifest_v1').fetchall()==[(80,1)]
            assert db.execute('select position,verified from ci_extended_verify_v1').fetchall()==[(1,0)]
        (base/(n+'-'+mode+'-stopped.log')).write_text(proc.stdout+proc.stderr)
