#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "platform.h"

#ifdef _WIN32
#include <io.h>
#include <windows.h>

int plat_truncate(FILE *f, long size) { return _chsize(_fileno(f), size); }
int plat_sync(FILE *f)                { return _commit(_fileno(f)); }

int plat_replace(const char *from, const char *to)
{
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING |
                                 MOVEFILE_WRITE_THROUGH) ? 0 : -1;
}
#else
#include <unistd.h>

int plat_truncate(FILE *f, long size) { return ftruncate(fileno(f), size); }
int plat_sync(FILE *f)                { return fsync(fileno(f)); }
int plat_replace(const char *from, const char *to) { return rename(from, to); }
#endif
