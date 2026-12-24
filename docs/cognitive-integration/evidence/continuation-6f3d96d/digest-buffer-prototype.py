from pathlib import Path
import shutil,hashlib
r=Path(__file__).resolve().parent; dest=r/'digest-buffer-src';assert not dest.exists();shutil.copytree(r/'exact',dest)
p=dest/'r2_ci_prepared_role.h';s=p.read_text()
# Preserve the original two scans, exact field encoding, type guards and ordering.
# Only coalesce adjacent digest updates; no cached fields or cross-call state.
start=s.index('static inline int r2_ci_prepared_hash_query(')
extra='''typedef struct {EVP_MD_CTX *ctx;size_t used;unsigned char bytes[4096];} R2CIPrivateDigestBuffer;
static inline int r2_ci_private_digest_flush(R2CIPrivateDigestBuffer *b)
{
    if(b->used && EVP_DigestUpdate(b->ctx,b->bytes,b->used)!=1) return 0;
    b->used=0;return 1;
}
static inline int r2_ci_private_digest_append(R2CIPrivateDigestBuffer *b,const void *data,size_t n)
{
    if(n>sizeof(b->bytes)-b->used && !r2_ci_private_digest_flush(b)) return 0;
    if(n>=sizeof(b->bytes)) return EVP_DigestUpdate(b->ctx,data,n)==1;
    if(n) memcpy(b->bytes+b->used,data,n);
    b->used+=n;return 1;
}
static inline int r2_ci_private_digest_text(R2CIPrivateDigestBuffer *b,sqlite3_stmt *st,int col)
{
    if(sqlite3_column_type(st,col)!=SQLITE_TEXT) return 0;
    const unsigned char *p=sqlite3_column_text(st,col);
    int n=sqlite3_column_bytes(st,col);
    if(!p || n<0) return 0;
    unsigned char length[8]={0};uint64_t v=(uint64_t)n;
    for(int j=7;j>=0;j--) {length[j]=(unsigned char)v;v>>=8;}
    return r2_ci_private_digest_append(b,length,sizeof(length)) && r2_ci_private_digest_append(b,p,(size_t)n);
}
'''
s=s[:start]+extra+s[start:]
for name in ['r2_ci_prepared_hash_query','r2_ci_prepared_hash_physical']:
 a=s.index('static inline int '+name+'(');b=s.index('\n}\n',a)+3;old=s[a:b];new=old.replace('    sqlite3_stmt *st=NULL;', '    R2CIPrivateDigestBuffer buffer={.ctx=ctx};\n    sqlite3_stmt *st=NULL;',1).replace('r2_ci_prepared_hash_text(ctx,st,i)','r2_ci_private_digest_text(&buffer,st,i)')
 # Flush only after complete original validation, not when malformed or missing guards.
 assert 'rc==SQLITE_DONE' in new
 if name.endswith('physical'):
  new=new.replace('(role!=R2_CI_PREPARED_KNOWLEDGE || seen==0x1ffu);','(role!=R2_CI_PREPARED_KNOWLEDGE || seen==0x1ffu) && r2_ci_private_digest_flush(&buffer);')
 else:new=new.replace('rc==SQLITE_DONE;','rc==SQLITE_DONE && r2_ci_private_digest_flush(&buffer);')
 assert new!=old;s=s[:a]+new+s[b:]
p.write_text(s)
print('role header',hashlib.sha256(p.read_bytes()).hexdigest())
