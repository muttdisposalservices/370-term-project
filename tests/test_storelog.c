/* Crash-consistent record log (src/common/storelog.c, ARCHIVE.md/plan.md Mechanism D). Uses real
 * files in a fresh mkdtemp directory under $TMPDIR (or /tmp), removed before
 * exit. Writer faults that a real filesystem won't produce on demand go
 * through storelog_io. */
#define _DEFAULT_SOURCE

#include "test.h"
#include "storelog.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG "levels.dlog"

static char g_dir[PATH_MAX];
static uint8_t g_img[64 * 1024];

/* --- helpers --- */

static const char *path_of(const char *name) {
    static char p[PATH_MAX + NAME_MAX + 2];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    return p;
}

/* Deterministic payload for a seq: 1..200 bytes. */
static uint32_t fill(uint64_t seq, uint8_t *buf) {
    uint32_t len = 1u + (uint32_t)((seq * 53u + 100u) % 200u);
    for (uint32_t k = 0; k < len; k++)
        buf[k] = (uint8_t)(seq * 7u + k);
    return len;
}

static uint32_t rec_size(uint64_t seq) {
    uint8_t b[STORELOG_MAX_PAYLOAD];
    return STORELOG_HDR + fill(seq, b) + 4u;
}

static int append_one(struct storelog *l) {
    uint8_t b[STORELOG_MAX_PAYLOAD];
    uint32_t len = fill(l->next_seq, b);
    return storelog_append(l, b, len);
}

static off_t file_size(const char *name) {
    struct stat st;
    if (stat(path_of(name), &st) != 0)
        return -1;
    return st.st_size;
}

static size_t read_img(const char *name, uint8_t *img, size_t cap) {
    int fd = open(path_of(name), O_RDONLY);
    ssize_t r;
    size_t got = 0;

    TEST_CHECK(fd >= 0);
    if (fd < 0)
        return 0;
    while (got < cap && (r = read(fd, img + got, cap - got)) > 0)
        got += (size_t)r;
    TEST_EQ(close(fd), 0);
    return got;
}

static void write_img(const char *name, const uint8_t *img, size_t n) {
    int fd;
    size_t done = 0;

    (void)unlink(path_of(name));
    fd = open(path_of(name), O_WRONLY | O_CREAT | O_TRUNC, 0640);
    TEST_CHECK(fd >= 0);
    if (fd < 0)
        return;
    while (done < n) {
        ssize_t w = write(fd, img + done, n - done);
        TEST_CHECK(w > 0);
        if (w <= 0)
            break;
        done += (size_t)w;
    }
    TEST_EQ(close(fd), 0);
}

/* Writes n records (seq 0..n-1) to a fresh log and returns its size. */
static size_t make_log(uint64_t n) {
    struct storelog l;

    (void)unlink(path_of(LOG));
    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, NULL), 0);
    for (uint64_t i = 0; i < n; i++)
        TEST_EQ(append_one(&l), 0);
    TEST_EQ(storelog_close(&l), 0);
    return (size_t)file_size(LOG);
}

/* Offset of record idx in an image of fill() records starting at seq 0. */
static size_t rec_off(uint64_t idx) {
    size_t off = 0;
    for (uint64_t i = 0; i < idx; i++)
        off += rec_size(i);
    return off;
}

/* Rewrites record idx's seq and re-signs its CRC, so only seq is wrong. */
static void restamp(uint8_t *img, uint64_t idx, uint64_t seq) {
    size_t off = rec_off(idx);
    uint32_t len = rec_size(idx) - STORELOG_HDR - 4u;
    uint32_t crc;

    for (int i = 0; i < 8; i++)
        img[off + 8 + (size_t)i] = (uint8_t)(seq >> (8 * i));
    crc = storelog_crc32(img + off, STORELOG_HDR + len);
    for (int i = 0; i < 4; i++)
        img[off + STORELOG_HDR + len + (size_t)i] = (uint8_t)(crc >> (8 * i));
}

