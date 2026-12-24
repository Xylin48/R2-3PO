from pathlib import Path
import shutil
r=Path(__file__).resolve().parent; dest=r/'queue-vfs-src'; assert not dest.exists(); shutil.copytree(r/'exact',dest)
p=dest/'r2_ci_prepared_turn_admission.h'; s=p.read_text(); a=s.index('static inline R2CIPreparedAckResult r2_ci_prepared_turn_enqueue_observed('); b=s.index('\n{',a)+2; s=s[:b]+'\n    QueueProbe __attribute__((cleanup(queue_probe_end))) qp; queue_probe_begin(&qp,p?p->queue:NULL,out_acked);'+s[b:]; p.write_text(s)
s=(r/'host-probe.c').read_text();s=s.replace('#include "r2_ci_prepared_scheduler.h"','#include "queue-vfs.h"\n#include "r2_ci_prepared_scheduler.h"',1);s=s.replace('assert(argc==9);','assert(argc==9); diag_vfs_install();',1);s=s.replace('r2_layout_host_close();assert(sqlite3_close(native)==SQLITE_OK);','r2_layout_host_close();assert(sqlite3_close(native)==SQLITE_OK); diag_vfs_emit();',1);assert 'diag_vfs_emit();' in s;(r/'host-probe-queue-vfs.c').write_text(s)
