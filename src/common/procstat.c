#define _DEFAULT_SOURCE

#include "procstat.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int procstat_rss_kb(uint64_t *kb) {
    char buf[128], *p, *end;
    unsigned long long pages;
    ssize_t n;
    long page;
    int fd, r = 0;

    if (!kb)
        return -EINVAL;
    page = sysconf(_SC_PAGESIZE);
    if (page <= 0)
        return -EINVAL;

    fd = open("/proc/self/statm", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -errno;
    do {
        n = read(fd, buf, sizeof buf - 1);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        r = -errno;
        goto out;
    }
    buf[n] = '\0';

    /* "size resident shared text lib data dt", in pages */
    errno = 0;
    (void)strtoull(buf, &p, 10);
    if (p == buf || errno) {
        r = -EPROTO;
        goto out;
    }
    pages = strtoull(p, &end, 10);
    if (end == p || errno) {
        r = -EPROTO;
        goto out;
    }
    *kb = (uint64_t)pages * (uint64_t)page / 1024u;

out:
    if (close(fd) != 0 && r == 0)
        r = -errno;
    return r;
}

int procstat_fds(unsigned *n) {
    struct dirent *e;
    unsigned count = 0;
    DIR *d;
    int r = 0;

    if (!n)
        return -EINVAL;
    d = opendir("/proc/self/fd");
    if (!d)
        return -errno;
    for (;;) {
        errno = 0;
        e = readdir(d);
        if (!e) {
            if (errno)
                r = -errno;
            break;
        }
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
            count++;
    }
    if (r == 0)
        *n = count > 0 ? count - 1 : 0; /* the directory's own fd */

    if (closedir(d) != 0 && r == 0)
        r = -errno;
    return r;
}

void procstat_fmt(char *buf, size_t size, int *rss_err, int *fds_err) {
    char rss[24] = "unknown", fds[16] = "unknown";
    uint64_t kb;
    unsigned n;
    int r;

    r = procstat_rss_kb(&kb);
    if (r == 0)
        snprintf(rss, sizeof rss, "%llu", (unsigned long long)kb);
    if (rss_err)
        *rss_err = r;
    r = procstat_fds(&n);
    if (r == 0)
        snprintf(fds, sizeof fds, "%u", n);
    if (fds_err)
        *fds_err = r;
    if (buf && size > 0)
        snprintf(buf, size, "rss_kb=%s fds=%s", rss, fds);
}