/* Checks name holds exactly n fill() records with seq first..first+n-1. */
static void verify_log(const char *name, uint64_t first, uint64_t n) {
    uint8_t got[STORELOG_MAX_PAYLOAD], want[STORELOG_MAX_PAYLOAD];
    int fd = open(path_of(name), O_RDONLY);
    off_t off = 0;
    uint64_t count = 0, seq;
    uint32_t len;
    int r;

    TEST_CHECK(fd >= 0);
    if (fd < 0)
        return;
    while ((r = storelog_next(fd, &off, got, &len, &seq)) == 1) {
        uint32_t wl = fill(seq, want);
        TEST_EQ(seq, first + count);
        TEST_EQ(len, wl);
        TEST_CHECK(len == wl && memcmp(got, want, len) == 0);
        count++;
    }
    TEST_EQ(r, 0);
    TEST_EQ(count, n);
    TEST_EQ(off, file_size(name));
    TEST_EQ(close(fd), 0);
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

static void clear_dir(void) {
    DIR *d = opendir(g_dir);
    struct dirent *e;

    TEST_CHECK(d != NULL);
    if (!d)
        return;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        TEST_EQ(unlinkat(dirfd(d), e->d_name, 0), 0);
    }
    TEST_EQ(closedir(d), 0);
}

/* --- fault-injecting io --- */

enum fault {
    F_NONE,
    F_EINTR,           /* pwrite: EINTR once, then real */
    F_SHORT_ENOSPC,    /* pwrite: half the bytes, then ENOSPC */
    F_SYNC_EIO,        /* fdatasync: EIO */
    F_SHORT_NO_TRUNC,  /* as F_SHORT_ENOSPC, and ftruncate fails with EIO */
};
static enum fault g_fault;
static int g_calls;
static size_t g_partial;

static ssize_t fake_pwrite(int fd, const void *buf, size_t n, off_t off) {
    g_calls++;
    switch (g_fault) {
    case F_EINTR:
        if (g_calls == 1) {
            errno = EINTR;
            return -1;
        }
        break;
    case F_SHORT_ENOSPC:
    case F_SHORT_NO_TRUNC:
        if (g_calls == 1) {
            ssize_t w = pwrite(fd, buf, n / 2, off);
            if (w > 0)
                g_partial = (size_t)w;
            return w;
        }
        errno = ENOSPC;
        return -1;
    default:
        break;
    }
    return pwrite(fd, buf, n, off);
}

static int fake_fdatasync(int fd) {
    if (g_fault == F_SYNC_EIO) {
        errno = EIO;
        return -1;
    }
    return fdatasync(fd);
}

static int fake_ftruncate(int fd, off_t len) {
    if (g_fault == F_SHORT_NO_TRUNC) {
        errno = EIO;
        return -1;
    }
    return ftruncate(fd, len);
}

static const struct storelog_io fake_io = { fake_pwrite, fake_fdatasync, fake_ftruncate };

static void set_fault(enum fault f) {
    g_fault = f;
    g_calls = 0;
    g_partial = 0;
}

/* --- tests --- */

static void test_crc(void) {
    TEST_EQ(storelog_crc32("123456789", 9), 0xCBF43926u);
    TEST_EQ(storelog_crc32(NULL, 0), 0u);
    TEST_EQ(storelog_crc32("a", 1), 0xE8B7BE43u);
}

static void test_args(void) {
    struct storelog l = {0}, z = {0};
    char longname[NAME_MAX + 1];
    uint8_t b[STORELOG_MAX_PAYLOAD + 1] = {0};

    TEST_EQ(storelog_open(NULL, g_dir, LOG, NULL, NULL), -EINVAL);
    TEST_EQ(storelog_open(&l, NULL, LOG, NULL, NULL), -EINVAL);
    TEST_EQ(storelog_open(&l, g_dir, NULL, NULL, NULL), -EINVAL);
    TEST_EQ(storelog_open(&l, g_dir, "", NULL, NULL), -EINVAL);
    TEST_EQ(storelog_open(&l, g_dir, "a/b", NULL, NULL), -EINVAL);

    memset(longname, 'x', NAME_MAX);
    longname[NAME_MAX] = '\0';
    TEST_EQ(storelog_open(&l, g_dir, longname, NULL, NULL), -ENAMETOOLONG);
    TEST_EQ(storelog_open(&l, path_of("missing"), LOG, NULL, NULL), -ENOENT);

    /* A directory where the log should be. */
    TEST_EQ(mkdir(path_of("adir"), 0700), 0);
    TEST_CHECK(storelog_open(&l, g_dir, "adir", NULL, NULL) < 0);
    TEST_EQ(rmdir(path_of("adir")), 0);

    /* Zeroed and closed logs. */
    TEST_EQ(storelog_append(&z, b, 1), -EINVAL);
    TEST_EQ(storelog_close(&z), 0);
    TEST_EQ(storelog_close(NULL), 0);

    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, NULL), 0);
    TEST_EQ(storelog_append(&l, b, 0), -EINVAL);
    TEST_EQ(storelog_append(&l, b, STORELOG_MAX_PAYLOAD + 1), -EINVAL);
    TEST_EQ(storelog_append(&l, NULL, 1), -EINVAL);
    TEST_EQ(l.next_seq, 0u);
    TEST_EQ(file_size(LOG), 0);
    TEST_EQ(storelog_close(&l), 0);
    TEST_EQ(storelog_close(&l), 0);
    TEST_EQ(storelog_append(&l, b, 1), -EINVAL);

    TEST_EQ(storelog_next(-1, &(off_t){0}, NULL, NULL, NULL), -EINVAL);
    clear_dir();
}

