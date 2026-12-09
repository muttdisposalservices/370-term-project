/* EQ gains file (analysis/eqstore.c): encoding, every rejection, and the
 * atomic save/load on a real directory. Files go in a fresh mkdtemp
 * directory under $TMPDIR (or /tmp), removed before exit. */
#define _DEFAULT_SOURCE

#include "test.h"
#include "../analysis/eqsolve.h"
#include "../analysis/eqstore.h"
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

#define SENTINEL 99.0 /* outside the caps: a decode never produces it */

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

/* A shape inside the caps, with both caps and a negative zero. */
static void gains(double db[EQ_BANDS], double offset) {
    for (size_t b = 0; b < EQ_BANDS; b++)
        db[b] = fmax(EQS_CUT_MAX_DB, fmin(EQS_BOOST_MAX_DB, offset - 0.637 * (double)b));
    db[0] = EQS_BOOST_MAX_DB;
    db[1] = -0.0;
    db[EQ_BANDS - 1] = EQS_CUT_MAX_DB;
}

static void sentinel(double db[EQ_BANDS]) {
    for (size_t b = 0; b < EQ_BANDS; b++)
        db[b] = SENTINEL;
}

static int untouched(const double db[EQ_BANDS]) {
    for (size_t b = 0; b < EQ_BANDS; b++) {
        if (db[b] != SENTINEL)
            return 0;
    }
    return 1;
}

/* Recomputes the CRC so a field check, not the CRC, is what fails. */
static void reseal(uint8_t *buf) {
    uint32_t c = storelog_crc32(buf, EQSTORE_LEN - 4);
    for (int i = 0; i < 4; i++)
        buf[EQSTORE_LEN - 4 + i] = (uint8_t)(c >> (8 * i));
}

static void expect_reject(const uint8_t *buf, size_t len) {
    double db[EQ_BANDS];

    sentinel(db);
    TEST_EQ(eqstore_decode(buf, len, db), -EINVAL);
    TEST_CHECK(untouched(db));
}

static void test_layout(void) {
    double db[EQ_BANDS];
    uint8_t buf[EQSTORE_LEN];

    TEST_EQ(EQSTORE_LEN, 164u);
    gains(db, 1.0);
    eqstore_encode(db, buf);
    TEST_CHECK(memcmp(buf, "DSEQ", 4) == 0);
    TEST_EQ(buf[4], 1u);
    TEST_EQ(buf[5], 0u);
    TEST_EQ(buf[6], (uint8_t)EQ_BANDS);
    TEST_EQ(buf[7], 0u);
}

static void test_roundtrip(void) {
    double in[EQ_BANDS], out[EQ_BANDS];
    uint8_t buf[EQSTORE_LEN];

    gains(in, 2.5);
    eqstore_encode(in, buf);
    sentinel(out);
    TEST_EQ(eqstore_decode(buf, sizeof buf, out), 0);
    TEST_CHECK(memcmp(in, out, sizeof in) == 0); /* bit-exact, -0.0 included */
}

static void test_rejects(void) {
    double db[EQ_BANDS], bad[EQ_BANDS];
    uint8_t good[EQSTORE_LEN + 1], buf[EQSTORE_LEN + 1];
    const double out_of_range[] = { NAN, INFINITY, -INFINITY, EQS_CUT_MAX_DB - 0.01,
                                    EQS_BOOST_MAX_DB + 0.01 };

    gains(db, 0.0);
    eqstore_encode(db, good);
    good[EQSTORE_LEN] = 0;

    TEST_EQ(eqstore_decode(NULL, EQSTORE_LEN, db), -EINVAL);
    TEST_EQ(eqstore_decode(good, EQSTORE_LEN, NULL), -EINVAL);

    /* Length. */
    expect_reject(good, EQSTORE_LEN - 1);
    expect_reject(good, EQSTORE_LEN + 1);
    expect_reject(good, 0);

    /* Any flipped bit fails the CRC. */
    for (size_t i = 0; i < EQSTORE_LEN; i++) {
        memcpy(buf, good, sizeof buf);
        buf[i] ^= 0x01;
        expect_reject(buf, EQSTORE_LEN);
    }

    /* Header fields, under a valid CRC. */
    memcpy(buf, good, sizeof buf);
    buf[0] = 'X';
    reseal(buf);
    expect_reject(buf, EQSTORE_LEN);

    memcpy(buf, good, sizeof buf);
    buf[4] = 2;
    reseal(buf);
    expect_reject(buf, EQSTORE_LEN);

    memcpy(buf, good, sizeof buf);
    buf[6] = (uint8_t)(EQ_BANDS + 1);
    reseal(buf);
    expect_reject(buf, EQSTORE_LEN);

    /* Gains, each in the first, a middle and the last band. */
    for (size_t v = 0; v < sizeof out_of_range / sizeof out_of_range[0]; v++) {
        const size_t where[] = { 0, EQ_BANDS / 2, EQ_BANDS - 1 };
        for (size_t w = 0; w < 3; w++) {
            memcpy(bad, db, sizeof bad);
            bad[where[w]] = out_of_range[v];
            eqstore_encode(bad, buf);
            expect_reject(buf, EQSTORE_LEN);
        }
    }
}

