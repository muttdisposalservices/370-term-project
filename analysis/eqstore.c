/* EQ band gains saved across analyzerd restarts (eqstore.h). */
#define _DEFAULT_SOURCE

#include "eqstore.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h> /* renameat */
#include <string.h>
#include <unistd.h>

#include "eqsolve.h"
#include "storelog.h"

#ifndef __STDC_IEC_559__
#error "eq_gains stores IEEE 754 binary64"
#endif
_Static_assert(sizeof(double) == 8, "eq_gains stores 8-byte doubles");
_Static_assert(EQSTORE_LEN == 164u, "eq_gains v1 is 164 B");

static const uint8_t magic[4] = { 'D', 'S', 'E', 'Q' };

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

void eqstore_encode(const double db[EQ_BANDS], uint8_t buf[EQSTORE_LEN]) {
    memcpy(buf, magic, sizeof magic);
    put16(buf + 4, EQSTORE_V1);
    put16(buf + 6, EQ_BANDS);
    for (size_t b = 0; b < EQ_BANDS; b++) {
        uint64_t u;

        memcpy(&u, &db[b], sizeof u);
        put64(buf + 8 + 8 * b, u);
    }
    put32(buf + EQSTORE_LEN - 4, storelog_crc32(buf, EQSTORE_LEN - 4));
}

int eqstore_decode(const uint8_t *buf, size_t len, double db[EQ_BANDS]) {
    double tmp[EQ_BANDS];

    if (!buf || !db || len != EQSTORE_LEN)
        return -EINVAL;
    if (get32(buf + EQSTORE_LEN - 4) != storelog_crc32(buf, EQSTORE_LEN - 4))
        return -EINVAL;
    if (memcmp(buf, magic, sizeof magic) != 0 || get16(buf + 4) != EQSTORE_V1 ||
        get16(buf + 6) != EQ_BANDS)
        return -EINVAL;
    for (size_t b = 0; b < EQ_BANDS; b++) {
        uint64_t u = get64(buf + 8 + 8 * b);

        memcpy(&tmp[b], &u, sizeof u);
        if (!isfinite(tmp[b]) || tmp[b] < EQS_CUT_MAX_DB || tmp[b] > EQS_BOOST_MAX_DB)
            return -EINVAL;
    }
    memcpy(db, tmp, sizeof tmp);
    return 0;
}

int eqstore_save(const char *dir, const double db[EQ_BANDS]) {
    uint8_t buf[EQSTORE_LEN];
    size_t done = 0;
    int dirfd, fd = -1, made_tmp = 0, ret;

    if (!dir || !db)
        return -EINVAL;
    eqstore_encode(db, buf);

    dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirfd < 0)
        return -errno;

    fd = openat(dirfd, EQSTORE_TMP, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW,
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
    if (renameat(dirfd, EQSTORE_TMP, dirfd, EQSTORE_NAME) != 0) {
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
        (void)unlinkat(dirfd, EQSTORE_TMP, 0); /* best effort; harmless if left */
    if (close(dirfd) != 0 && ret == 0)
        ret = -errno;
    return ret;
}

int eqstore_load(const char *dir, double db[EQ_BANDS]) {
    uint8_t buf[EQSTORE_LEN + 1];
    double tmp[EQ_BANDS];
    size_t got = 0;
    int dirfd, fd = -1, ret;

    if (!dir || !db)
        return -EINVAL;

    dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirfd < 0)
        return -errno;

    fd = openat(dirfd, EQSTORE_NAME, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        ret = -errno;
        goto out;
    }
    /* One byte past EQSTORE_LEN, so a longer file reads as a wrong size. */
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
    ret = eqstore_decode(buf, got, tmp);

out:
    if (fd >= 0)
        (void)close(fd); /* already failing: ret holds the first error */
    if (close(dirfd) != 0 && ret == 0)
        ret = -errno;
    if (ret == 0)
        memcpy(db, tmp, sizeof tmp);
    return ret;
}