static void test_roundtrip(void) {
    struct storelog l;
    struct storelog_recovery rec;
    uint8_t big[STORELOG_MAX_PAYLOAD];

    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
    TEST_EQ(rec.records, 0u);
    TEST_EQ(rec.truncated, 0);
    TEST_EQ(rec.quarantined, 0);
    TEST_EQ(l.next_seq, 0u);
    for (int i = 0; i < 50; i++)
        TEST_EQ(append_one(&l), 0);
    TEST_EQ(l.next_seq, 50u);
    TEST_EQ(l.good_end, file_size(LOG));
    TEST_EQ(storelog_close(&l), 0);
    verify_log(LOG, 0, 50);

    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
    TEST_EQ(rec.records, 50u);
    TEST_EQ(rec.truncated, 0);
    TEST_EQ(rec.quarantined, 0);
    TEST_EQ(l.next_seq, 50u);
    TEST_EQ(l.good_end, file_size(LOG));
    TEST_EQ(append_one(&l), 0);
    TEST_EQ(storelog_close(&l), 0);
    verify_log(LOG, 0, 51);

    /* A maximum-size payload round-trips too. */
    TEST_EQ(storelog_open(&l, g_dir, "big.dlog", NULL, NULL), 0);
    for (uint32_t k = 0; k < STORELOG_MAX_PAYLOAD; k++)
        big[k] = (uint8_t)(k * 13u);
    TEST_EQ(storelog_append(&l, big, STORELOG_MAX_PAYLOAD), 0);
    TEST_EQ(storelog_close(&l), 0);
    TEST_EQ(file_size("big.dlog"), (off_t)STORELOG_MAX_REC);
    {
        uint8_t got[STORELOG_MAX_PAYLOAD];
        int fd = open(path_of("big.dlog"), O_RDONLY);
        off_t off = 0;
        uint32_t len = 0;
        uint64_t seq = 1;
        TEST_CHECK(fd >= 0);
        TEST_EQ(storelog_next(fd, &off, got, &len, &seq), 1);
        TEST_EQ(len, STORELOG_MAX_PAYLOAD);
        TEST_EQ(seq, 0u);
        TEST_CHECK(memcmp(got, big, STORELOG_MAX_PAYLOAD) == 0);
        TEST_EQ(storelog_next(fd, &off, got, &len, &seq), 0);
        TEST_EQ(close(fd), 0);
    }
    clear_dir();
}

/* A crash mid-append: every possible cut inside the last record. */
static void test_torn_tail_every_offset(void) {
    const uint64_t n = 5;
    size_t full = make_log(n);
    size_t prefix = rec_off(n - 1);
    struct storelog l;
    struct storelog_recovery rec;
    int bad = 0;

    TEST_EQ(read_img(LOG, g_img, sizeof g_img), full);
    TEST_EQ(full - prefix, rec_size(n - 1));

    for (size_t cut = prefix; cut < full; cut++) {
        write_img(LOG, g_img, cut);
        if (storelog_open(&l, g_dir, LOG, NULL, &rec) != 0) {
            bad++;
            continue;
        }
        if (rec.records != n - 1 || rec.truncated != (off_t)(cut - prefix) ||
            rec.quarantined || l.next_seq != n - 1 || l.good_end != (off_t)prefix ||
            file_size(LOG) != (off_t)prefix || append_one(&l) != 0)
            bad++;
        TEST_EQ(storelog_close(&l), 0);
        verify_log(LOG, 0, n);
    }
    TEST_EQ(bad, 0);
    clear_dir();
}

/* ext4 can expose zeros past the last durable write after a power cut. */
static void test_zero_tail(void) {
    size_t full = make_log(8);
    struct storelog l;
    struct storelog_recovery rec;

    TEST_EQ(read_img(LOG, g_img, sizeof g_img), full);
    memset(g_img + full, 0, 64);
    write_img(LOG, g_img, full + 64);

    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
    TEST_EQ(rec.records, 8u);
    TEST_EQ(rec.truncated, 64);
    TEST_EQ(rec.quarantined, 0);
    TEST_EQ(file_size(LOG), (off_t)full);
    TEST_EQ(storelog_close(&l), 0);
    verify_log(LOG, 0, 8);
    clear_dir();
}

