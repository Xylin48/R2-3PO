"""Attach commit-scoped VFS timing only to the disposable prepared-host build."""
from pathlib import Path
import sys

root=Path(sys.argv[1])
source=root/"r2_ci_prepared_source.h"
core=root/"r2.c"
if not (root/"source-commit-io.h").is_file():
    raise ValueError("the verified diagnostic header is missing")

def replace_once(text, before, after):
    if text.count(before)!=1:
        raise ValueError(f"source anchor changed: {before!r}")
    return text.replace(before,after)

include='#include "r2_ci_prepared_delivery.h"'
call='    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) {'
s=replace_once(source.read_text(),include,include+'''
#if defined(R2_TEST_PREPARED_LAYOUT)
#include "source-commit-io.h"
#endif''')
s=replace_once(s,call,'''#if defined(R2_TEST_PREPARED_LAYOUT)
    const int commit_rc=r2_g08_source_commit_observed(source,group.first,group.last);
#else
    const int commit_rc=sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL);
#endif
    if(commit_rc==SQLITE_OK && sqlite3_get_autocommit(source)) {''')
# Keep the original writer timing instrumentation's commit anchor.
text=core.read_text()
main='int main(void)\n{'
text=replace_once(text,main,main+'''
#if defined(R2_TEST_PREPARED_LAYOUT)
    if (r2_g08_commit_io_init()!=SQLITE_OK) {
        fprintf(stderr,"[G08 Commit IO] registration failed.\\n");
        return 1;
    }
#endif''')
source.write_text(s)
core.write_text(text)
