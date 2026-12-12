/* ctld's bypass/ceiling saved across restarts (ctldstore.h). */
#define _DEFAULT_SOURCE

#include "ctldstore.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h> /* renameat */
#include <string.h>
#include <unistd.h>

#include "limiter.h"
#include "storelog.h"

#ifndef __STDC_IEC_559__
#error "ctld_state stores IEEE 754 binary64"
#endif
_Static_assert(sizeof(double) == 8, "ctld_state stores an 8-byte double");
_Static_assert(CTLDSTORE_LEN == 24u, "ctld_state v1 is 24 B");

static const uint8_t magic[4] = { 'D', 'S', 'C', 'T' };

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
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

void ctldstore_encode(uint32_t bypass, double ceiling_dbfs,
                      uint8_t buf[CTLDSTORE_LEN]) {
    uint64_t u;

    memcpy(buf, magic, sizeof magic);
    put16(buf + 4, CTLDSTORE_V1);
    put16(buf + 6, 0);
    put32(buf + 8, bypass);
    memcpy(&u, &ceiling_dbfs, sizeof u);
    put64(buf + 12, u);
    put32(buf + CTLDSTORE_LEN - 4, storelog_crc32(buf, CTLDSTORE_LEN - 4));
}

int ctldstore_decode(const uint8_t *buf, size_t len, uint32_t *bypass,
                     double *ceiling_dbfs) {
    uint32_t b;
    double c;
    uint64_t u;

    if (!buf || !bypass || !ceiling_dbfs || len != CTLDSTORE_LEN)
        return -EINVAL;
    if (get32(buf + CTLDSTORE_LEN - 4) != storelog_crc32(buf, CTLDSTORE_LEN - 4))
        return -EINVAL;
    if (memcmp(buf, magic, sizeof magic) != 0 || get16(buf + 4) != CTLDSTORE_V1)
        return -EINVAL;
    b = get32(buf + 8);
    if (b > 1)
        return -EINVAL;
    u = get64(buf + 12);
    memcpy(&c, &u, sizeof c);
    if (!limiter_ceiling_valid(c))
        return -EINVAL;
    *bypass = b;
    *ceiling_dbfs = c;
    return 0;
}

int ctldstore_save(const char *dir, uint32_t bypass, double ceiling_dbfs) {
    uint8_t buf[CTLDSTORE_LEN];
    size_t done = 0;
    int dirfd, fd = -1, made_tmp = 0, ret;

    if (!dir)
        return -EINVAL;
    ctldstore_encode(bypass, ceiling_dbfs, buf);

    dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirfd < 0)
        return -errno;

    fd = openat(dirfd, CTLDSTORE_TMP, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW,
                0640);
    if (fd < 0) {
        ret = -errno;
        goto out;
    }
    made_tmp = 1;
    while (done < sizeof buf) {
        ssize_t w = write(fd, buf + done, sizeof buf - done);

        if (w < 0 && errno == EINTR)
            continue;
        if (w < 0) {
            ret = -errno;
            goto out;
        }
        if (w == 0) {
            ret = -EIO;
            goto out;
        }
        done += (size_t)w;
    }
    if (fdatasync(fd) != 0) {
        ret = -errno;
        goto out;
    }
    ret = close(fd);
    fd = -1;
    if (ret != 0) {
        ret = -errno;
        goto out;
    }
    if (renameat(dirfd, CTLDSTORE_TMP, dirfd, CTLDSTORE_NAME) != 0) {
        ret = -errno;
        goto out;
    }
    made_tmp = 0;
    if (fsync(dirfd) != 0) {
        ret = -errno;
        goto out;
    }
    ret = 0;

out:
    if (fd >= 0)
        (void)close(fd); /* already failing: ret holds the first error */
    if (made_tmp)
        (void)unlinkat(dirfd, CTLDSTORE_TMP, 0); /* best effort; harmless if left */
    if (close(dirfd) != 0 && ret == 0)
        ret = -errno;
    return ret;
}

int ctldstore_load(const char *dir, uint32_t *bypass, double *ceiling_dbfs) {
    uint8_t buf[CTLDSTORE_LEN + 1];
    uint32_t b;
    double c;
    size_t got = 0;
    int dirfd, fd = -1, ret;

    if (!dir || !bypass || !ceiling_dbfs)
        return -EINVAL;

    dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirfd < 0)
        return -errno;

    fd = openat(dirfd, CTLDSTORE_NAME, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        ret = -errno;
        goto out;
    }
    /* One byte past CTLDSTORE_LEN, so a longer file reads as a wrong size. */
    while (got < sizeof buf) {
        ssize_t r = read(fd, buf + got, sizeof buf - got);

        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            ret = -errno;
            goto out;
        }
        if (r == 0)
            break;
        got += (size_t)r;
    }
    ret = close(fd);
    fd = -1;
    if (ret != 0) {
        ret = -errno;
        goto out;
    }
    ret = ctldstore_decode(buf, got, &b, &c);

out:
    if (fd >= 0)
        (void)close(fd); /* already failing: ret holds the first error */
    if (close(dirfd) != 0 && ret == 0)
        ret = -errno;
    if (ret == 0) {
        *bypass = b;
        *ceiling_dbfs = c;
    }
    return ret;
}