/* Each kind of bad last record is a torn tail: truncated, n-1 kept. */
static void test_bad_last_record(void) {
    const uint64_t n = 6;
    size_t full = make_log(n);
    size_t last = rec_off(n - 1);
    struct storelog l;
    struct storelog_recovery rec;

    TEST_EQ(read_img(LOG, g_img, sizeof g_img), full);

    for (int kind = 0; kind < 4; kind++) {
        static uint8_t img[sizeof g_img];
        memcpy(img, g_img, full);
        switch (kind) {
        case 0: img[last + STORELOG_HDR] ^= 0x01; break;        /* payload: CRC */
        case 1: img[last] ^= 0xFF; break;                       /* magic */
        case 2: img[last + 5] = 0x7F; break;                    /* len > max */
        case 3: restamp(img, n - 1, n + 10); break;             /* seq gap */
        }
        write_img(LOG, img, full);
        TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
        TEST_EQ(rec.records, n - 1);
        TEST_EQ(rec.truncated, (off_t)(full - last));
        TEST_EQ(rec.quarantined, 0);
        TEST_EQ(l.next_seq, n - 1);
        TEST_EQ(storelog_close(&l), 0);
        verify_log(LOG, 0, n - 1);
    }
    clear_dir();
}

/* Junk past the last good record: up to one max record is a torn tail,
 * one byte more can't come from a crash. */
static void test_tail_bound(void) {
    size_t full = make_log(3);
    struct storelog l;
    struct storelog_recovery rec;

    TEST_EQ(read_img(LOG, g_img, sizeof g_img), full);
    memset(g_img + full, 0xAA, STORELOG_MAX_REC + 1);

    write_img(LOG, g_img, full + STORELOG_MAX_REC);
    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
    TEST_EQ(rec.truncated, (off_t)STORELOG_MAX_REC);
    TEST_EQ(rec.quarantined, 0);
    TEST_EQ(storelog_close(&l), 0);
    verify_log(LOG, 0, 3);

    write_img(LOG, g_img, full + STORELOG_MAX_REC + 1);
    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
    TEST_EQ(rec.truncated, 0);
    TEST_EQ(rec.quarantined, 1);
    TEST_EQ(rec.records, 3u);
    TEST_EQ(l.next_seq, 3u);
    TEST_EQ(file_size(LOG), 0);
    TEST_EQ(file_size(LOG ".corrupt-3-0"), (off_t)(full + STORELOG_MAX_REC + 1));
    TEST_EQ(storelog_close(&l), 0);
    clear_dir();
}

/* Media corruption mid-file: the old file is kept intact and a new one
 * continues seq. */
static void test_mid_file_quarantine(void) {
    static uint8_t img[sizeof g_img], kept[sizeof g_img];
    const uint64_t n = 40, at = 10;
    size_t full = make_log(n);
    struct storelog l;
    struct storelog_recovery rec;

    TEST_EQ(read_img(LOG, g_img, sizeof g_img), full);
    TEST_CHECK(full - rec_off(at) > STORELOG_MAX_REC);

    for (int kind = 0; kind < 2; kind++) {
        memcpy(img, g_img, full);
        if (kind == 0)
            img[rec_off(at) + STORELOG_HDR + 1] ^= 0x40;   /* bad CRC */
        else
            restamp(img, at, at + 1);                      /* seq gap, valid CRC */
        write_img(LOG, img, full);

        TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
        TEST_EQ(rec.quarantined, 1);
        TEST_EQ(rec.records, at);
        TEST_EQ(rec.truncated, 0);
        TEST_EQ(l.next_seq, at);
        TEST_EQ(l.good_end, 0);
        TEST_EQ(file_size(LOG), 0);
        TEST_EQ(append_one(&l), 0);
        TEST_EQ(storelog_close(&l), 0);

        /* Second round lands on the next suffix: earlier evidence is kept. */
        const char *q = kind == 0 ? LOG ".corrupt-10-0" : LOG ".corrupt-10-1";
        TEST_EQ(read_img(q, kept, sizeof kept), full);
        TEST_CHECK(memcmp(kept, img, full) == 0);

        TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
        TEST_EQ(rec.records, 1u);
        TEST_EQ(rec.quarantined, 0);
        TEST_EQ(l.next_seq, at + 1);
        TEST_EQ(storelog_close(&l), 0);
        verify_log(LOG, at, 1);
    }
    clear_dir();
}

