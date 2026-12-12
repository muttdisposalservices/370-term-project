/* ctld's bypass/ceiling file (src/ctl/ctldstore.c): encoding, every
 * rejection, and the atomic save/load on a real directory. Files go in a
 * fresh mkdtemp directory under $TMPDIR (or /tmp), removed before exit. */
#define _DEFAULT_SOURCE

#include "test.h"
#include "../src/ctl/ctldstore.h"
#include "limiter.h"
#include "storelog.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SENTINEL_B 99u    /* out of range: a decode never produces it */
#define SENTINEL_C 99.0

static char g_dir[PATH_MAX];

static const char *path_of(const char *name) {
    static char p[PATH_MAX + NAME_MAX + 2];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    return p;
}

static int count_fds(void) {
    DIR *d = opendir("/proc/self/fd");
    int n = 0;

    TEST_CHECK(d != NULL);
    if (!d)
        return -1;
    while (readdir(d))
        n++;
    TEST_EQ(closedir(d), 0);
    return n;
}

static int exists(const char *name) {
    struct stat st;
    return lstat(path_of(name), &st) == 0;
}

static void write_file(const char *name, const uint8_t *buf, size_t n) {
    int fd = open(path_of(name), O_WRONLY | O_CREAT | O_TRUNC, 0640);
    size_t done = 0;

    TEST_CHECK(fd >= 0);
    if (fd < 0)
        return;
    while (done < n) {
        ssize_t w = write(fd, buf + done, n - done);
        TEST_CHECK(w > 0);
        if (w <= 0)
            break;
        done += (size_t)w;
    }
    TEST_EQ(close(fd), 0);
}

static void reseal(uint8_t *buf) {
    uint32_t c = storelog_crc32(buf, CTLDSTORE_LEN - 4);
    for (int i = 0; i < 4; i++)
        buf[CTLDSTORE_LEN - 4 + i] = (uint8_t)(c >> (8 * i));
}

static void expect_reject(const uint8_t *buf, size_t len) {
    uint32_t b = SENTINEL_B;
    double c = SENTINEL_C;

    TEST_EQ(ctldstore_decode(buf, len, &b, &c), -EINVAL);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);
}

static void test_layout(void) {
    uint8_t buf[CTLDSTORE_LEN];

    TEST_EQ(CTLDSTORE_LEN, 24u);
    ctldstore_encode(1, -3.5, buf);
    TEST_CHECK(memcmp(buf, "DSCT", 4) == 0);
    TEST_EQ(buf[4], 1u);
    TEST_EQ(buf[5], 0u);
    TEST_EQ(buf[6], 0u);
    TEST_EQ(buf[7], 0u);
}

static void test_roundtrip(void) {
    uint8_t buf[CTLDSTORE_LEN];
    uint32_t b = SENTINEL_B;
    double c = SENTINEL_C;

    ctldstore_encode(0, LIMITER_DEFAULT_CEILING_DBFS, buf);
    TEST_EQ(ctldstore_decode(buf, sizeof buf, &b, &c), 0);
    TEST_EQ(b, 0u);
    TEST_EQ(c, LIMITER_DEFAULT_CEILING_DBFS);

    ctldstore_encode(1, -0.5, buf);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_decode(buf, sizeof buf, &b, &c), 0);
    TEST_EQ(b, 1u);
    TEST_EQ(c, -0.5);
}

static void test_rejects(void) {
    uint8_t good[CTLDSTORE_LEN + 1], buf[CTLDSTORE_LEN + 1];
    uint32_t b;
    double c;

    ctldstore_encode(0, -6.0, good);
    good[CTLDSTORE_LEN] = 0;

    TEST_EQ(ctldstore_decode(NULL, CTLDSTORE_LEN, &b, &c), -EINVAL);
    TEST_EQ(ctldstore_decode(good, CTLDSTORE_LEN, NULL, &c), -EINVAL);
    TEST_EQ(ctldstore_decode(good, CTLDSTORE_LEN, &b, NULL), -EINVAL);

    /* Length. */
    expect_reject(good, CTLDSTORE_LEN - 1);
    expect_reject(good, CTLDSTORE_LEN + 1);
    expect_reject(good, 0);

    /* Any flipped bit fails the CRC. */
    for (size_t i = 0; i < CTLDSTORE_LEN; i++) {
        memcpy(buf, good, sizeof buf);
        buf[i] ^= 0x01;
        expect_reject(buf, CTLDSTORE_LEN);
    }

    /* Header fields, under a valid CRC. */
    memcpy(buf, good, sizeof buf);
    buf[0] = 'X';
    reseal(buf);
    expect_reject(buf, CTLDSTORE_LEN);

    memcpy(buf, good, sizeof buf);
    buf[4] = 2;
    reseal(buf);
    expect_reject(buf, CTLDSTORE_LEN);

    /* bypass out of {0,1}. */
    memcpy(buf, good, sizeof buf);
    buf[8] = 2;
    reseal(buf);
    expect_reject(buf, CTLDSTORE_LEN);

    /* ceiling_dbfs invalid (non-finite or > 0). */
    {
        const double bad_ceil[] = { NAN, INFINITY, -INFINITY, 0.01, 1.0 };
        for (size_t i = 0; i < sizeof bad_ceil / sizeof bad_ceil[0]; i++) {
            uint64_t u;
            ctldstore_encode(0, 0.0, buf);
            memcpy(&u, &bad_ceil[i], sizeof u);
            for (int k = 0; k < 8; k++)
                buf[12 + k] = (uint8_t)(u >> (8 * k));
            reseal(buf);
            expect_reject(buf, CTLDSTORE_LEN);
        }
    }
}

