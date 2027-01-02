"""Add dispatch VFS measurement after the source-phase overlay."""
from pathlib import Path
import shutil
import sys

root=Path(sys.argv[1])
support=Path(__file__).with_name("g08_dispatch_vfs.h")
shutil.copy2(support,root/support.name)

def once(s,a,b):
    assert s.count(a)==1,(a,s.count(a))
    return s.replace(a,b,1)

p=root/"r2.c"
s=p.read_text()
s=once(s,"#define _XOPEN_SOURCE 700\n",
       "#define _XOPEN_SOURCE 700\n#if defined(R2_TEST_PREPARED_LAYOUT)\n#include \"g08_dispatch_vfs.h\"\n#endif\n")
s=once(s,"int main(void)\n{",
       "int main(void)\n{\n#if defined(R2_TEST_PREPARED_LAYOUT)\n    if(g08_vfs_init()!=SQLITE_OK) return 1;\n#endif")
p.write_text(s)
p=root/"tests/r2_ci_prepared_host_experiment.h"
s=p.read_text()
s=once(s,"static unsigned r2_layout_host_tick(uint64_t now)\n{",
       "static unsigned r2_layout_host_tick(uint64_t now)\n{\n    g08_vfs_prepare();")
s=once(s,"    else *h=(R2PreparedHostExperiment){0};\n    pthread_mutex_unlock(&prepared_host_lock);\n}",
       "    else *h=(R2PreparedHostExperiment){0};\n    pthread_mutex_unlock(&prepared_host_lock);\n    g08_vfs_dump();\n}")
p.write_text(s)
