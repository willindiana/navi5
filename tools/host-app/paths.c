/* Navi5 host app — console paths onto the Mac, so the app's sources keep theirs.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A dylib of dyld interposers:
 *   /download0/...            the profile folder (NAVI5_HOST_PROFILE)
 *   /mnt/usb0/...  /data/...  below it too; nothing is written outside it
 *   /preinst/common/font/...  a macOS font with CJK and Thai (other metrics!)
 * It also hides the Mac's network addresses unless NAVI5_HOST_LAN=1: with them the
 * login screen opens the phone sign-in listener on the LAN.
 */
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

#define INTERPOSE(mine, theirs) \
    __attribute__((used, section("__DATA,__interpose"))) static const struct { const void *a, *b; } \
    interpose_##theirs = {(const void *)mine, (const void *)theirs}

static const char *map(const char *path, char *out, size_t size)
{
    static const char *const roots[] = {"/download0/", "/mnt/usb0/", "/data/"};
    const char *profile = getenv("NAVI5_HOST_PROFILE");
    if (!path || path[0] != '/' || !profile) return path;
    if (strncmp(path, "/preinst/common/font/", 21) == 0) return "/System/Library/Fonts/Supplemental/Arial Unicode.ttf";
    for (size_t i = 0; i < sizeof roots / sizeof roots[0]; ++i)
        if (strncmp(path, roots[i], strlen(roots[i])) == 0) {
            if ((size_t)snprintf(out, size, "%s%s", profile, path) >= size) return "";
            return out;
        }
    return path;
}
#define MAPPED(path) char buffer[1024]; path = map(path, buffer, sizeof buffer)

static int host_open(const char *path, int flags, ...)
{
    int mode = 0;
    if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
    MAPPED(path);
    return open(path, flags, mode);
}
static FILE *host_fopen(const char *path, const char *mode) { MAPPED(path); return fopen(path, mode); }
static int host_stat(const char *path, struct stat *st) { MAPPED(path); return stat(path, st); }
static int host_lstat(const char *path, struct stat *st) { MAPPED(path); return lstat(path, st); }
static int host_mkdir(const char *path, mode_t mode) { MAPPED(path); return mkdir(path, mode); }
static int host_unlink(const char *path) { MAPPED(path); return unlink(path); }
static int host_remove(const char *path) { MAPPED(path); return remove(path); }
static DIR *host_opendir(const char *path) { MAPPED(path); return opendir(path); }
static int host_rename(const char *from, const char *to)
{
    char a[1024], b[1024];
    return rename(map(from, a, sizeof a), map(to, b, sizeof b));
}
static int host_getifaddrs(struct ifaddrs **out)
{
    const char *lan = getenv("NAVI5_HOST_LAN");
    if (lan && strcmp(lan, "1") == 0) return getifaddrs(out);
    *out = NULL;
    errno = ENETDOWN;
    return -1;
}
INTERPOSE(host_open, open);
INTERPOSE(host_fopen, fopen);
INTERPOSE(host_stat, stat);
INTERPOSE(host_lstat, lstat);
INTERPOSE(host_mkdir, mkdir);
INTERPOSE(host_unlink, unlink);
INTERPOSE(host_remove, remove);
INTERPOSE(host_opendir, opendir);
INTERPOSE(host_rename, rename);
INTERPOSE(host_getifaddrs, getifaddrs);
