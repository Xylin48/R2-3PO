from pathlib import Path

def apply(path, pairs):
    target=Path(path)
    content=target.read_text()
    for begin, replacement in pairs:
        assert content.count(begin)==1, (path, begin)
        content=content.replace(begin,replacement)
    target.write_text(content)

apply("r2.c", [
    ('#include <sqlite3.h>\n', '#include <sqlite3.h>\n#ifdef R2_TEST_PREPARED_LAYOUT\n#include "g08_sql_timing.h"\n#endif\n'),
])

apply("tests/r2_ci_prepared_host_experiment.h", [
    ('    if(!h->maintenance_due) {\n        int first=h->formation_first;',
     '    if(!h->maintenance_due) {\n        g08_sql_enter(5);\n        int first=h->formation_first;'),
    ('    if(h->recovery_pause) {\n        /* The next clean slice',
     '    g08_sql_leave();\n    if(h->recovery_pause) {\n        /* The next clean slice'),
    ('        backlog=r2_prepared_host_backlog_locked(h);\n        h->scheduler.core.recurrent.pair_maintenance=backlog;',
     '        g08_sql_enter(1);\n        backlog=r2_prepared_host_backlog_locked(h);\n        g08_sql_leave();\n        h->scheduler.core.recurrent.pair_maintenance=backlog;'),
    ('        R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_step_mode',
     '        g08_sql_enter(2);\n        R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_step_mode'),
    ('        if(!r2_ci_prepared_aux_connections(&h->placement))\n            status=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;',
     '        g08_sql_leave();\n        if(!r2_ci_prepared_aux_connections(&h->placement))\n            status=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;'),
    ('        if(status!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)\n            backlog=r2_prepared_host_backlog_locked(h);',
     '        if(status!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) {\n            g08_sql_enter(3);\n            backlog=r2_prepared_host_backlog_locked(h);\n            g08_sql_leave();\n        }'),
    ('        const int clear=ordinary &&',
     '        g08_sql_enter(4);\n        const int clear=ordinary &&'),
    ('h->scheduler.core.source.recent.through,h->scheduler.core.recurrent.recent_queue_work);',
     'h->scheduler.core.source.recent.through,h->scheduler.core.recurrent.recent_queue_work);\n        g08_sql_leave();'),
    ('static void r2_layout_host_close(void)\n{',
     'static void r2_layout_host_close(void)\n{\n    static int reported;\n    if(!reported) {g08_sql_report();reported=1;}'),
])
