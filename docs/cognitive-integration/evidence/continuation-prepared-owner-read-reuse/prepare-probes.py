from pathlib import Path

probe = r'''
typedef struct {
    unsigned catalog, revision, owner, reserves;
} OwnerSQLTrace;

static int trace_owner(unsigned kind,void *context,void *statement,void *unused)
{
    (void)unused;
    if(kind!=SQLITE_TRACE_STMT) return 0;
    OwnerSQLTrace *trace=context;
    const char *sql=sqlite3_sql(statement);
    if(!sql) return 0;
    if(strstr(sql,"SELECT type,name,tbl_name,sql FROM main.sqlite_schema")) trace->catalog++;
    if(strstr(sql,"FROM main.ci_source_revision WHERE generation=?1")) trace->revision++;
    if(strstr(sql,"SELECT observation,status,generation FROM main.ci_owner_probe WHERE owner=?1")) trace->owner++;
    if(!strcmp(sql,"BEGIN IMMEDIATE;")) trace->reserves++;
    return 0;
}

static int finish_trace(R2CIPreparedConnections *p,const char *name,const char *mode,
    const OwnerSQLTrace *source,const OwnerSQLTrace *knowledge)
{
    if(sqlite3_trace_v2(p->episodic,0,NULL,NULL)!=SQLITE_OK ||
        sqlite3_trace_v2(p->knowledge,0,NULL,NULL)!=SQLITE_OK) return -1;
    FILE *stream=fopen(getenv("R2_PREPARED_OWNER_SQL_TRACE"),"a");
    if(!stream) return -1;
    int printed=fprintf(stream,"%s %s %u %u %u %u %u %u %u %u\n",name,mode,
        source->catalog,source->revision,source->owner,source->reserves,
        knowledge->catalog,knowledge->revision,knowledge->owner,knowledge->reserves);
    return fclose(stream) || printed<0?-1:0;
}
'''

for suite in ("prepared_turn_admission", "prepared_consolidation_lane", "prepared_workspace_delivery"):
    src = Path("combined/tests", "cognitive_" + suite + "_runtime.c").read_text()
    src = src.replace("int main(int argc,char **argv)", probe + "\nint main(int argc,char **argv)", 1)
    target = {"prepared_turn_admission": "    sqlite3 *db=NULL;if(sqlite3_open_v2",
              "prepared_consolidation_lane": "    sqlite3 *db=NULL;if(sqlite3_open_v2",
              "prepared_workspace_delivery": '    if(!strcmp(argv[7],"proof")'}[suite]
    install = """
    OwnerSQLTrace source_trace={0},knowledge_trace={0};
    if(!getenv("R2_PREPARED_OWNER_SQL_TRACE") ||
        sqlite3_trace_v2(p.episodic,SQLITE_TRACE_STMT,trace_owner,&source_trace)!=SQLITE_OK ||
        sqlite3_trace_v2(p.knowledge,SQLITE_TRACE_STMT,trace_owner,&knowledge_trace)!=SQLITE_OK) return 2;
"""
    assert src.count(target) == 1
    src = src.replace(target, install + target, 1)
    mode = "mode" if suite != "prepared_workspace_delivery" else "argv[7]"
    write = f'    if(finish_trace(&p,"{suite}",{mode},&source_trace,&knowledge_trace)) return 2;\n'
    if suite == "prepared_workspace_delivery":
        target = "        if(r2_ci_prepared_connections_close(&p) || close(native) || status) return 2;"
        assert src.count(target) == 1
        src = src.replace(target, "    " + write + target, 1)
    target = "    printf("
    assert src.count(target) == 1
    src = src.replace(target, write + target, 1)
    Path("instrumented", "cognitive_" + suite + "_runtime.c").write_text(src)