static void test_file_roundtrip(void) {
    double a[EQ_BANDS], b[EQ_BANDS], out[EQ_BANDS];
    struct stat st;
    int fds = count_fds();

    gains(a, 3.0);
    gains(b, -4.0);

    TEST_EQ(eqstore_save(g_dir, a), 0);
    TEST_CHECK(!exists(EQSTORE_TMP));
    TEST_EQ(stat(path_of(EQSTORE_NAME), &st), 0);
    TEST_EQ((size_t)st.st_size, (size_t)EQSTORE_LEN);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), 0);
    TEST_CHECK(memcmp(a, out, sizeof a) == 0);

    /* A second save replaces the first. */
    TEST_EQ(eqstore_save(g_dir, b), 0);
    TEST_CHECK(!exists(EQSTORE_TMP));
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), 0);
    TEST_CHECK(memcmp(b, out, sizeof b) == 0);

    /* A stale .tmp from a crash is ignored by load and replaced by save. */
    write_file(EQSTORE_TMP, (const uint8_t *)"junk", 4);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), 0);
    TEST_CHECK(memcmp(b, out, sizeof b) == 0);
    TEST_EQ(eqstore_save(g_dir, a), 0);
    TEST_CHECK(!exists(EQSTORE_TMP));
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), 0);
    TEST_CHECK(memcmp(a, out, sizeof a) == 0);

    TEST_EQ(count_fds(), fds);
    TEST_EQ(unlink(path_of(EQSTORE_NAME)), 0);
}

static void test_file_errors(void) {
    double db[EQ_BANDS], out[EQ_BANDS];
    uint8_t buf[EQSTORE_LEN + 8];
    char missing[PATH_MAX + NAME_MAX + 2];
    int fds = count_fds();

    gains(db, 1.0);
    snprintf(missing, sizeof missing, "%s", path_of("no-such-dir"));

    TEST_EQ(eqstore_save(NULL, db), -EINVAL);
    TEST_EQ(eqstore_save(g_dir, NULL), -EINVAL);
    TEST_EQ(eqstore_load(NULL, out), -EINVAL);
    TEST_EQ(eqstore_load(g_dir, NULL), -EINVAL);

    /* Nothing saved yet. */
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), -ENOENT);
    TEST_CHECK(untouched(out));

    /* Missing directory. */
    TEST_EQ(eqstore_save(missing, db), -ENOENT);
    sentinel(out);
    TEST_EQ(eqstore_load(missing, out), -ENOENT);
    TEST_CHECK(untouched(out));

    /* Truncated, overlong and corrupt files. */
    eqstore_encode(db, buf);
    memset(buf + EQSTORE_LEN, 0, sizeof buf - EQSTORE_LEN);
    write_file(EQSTORE_NAME, buf, EQSTORE_LEN - 1);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), -EINVAL);
    TEST_CHECK(untouched(out));

    write_file(EQSTORE_NAME, buf, sizeof buf);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), -EINVAL);
    TEST_CHECK(untouched(out));

    write_file(EQSTORE_NAME, buf, 0);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), -EINVAL);
    TEST_CHECK(untouched(out));

    buf[20] ^= 0x80;
    write_file(EQSTORE_NAME, buf, EQSTORE_LEN);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), -EINVAL);
    TEST_CHECK(untouched(out));
    TEST_EQ(unlink(path_of(EQSTORE_NAME)), 0);

    /* A failed save leaves the old file as it was: here the .tmp path is a
     * directory, so it can't be opened for writing. */
    TEST_EQ(eqstore_save(g_dir, db), 0);
    TEST_EQ(mkdir(path_of(EQSTORE_TMP), 0700), 0);
    {
        double other[EQ_BANDS];
        gains(other, -6.0);
        TEST_EQ(eqstore_save(g_dir, other), -EISDIR);
    }
    TEST_EQ(rmdir(path_of(EQSTORE_TMP)), 0);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), 0);
    TEST_CHECK(memcmp(db, out, sizeof db) == 0);

    /* Neither path follows a symlink. */
    TEST_EQ(symlink(EQSTORE_NAME, path_of(EQSTORE_TMP)), 0);
    TEST_EQ(eqstore_save(g_dir, db), -ELOOP);
    TEST_EQ(unlink(path_of(EQSTORE_TMP)), 0);
    {
        char from[PATH_MAX + NAME_MAX + 2]; /* path_of's buffer is shared */
        snprintf(from, sizeof from, "%s", path_of(EQSTORE_NAME));
        TEST_EQ(rename(from, path_of("real")), 0);
    }
    TEST_EQ(symlink("real", path_of(EQSTORE_NAME)), 0);
    sentinel(out);
    TEST_EQ(eqstore_load(g_dir, out), -ELOOP);
    TEST_CHECK(untouched(out));
    TEST_EQ(unlink(path_of(EQSTORE_NAME)), 0);
    TEST_EQ(unlink(path_of("real")), 0);

    TEST_EQ(count_fds(), fds);
}

int main(void) {
    const char *tmp = getenv("TMPDIR");

    snprintf(g_dir, sizeof g_dir, "%s/eqstore-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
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
