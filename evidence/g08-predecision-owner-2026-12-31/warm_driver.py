"""Tight component driver retaining the original owner call per unit."""
import sys
from pathlib import Path
src, out = map(Path, sys.argv[1:])
code = src.read_text().replace('#include <stdlib.h>', '#include <stdlib.h>\n#include <time.h>')
marker = '    R2CIExtendedOffer offer={0};'
assert code.count(marker) == 1
code = code.replace(marker, '''
    if (!strcmp(mode, "sequence")) {
        int offers = 0;
        for (unsigned unit = 1; unit <= 244; unit++) {
            struct timespec w0,w1,c0,c1;
            if (clock_gettime(CLOCK_MONOTONIC,&w0) || clock_gettime(CLOCK_THREAD_CPUTIME_ID,&c0)) return 2;
            R2CIExtendedOffer offer = {0};
            R2CIPreparedExtendedBuildStatus status =
                r2_ci_prepared_extended_build_step(&p,quota,thread,version,NULL,NULL,&offer);
            if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&c1) || clock_gettime(CLOCK_MONOTONIC,&w1)) return 2;
            long long wall=(long long)(w1.tv_sec-w0.tv_sec)*1000000000LL+w1.tv_nsec-w0.tv_nsec;
            long long cpu=(long long)(c1.tv_sec-c0.tv_sec)*1000000000LL+c1.tv_nsec-c0.tv_nsec;
            char mid[65],seal[65];
            r2_ci_extended_seal_text(offer.manifest,mid);
            r2_ci_extended_seal_text(offer.seal,seal);
            printf("%u:%d:%lld:%lld:%s:%s\\n",unit,status,wall,cpu,mid,seal);
            if (!r2_ci_prepared_aux_connections(&p)) return 2;
            if (status==R2_CI_PREPARED_EXT_BUILD_OFFER) {
                if (++offers==3) break;
            } else if (offers || (status!=R2_CI_PREPARED_EXT_BUILD_AUDIT &&
                                 status!=R2_CI_PREPARED_EXT_BUILD_STAGE)) return 2;
        }
        if (r2_ci_prepared_connections_close(&p) || close(dir) || offers!=3) return 2;
        return 0;
    }
''' + marker)
code = code.replace('strcmp(mode,"normal") && strcmp(mode,"yield")', 'strcmp(mode,"normal") && strcmp(mode,"yield") && strcmp(mode,"sequence")')
out.write_text(code)
