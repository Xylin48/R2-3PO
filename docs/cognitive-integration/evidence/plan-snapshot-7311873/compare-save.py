from pathlib import Path
import zipfile,tarfile,tempfile,subprocess,hashlib,sqlite3,os
from contextlib import closing
scenario=os.environ.get('SCENARIO','full-review')
art,sha={'full-review':('17675110266','6277137f2ab139430057e8ad7abcca4831f8bffa112d992f8a5a7a1b8581e9fc'),'deferred-review':('17615694136','b04754209c80a09a5e70cce055d3d292d076e553038464e86d21e0d277800480')}[scenario]
p=Path('/mnt/data/github-actions-artifact-'+art+'.zip');assert hashlib.sha256(p.read_bytes()).hexdigest()==sha
base=Path(__file__).parent
for mode in ('control','candidate'):
 with tempfile.TemporaryDirectory(prefix='r2-payload-boundary-') as tmp:
  d=Path(tmp)
  with zipfile.ZipFile(p) as z: assert z.testzip() is None;z.extractall(d)
  with tarfile.open(d/'matched.tar.xz') as tar:tar.extractall(d,filter='data')
  w=d/'matched/run'/scenario/'four-file/workspace';work=w/'cognitive-workspace.db';native=w/'R2/r2_memory.db';idx=w/'cognitive-prepared'
  with closing(sqlite3.connect(work.as_uri()+'?mode=ro',uri=True)) as db: thread,version=db.execute('select id,version from ci_thread').fetchone();quota=db.execute('select q1,q2,q3,q4,q5 from ci_workspace_meta').fetchone()
  suffix=os.environ.get('SUFFIX','');args=[str(base/(mode+'-save'+suffix)),str(idx/'split-projection.json'),str(w/'R2'),str(work),str(w/'cognitive-queue.db'),str(idx/'episodic.db'),str(idx/'knowledge.db'),str(native),str(thread),str(version),*map(str,quota)]
  proc=subprocess.run(args,capture_output=True,text=True,timeout=40);print(mode,proc.returncode,proc.stdout,proc.stderr,sep='\n',flush=True);assert proc.returncode==0
  for file in w.rglob('*.db'):
   with closing(sqlite3.connect(file.as_uri()+'?mode=ro',uri=True)) as db: assert db.execute('pragma integrity_check').fetchall()==[('ok',)] and db.execute('pragma foreign_key_check').fetchall()==[]
  (base/(scenario+'-'+mode+'-save'+suffix+'.log')).write_text(proc.stdout+proc.stderr)
