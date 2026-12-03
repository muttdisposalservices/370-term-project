#define _DEFAULT_SOURCE

#include "storelog.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(sizeof(off_t) == 8, "storelog needs a 64-bit off_t");

/* ".corrupt-<u64>-<n>" at its longest. */
#define QUARANTINE_SUFFIX_MAX (sizeof ".corrupt-18446744073709551615-99" - 1)
#define QUARANTINE_TRIES      16u

static const struct storelog_io real_io = { pwrite, fdatasync, ftruncate };

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get32(const uint8_t *p) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
        v |= (uint32_t)p[i] << (8 * i);
    return v;
}

static uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
        v |= (uint64_t)p[i] << (8 * i);
    return v;
}

/* Reflected CRC-32/IEEE, bitwise: ~1 KB/s of records needs no table. c is
 * the running register, pre-inverted by the caller. */
static uint32_t crc_step(uint32_t c, const uint8_t *p, size_t n) {
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return c;
}

uint32_t storelog_crc32(const void *p, size_t n) {
    return ~crc_step(~0u, p, n);
}

/* Reads up to n bytes at off, stopping early only at EOF. Returns the count
 * read or -errno. */
static ssize_t read_full(int fd, void *buf, size_t n, off_t off) {
    size_t got = 0;

    while (got < n) {
        ssize_t r = pread(fd, (uint8_t *)buf + got, n - got, off + (off_t)got);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -errno;
        }
        if (r == 0)
            break;
        got += (size_t)r;
    }
    return (ssize_t)got;
}

int storelog_next(int fd, off_t *off, void *payload, uint32_t *len, uint64_t *seq) {
    uint8_t hdr[STORELOG_HDR];
    uint8_t body[STORELOG_MAX_PAYLOAD + 4];
    ssize_t r;
    uint32_t n;

    if (fd < 0 || !off || *off < 0)
        return -EINVAL;

    r = read_full(fd, hdr, sizeof hdr, *off);
    if (r < 0)
        return (int)r;
    if (r == 0)
        return 0;
    if ((size_t)r < sizeof hdr)
        return -EBADMSG;

    n = get32(hdr + 4);
    if (get32(hdr) != STORELOG_MAGIC || n == 0 || n > STORELOG_MAX_PAYLOAD)
        return -EBADMSG;

    r = read_full(fd, body, (size_t)n + 4, *off + (off_t)STORELOG_HDR);
    if (r < 0)
        return (int)r;
    if ((size_t)r < (size_t)n + 4)
        return -EBADMSG;
    if (~crc_step(crc_step(~0u, hdr, sizeof hdr), body, n) != get32(body + n))
        return -EBADMSG;

    if (payload)
        memcpy(payload, body, n);
    if (len)
        *len = n;
    if (seq)
        *seq = get64(hdr + 8);
    *off += (off_t)(STORELOG_HDR + n + 4);
    return 1;
}

/* Finds the end of the valid prefix: the first record that is unreadable or
 * breaks seq continuity. */
static int scan(int fd, off_t *bad, uint64_t *next_seq, uint64_t *records) {
    off_t off = 0;
    uint64_t seq, prev = 0;
    int have = 0;

    for (;;) {
        off_t at = off;
        int r = storelog_next(fd, &off, NULL, NULL, &seq);
        if (r == 0)
            break;
        if (r == -EBADMSG || (r == 1 && have && seq != prev + 1)) {
            off = at;
            break;
        }
        if (r < 0)
            return r;
        prev = seq;
        have = 1;
        (*records)++;
    }
    *bad = off;
    *next_seq = have ? prev + 1 : 0;
    return 0;
}

/* Opens dirfd/name as l->fd and takes the writer lock. */
static int open_locked(struct storelog *l, const char *name) {
    struct stat st;
    int fd, ret;

    fd = openat(l->dirfd, name, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0640);
    if (fd < 0)
        return -errno;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0 || fstat(fd, &st) != 0) {
        ret = -errno;
        goto fail;
    }
    if (!S_ISREG(st.st_mode)) {
        ret = -EINVAL;
        goto fail;
    }
    l->fd = fd;
    return 0;

fail:
    (void)close(fd);
    return ret;
}

/* Moves the corrupt file aside intact (link, then unlink: never replaces an
 * earlier quarantine) and opens a fresh file under name. A crash part-way
 * leaves both names on the same inode, which the next open quarantines again
 * under the next suffix: duplicated, never lost. */
