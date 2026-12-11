/* audiod's exit codes (src/audio/audiod_exit.h) against the ARCHIVE.md/plan.md F10
 * (audiod) table. systemd's RestartPreventExitStatus=20 21 22 depends on
 * these exact values, so a renumbering must fail here first.
 * -Isrc/audio isn't in CFLAGS, so the header is included by path. */
#include "test.h"
#include "../src/audio/audiod_exit.h"

#include <stddef.h>

static const int k_codes[] = {
    AUDIOD_EXIT_OK,          AUDIOD_EXIT_INTERNAL, AUDIOD_EXIT_DEVICE_LOST,
    AUDIOD_EXIT_RELOCK,      AUDIOD_EXIT_STALL,    AUDIOD_EXIT_NEGOTIATE,
    AUDIOD_EXIT_SHM_PERM,    AUDIOD_EXIT_RT_SETUP,
};
#define N_CODES (sizeof k_codes / sizeof k_codes[0])

static void test_values(void) {
    TEST_EQ(AUDIOD_EXIT_OK, 0);
    TEST_EQ(AUDIOD_EXIT_INTERNAL, 1);
    TEST_EQ(AUDIOD_EXIT_DEVICE_LOST, 10);
    TEST_EQ(AUDIOD_EXIT_RELOCK, 11);
    TEST_EQ(AUDIOD_EXIT_STALL, 12);
    TEST_EQ(AUDIOD_EXIT_NEGOTIATE, 20);
    TEST_EQ(AUDIOD_EXIT_SHM_PERM, 21);
    TEST_EQ(AUDIOD_EXIT_RT_SETUP, 22);
}

static void test_distinct(void) {
    for (size_t i = 0; i < N_CODES; i++)
        for (size_t j = i + 1; j < N_CODES; j++)
            TEST_CHECK(k_codes[i] != k_codes[j]);
}

/* F10 avoids 126-127 (shell), 128+n (signal deaths) and systemd's 200-243. */
static void test_reserved(void) {
    for (size_t i = 0; i < N_CODES; i++) {
        int c = k_codes[i];
        TEST_CHECK(c >= 0 && c < 256);
        TEST_CHECK(c < 126 || c > 127);
        TEST_CHECK(c < 128 || c > 128 + 64);
        TEST_CHECK(c < 200 || c > 243);
    }
}

/* 10-19 restart; 20-29 are config errors (RestartPreventExitStatus). */
static void test_classes(void) {
    const int restart[] = { AUDIOD_EXIT_DEVICE_LOST, AUDIOD_EXIT_RELOCK, AUDIOD_EXIT_STALL };
    const int config[] = { AUDIOD_EXIT_NEGOTIATE, AUDIOD_EXIT_SHM_PERM, AUDIOD_EXIT_RT_SETUP };

    for (size_t i = 0; i < sizeof restart / sizeof restart[0]; i++)
        TEST_CHECK(restart[i] >= 10 && restart[i] <= 19);
    for (size_t i = 0; i < sizeof config / sizeof config[0]; i++)
        TEST_CHECK(config[i] >= 20 && config[i] <= 29);
}

static void test_relock_max(void) {
    TEST_EQ(AUDIOD_RELOCK_MAX, 5); /* ARCHIVE.md/plan.md F10, 2026-12-01 */
}

int main(void) {
    test_values();
    test_distinct();
    test_reserved();
    test_classes();
    test_relock_max();
    return test_failures();
}
