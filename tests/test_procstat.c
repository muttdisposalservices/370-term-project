/* Own resource use for the heartbeat line (src/common/procstat.c). */
#define _DEFAULT_SOURCE
#include "test.h"
#include "procstat.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MIB (1024u * 1024u)

static void test_rss(void) {
    uint64_t before = 0, after = 0;
    volatile char *p;

    TEST_EQ(procstat_rss_kb(&before), 0);
    TEST_CHECK(before > 0);

    p = malloc(8 * MIB);
    TEST_CHECK(p != NULL);
    if (!p)
        return;
    /* Touched through volatile, so resident and not optimised away. */
    for (size_t i = 0; i < 8 * MIB; i += 512)
        p[i] = (char)i;
    TEST_EQ(procstat_rss_kb(&after), 0);
    TEST_CHECK(after >= before + 6 * 1024u);
    TEST_EQ(p[512], (char)512);
    free((void *)p);
}

static void test_fds(void) {
    unsigned before = 0, open1 = 0, after = 0;
    int fd;

    TEST_EQ(procstat_fds(&before), 0);
    TEST_CHECK(before >= 3); /* stdin, stdout, stderr */

    fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    TEST_CHECK(fd >= 0);
    if (fd < 0)
        return;
    TEST_EQ(procstat_fds(&open1), 0);
    TEST_EQ(open1, before + 1);
    TEST_EQ(close(fd), 0);
    TEST_EQ(procstat_fds(&after), 0);
    TEST_EQ(after, before);
}

static void test_bad_args(void) {
    TEST_EQ(procstat_rss_kb(NULL), -EINVAL);
    TEST_EQ(procstat_fds(NULL), -EINVAL);
}

/* The fields soakcheck's heartbeat regex reads; truncated, still a string. */
static void test_fmt(void) {
    char buf[64], small[8];
    unsigned long long kb = 0;
    unsigned fds = 0;
    int re = 1, fe = 1;

    procstat_fmt(buf, sizeof buf, &re, &fe);
    TEST_EQ(re, 0);
    TEST_EQ(fe, 0);
    TEST_EQ(sscanf(buf, "rss_kb=%llu fds=%u", &kb, &fds), 2);
    TEST_CHECK(kb > 0);
    TEST_CHECK(fds >= 3);

    memset(small, 'x', sizeof small);
    procstat_fmt(small, sizeof small, NULL, NULL);
    TEST_EQ(small[sizeof small - 1], '\0');
    TEST_EQ(strncmp(small, "rss_kb=", sizeof small - 1), 0);
}

int main(void) {
    test_rss();
    test_fds();
    test_bad_args();
    test_fmt();
    return test_failures();
}
