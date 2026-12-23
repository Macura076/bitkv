/* As poucas operações que mudam entre Windows e POSIX. Retornam 0 se ok. */
#ifndef BITKV_PLATFORM_H
#define BITKV_PLATFORM_H

#include <stdio.h>

int plat_truncate(FILE *f, long size);
int plat_sync(FILE *f);
int plat_replace(const char *from, const char *to); /* troca atômica */

#endif
