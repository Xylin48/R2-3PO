from contextlib import closing
from pathlib import Path
import sqlite3
import sys
import tempfile
from r2_cognitive_prepared_knowledge_lane_runtime import invoke, check_cut
from r2_cognitive_prepared_classification_runtime import clone
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role, MANIFEST
from r2_cognitive_prepared_cut_runtime import rows_hash, schema_hash

for journal in ('DELETE','WAL'):
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        seed=root/'seed'; seed.mkdir()
        invoke([sys.argv[3],'--seed-compatibility',str(seed),'6'])
        split=root/'split'
        native_dir=root/'native'; native_dir.mkdir()
        delivery=enroll_index(split,assemble_index(seed/'index',split))
        work_path,queue_path=root/'work.db',root/'queue.db'
        for kind,path in [('work',work_path),('queue',queue_path),('native.db',native_dir/'native.db')]:
            clone(seed/kind,path)
        marker=native_dir/'.r2-cognitive-set-v1'
        marker.write_bytes(b'R2CISET1'+b''.join(delivery.identity()[:4]))
        manifest=split/MANIFEST
        with (closing(open_role(split,'episodic')) as source,closing(open_role(split,'knowledge')) as target,
              closing(sqlite3.connect(work_path)) as work,closing(sqlite3.connect(queue_path)) as queue):
            dbs=source,target,work,queue
            for db in dbs:
                assert db.execute(f'PRAGMA journal_mode={journal}').fetchone()[0].upper()==journal
                db.commit()
            schema=schema_hash(source)
            base=rows_hash(source,schema)
            quota,=work.execute('SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta')
            before=[list(db.iterdump()) for db in dbs]
            for mode in ('selected','idle','yield'):
                params=[str(manifest),str(native_dir),str(work_path),str(queue_path),
                        str(split/'episodic.db'),str(split/'knowledge.db'),mode,*map(str,quota)]
                samples=[list(map(int,invoke([binary,*params]).split())) for binary in sys.argv[1:3]]
                assert samples[0][:-1]==samples[1][:-1],(journal,mode,samples)
                assert [x[-1] for x in samples]==[2,1],(journal,mode,samples)
                assert [list(db.iterdump()) for db in dbs]==before
                check_cut(source,target,schema,base,delivery.identity())
                print(journal,mode,samples)