static int quarantine(struct storelog *l, const char *name) {
    char q[NAME_MAX + 1];
    unsigned n;
    int ret;

    for (n = 0; n < QUARANTINE_TRIES; n++) {
        int w = snprintf(q, sizeof q, "%s.corrupt-%llu-%u", name,
                         (unsigned long long)l->next_seq, n);
        if (w < 0 || (size_t)w >= sizeof q)
            return -ENAMETOOLONG;
        if (linkat(l->dirfd, name, l->dirfd, q, 0) == 0)
            break;
        if (errno != EEXIST)
            return -errno;
    }
    if (n == QUARANTINE_TRIES)
        return -EEXIST;

    if (unlinkat(l->dirfd, name, 0) != 0)
        return -errno;
    ret = close(l->fd) != 0 ? -errno : 0;
    l->fd = -1;
    if (ret != 0)
        return ret;
    return open_locked(l, name);
}

int storelog_open(struct storelog *l, const char *dir, const char *name,
                  const struct storelog_io *io, struct storelog_recovery *rec) {
    struct storelog_recovery found = {0};
    struct stat st;
    off_t bad;
    int ret;

    if (!l || !dir || !name || !*name || strchr(name, '/'))
        return -EINVAL;
    if (strlen(name) > NAME_MAX - QUARANTINE_SUFFIX_MAX)
        return -ENAMETOOLONG;

    memset(l, 0, sizeof *l);
    l->fd = -1;
    l->io = io ? io : &real_io;

    l->dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (l->dirfd < 0)
        return -errno;
    ret = open_locked(l, name);
    if (ret != 0)
        goto fail;
    if (fstat(l->fd, &st) != 0) {
        ret = -errno;
        goto fail;
    }
    ret = scan(l->fd, &bad, &l->next_seq, &found.records);
    if (ret != 0)
        goto fail;

    if (bad < st.st_size) {
        if (st.st_size - bad <= (off_t)STORELOG_MAX_REC) {
            /* Torn tail: at most the one record in flight at a crash. */
            if (l->io->ftruncate(l->fd, bad) != 0 || l->io->fdatasync(l->fd) != 0) {
                ret = -errno;
                goto fail;
            }
            found.truncated = st.st_size - bad;
        } else {
            ret = quarantine(l, name);
            if (ret != 0)
                goto fail;
            found.quarantined = 1;
            bad = 0;
        }
    }

    /* Makes a newly created or replaced file's directory entry durable. */
    if (fsync(l->dirfd) != 0) {
        ret = -errno;
        goto fail;
    }

    l->good_end = bad;
    l->is_open = 1;
    if (rec)
        *rec = found;
    return 0;

fail:
    if (l->fd >= 0)
        (void)close(l->fd);
    (void)close(l->dirfd);
    l->fd = l->dirfd = -1;
    return ret;
}

int storelog_append(struct storelog *l, const void *payload, uint32_t len) {
    size_t n, done = 0;
    int ret;

    if (!l || !l->is_open || !payload || len == 0 || len > STORELOG_MAX_PAYLOAD)
        return -EINVAL;
    if (l->failed)
        return -EIO;

    n = STORELOG_HDR + (size_t)len + 4;
    put32(l->buf, STORELOG_MAGIC);
    put32(l->buf + 4, len);
    put64(l->buf + 8, l->next_seq);
    memcpy(l->buf + STORELOG_HDR, payload, len);
    put32(l->buf + STORELOG_HDR + len, storelog_crc32(l->buf, STORELOG_HDR + len));

    while (done < n) {
        ssize_t w = l->io->pwrite(l->fd, l->buf + done, n - done,
                                  l->good_end + (off_t)done);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            ret = -errno;
            goto undo;
        }
        if (w == 0) {
            ret = -EIO;
            goto undo;
        }
        done += (size_t)w;
    }
    if (l->io->fdatasync(l->fd) != 0) {
        ret = -errno;
        goto undo;
    }
    l->good_end += (off_t)n;
    l->next_seq++;
    return 0;

undo:
    /* Keep the file ending on a record boundary, so the next append can't
     * bury a partial record mid-file. */
    if (l->io->ftruncate(l->fd, l->good_end) != 0) {
        ret = -errno;
        l->failed = 1;
    }
    return ret;
}

int storelog_close(struct storelog *l) {
    int ret = 0;

    if (!l || !l->is_open)
        return 0;
    if (close(l->fd) != 0)
        ret = -errno;
    if (close(l->dirfd) != 0 && ret == 0)
        ret = -errno;
    l->fd = l->dirfd = -1;
    l->is_open = 0;
    l->failed = 0;
    return ret;
}
