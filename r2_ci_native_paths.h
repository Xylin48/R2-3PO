#ifndef R2_CI_NATIVE_PATHS_H
#define R2_CI_NATIVE_PATHS_H
#include <stdio.h>
#include "r2_ci_store_paths.h"
#include "r2_native_provision.h"

/* Shared native pathname exclusion for both scheduler layouts. This does
 * not acquire or release the native directory lock. */
static inline int r2_ci_native_paths_exclude(int dir,const R2CIStorePath *checked,size_t count)
{
    struct stat native;
    if(!checked || !r2_ci_store_role_count_valid(count) || fstat(dir,&native) || !S_ISDIR(native.st_mode)) return -1;
    static const char *const markers[]={R2_NATIVE_INITIALIZED,R2_NATIVE_PROVISION_FRESH,R2_NATIVE_PROVISION_LEGACY,
        R2_NATIVE_PROVISION_RESERVED,R2_NATIVE_COGNITIVE_MARKER,R2_NATIVE_COGNITIVE_PENDING};
    static const char *const suffixes[]={"","-wal","-shm","-journal"};
    for(size_t i=0;i<count;i++) {
        if(!r2_ci_store_same_file(&native,&checked[i].parent)) continue;
        for(size_t a=0;a<R2_CI_SQLITE_PATHS;a++)
            for(size_t j=0;j<R2_NATIVE_STORE_COUNT+sizeof(markers)/sizeof(markers[0]);j++)
                for(size_t k=0;k<sizeof(suffixes)/sizeof(suffixes[0]);k++) {
                    const char *name=j<R2_NATIVE_STORE_COUNT?r2_native_store_names[j]:markers[j-R2_NATIVE_STORE_COUNT];
                    char reserved[96];int n=snprintf(reserved,sizeof(reserved),"%s%s",name,suffixes[k]);
                    if(n<0 || (size_t)n>=sizeof(reserved) || !strcmp(checked[i].name[a],reserved)) return -1;
                }
    }
    return 0;
}

#endif