static void test_writer_faults(void) {
    struct storelog l;
    struct storelog_recovery rec;

    set_fault(F_NONE);
    TEST_EQ(storelog_open(&l, g_dir, LOG, &fake_io, NULL), 0);
    for (int i = 0; i < 3; i++)
        TEST_EQ(append_one(&l), 0);

    /* EINTR is retried, not reported. */
    set_fault(F_EINTR);
    TEST_EQ(append_one(&l), 0);
    TEST_EQ(g_calls, 2);
    TEST_EQ(l.next_seq, 4u);

    /* A short write then ENOSPC: dropped, back on a record boundary. */
    set_fault(F_SHORT_ENOSPC);
    TEST_EQ(append_one(&l), -ENOSPC);
    TEST_CHECK(g_partial > 0);
    TEST_EQ(l.next_seq, 4u);
    TEST_EQ(file_size(LOG), l.good_end);
    set_fault(F_NONE);
    TEST_EQ(append_one(&l), 0);

    /* fdatasync EIO: the record's durability is unknown, so it's dropped. */
    set_fault(F_SYNC_EIO);
    TEST_EQ(append_one(&l), -EIO);
    TEST_EQ(l.next_seq, 5u);
    TEST_EQ(file_size(LOG), l.good_end);
    set_fault(F_NONE);
    TEST_EQ(append_one(&l), 0);
    TEST_EQ(l.failed, 0);

    /* The undo fails too: the log refuses appends until reopened. */
    set_fault(F_SHORT_NO_TRUNC);
    TEST_EQ(append_one(&l), -EIO);
    TEST_EQ(l.failed, 1);
    TEST_EQ(file_size(LOG), l.good_end + (off_t)g_partial);
    size_t partial = g_partial;
    set_fault(F_NONE);
    TEST_EQ(append_one(&l), -EIO);
    TEST_EQ(storelog_close(&l), 0);

    /* Reopen's recovery removes the partial record the writer couldn't. */
    TEST_EQ(storelog_open(&l, g_dir, LOG, NULL, &rec), 0);
    TEST_EQ(rec.records, 6u);
    TEST_EQ(rec.truncated, (off_t)partial);
    TEST_EQ(rec.quarantined, 0);
    TEST_EQ(append_one(&l), 0);
    TEST_EQ(storelog_close(&l), 0);
    verify_log(LOG, 0, 7);
    clear_dir();
}

static void test_single_writer(void) {
    struct storelog a, b;

    TEST_EQ(storelog_open(&a, g_dir, LOG, NULL, NULL), 0);
    TEST_EQ(storelog_open(&b, g_dir, LOG, NULL, NULL), -EWOULDBLOCK);
    TEST_EQ(storelog_close(&b), 0);
    TEST_EQ(storelog_close(&a), 0);
    TEST_EQ(storelog_open(&b, g_dir, LOG, NULL, NULL), 0);
    TEST_EQ(storelog_close(&b), 0);
    clear_dir();
}

/* No fd outlives close or a failed open (CLAUDE.md: no orphaned fds). */
static void test_fd_hygiene(void) {
    struct storelog a, b;
    int before = count_fds();

    TEST_EQ(storelog_open(&a, g_dir, LOG, NULL, NULL), 0);
    TEST_EQ(append_one(&a), 0);
    int held = count_fds();
    TEST_EQ(storelog_open(&b, g_dir, LOG, NULL, NULL), -EWOULDBLOCK);
    TEST_EQ(count_fds(), held);
    TEST_EQ(storelog_close(&a), 0);
    TEST_EQ(count_fds(), before);

    TEST_EQ(storelog_open(&a, path_of("missing"), LOG, NULL, NULL), -ENOENT);
    TEST_EQ(count_fds(), before);
    clear_dir();
}

int main(void) {
    const char *tmp = getenv("TMPDIR");

    snprintf(g_dir, sizeof g_dir, "%s/storelog-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(g_dir)) {
        perror("mkdtemp");
        return 1;
    }

    test_crc();
    test_args();
    test_roundtrip();
    test_torn_tail_every_offset();
    test_zero_tail();
    test_bad_last_record();
    test_tail_bound();
    test_mid_file_quarantine();
    test_writer_faults();
    test_single_writer();
    test_fd_hygiene();

    clear_dir();
    if (rmdir(g_dir) != 0) {
        perror("rmdir");
        TEST_CHECK(0);
    }
    return test_failures();
}