static void test_file_roundtrip(void) {
    uint32_t b = SENTINEL_B;
    double c = SENTINEL_C;
    struct stat st;
    int fds = count_fds();

    TEST_EQ(ctldstore_save(g_dir, 1, -6.0), 0);
    TEST_CHECK(!exists(CTLDSTORE_TMP));
    TEST_EQ(stat(path_of(CTLDSTORE_NAME), &st), 0);
    TEST_EQ((size_t)st.st_size, (size_t)CTLDSTORE_LEN);
    TEST_EQ(ctldstore_load(g_dir, &b, &c), 0);
    TEST_EQ(b, 1u);
    TEST_EQ(c, -6.0);

    /* A second save replaces the first. */
    TEST_EQ(ctldstore_save(g_dir, 0, -12.0), 0);
    TEST_CHECK(!exists(CTLDSTORE_TMP));
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), 0);
    TEST_EQ(b, 0u);
    TEST_EQ(c, -12.0);

    /* A stale .tmp from a crash is ignored by load and replaced by save. */
    write_file(CTLDSTORE_TMP, (const uint8_t *)"junk", 4);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), 0);
    TEST_EQ(b, 0u);
    TEST_EQ(c, -12.0);
    TEST_EQ(ctldstore_save(g_dir, 1, -3.0), 0);
    TEST_CHECK(!exists(CTLDSTORE_TMP));
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), 0);
    TEST_EQ(b, 1u);
    TEST_EQ(c, -3.0);

    TEST_EQ(count_fds(), fds);
    TEST_EQ(unlink(path_of(CTLDSTORE_NAME)), 0);
}

static void test_file_errors(void) {
    uint32_t b;
    double c;
    uint8_t buf[CTLDSTORE_LEN + 8];
    char missing[PATH_MAX + NAME_MAX + 2];
    int fds = count_fds();

    snprintf(missing, sizeof missing, "%s", path_of("no-such-dir"));

    TEST_EQ(ctldstore_save(NULL, 0, -6.0), -EINVAL);
    TEST_EQ(ctldstore_load(NULL, &b, &c), -EINVAL);
    TEST_EQ(ctldstore_load(g_dir, NULL, &c), -EINVAL);
    TEST_EQ(ctldstore_load(g_dir, &b, NULL), -EINVAL);

    /* Nothing saved yet. */
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), -ENOENT);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);

    /* Missing directory. */
    TEST_EQ(ctldstore_save(missing, 0, -6.0), -ENOENT);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(missing, &b, &c), -ENOENT);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);

    /* Truncated, overlong and corrupt files. */
    ctldstore_encode(0, -6.0, buf);
    memset(buf + CTLDSTORE_LEN, 0, sizeof buf - CTLDSTORE_LEN);
    write_file(CTLDSTORE_NAME, buf, CTLDSTORE_LEN - 1);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), -EINVAL);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);

    write_file(CTLDSTORE_NAME, buf, sizeof buf);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), -EINVAL);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);

    write_file(CTLDSTORE_NAME, buf, 0);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), -EINVAL);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);

    buf[20] ^= 0x80;
    write_file(CTLDSTORE_NAME, buf, CTLDSTORE_LEN);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), -EINVAL);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);
    TEST_EQ(unlink(path_of(CTLDSTORE_NAME)), 0);

    /* A failed save leaves the old file as it was: here the .tmp path is a
     * directory, so it can't be opened for writing. */
    TEST_EQ(ctldstore_save(g_dir, 0, -6.0), 0);
    TEST_EQ(mkdir(path_of(CTLDSTORE_TMP), 0700), 0);
    TEST_EQ(ctldstore_save(g_dir, 1, -3.0), -EISDIR);
    TEST_EQ(rmdir(path_of(CTLDSTORE_TMP)), 0);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), 0);
    TEST_EQ(b, 0u);
    TEST_EQ(c, -6.0);

    /* Neither path follows a symlink. */
    TEST_EQ(symlink(CTLDSTORE_NAME, path_of(CTLDSTORE_TMP)), 0);
    TEST_EQ(ctldstore_save(g_dir, 0, -6.0), -ELOOP);
    TEST_EQ(unlink(path_of(CTLDSTORE_TMP)), 0);
    {
        char from[PATH_MAX + NAME_MAX + 2]; /* path_of's buffer is shared */
        snprintf(from, sizeof from, "%s", path_of(CTLDSTORE_NAME));
        TEST_EQ(rename(from, path_of("real")), 0);
    }
    TEST_EQ(symlink("real", path_of(CTLDSTORE_NAME)), 0);
    b = SENTINEL_B;
    c = SENTINEL_C;
    TEST_EQ(ctldstore_load(g_dir, &b, &c), -ELOOP);
    TEST_EQ(b, SENTINEL_B);
    TEST_EQ(c, SENTINEL_C);
    TEST_EQ(unlink(path_of(CTLDSTORE_NAME)), 0);
    TEST_EQ(unlink(path_of("real")), 0);

    TEST_EQ(count_fds(), fds);
}

int main(void) {
    const char *tmp = getenv("TMPDIR");

    snprintf(g_dir, sizeof g_dir, "%s/ctldstore-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(g_dir)) {
        perror("mkdtemp");
        return 1;
    }

    test_layout();
    test_roundtrip();
    test_rejects();
    test_file_roundtrip();
    test_file_errors();

    if (rmdir(g_dir) != 0) {
        perror("rmdir");
        TEST_CHECK(0);
    }
    return test_failures();
}
