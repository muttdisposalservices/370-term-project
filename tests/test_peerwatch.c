/* audiod liveness from a peer (src/common/peerwatch.c). */
#include "test.h"
#include "peerwatch.h"

#include <stdint.h>

#define MS    1000000ull
#define TICK  (20 * MS) /* analyzerd's loop */
#define T0    (1000 * MS)

/* Never armed (no change ever seen): never down, however long. */
static void test_unarmed(void) {
    struct peerwatch pw;
    uint64_t age = 9;
    peerwatch_init(&pw);
    for (uint64_t t = T0; t < T0 + 10000 * MS; t += TICK) {
        TEST_EQ(peerwatch_update(&pw, 5, t, &age), PEER_NONE);
        TEST_EQ(age, 0u);
    }
}

/* Moving heartbeat: nothing. Frozen: one DOWN at STALL_MS, never repeated. */
static void test_down_once(void) {
    struct peerwatch pw;
    uint64_t t = T0, hb = 0, age;
    int downs = 0;
    peerwatch_init(&pw);
    for (; t < T0 + 1000 * MS; t += TICK)
        TEST_EQ(peerwatch_update(&pw, ++hb, t, &age), PEER_NONE);

    uint64_t last_change = t - TICK;
    for (; t < T0 + 5000 * MS; t += TICK) {
        enum peer_event ev = peerwatch_update(&pw, hb, t, &age);
        if (ev == PEER_DOWN) {
            downs++;
            TEST_CHECK(age >= STALL_MS * MS);
            TEST_CHECK(t - last_change < STALL_MS * MS + TICK);
            TEST_EQ(pw.down_ns, last_change);
        } else {
            TEST_EQ(ev, PEER_NONE);
        }
    }
    TEST_EQ(downs, 1);
}

/* BACK on the first change after DOWN, with the outage since the last
 * change seen before it; then normal watching resumes. */
static void test_back(void) {
    struct peerwatch pw;
    uint64_t t, age;
    peerwatch_init(&pw);
    TEST_EQ(peerwatch_update(&pw, 1, T0, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 2, T0 + TICK, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 2, T0 + TICK + STALL_MS * MS, &age), PEER_DOWN);
    for (t = T0 + 2 * TICK + STALL_MS * MS; t < T0 + 3000 * MS; t += TICK)
        TEST_EQ(peerwatch_update(&pw, 2, t, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 3, t, &age), PEER_BACK);
    TEST_EQ(age, t - (T0 + TICK));
    TEST_EQ(pw.down, 0);

    /* Watching again: a second outage is a second DOWN. */
    TEST_EQ(peerwatch_update(&pw, 4, t + TICK, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 4, t + TICK + STALL_MS * MS, &age), PEER_DOWN);
}

/* A restart faster than STALL_MS: DOWN from the new gen, then BACK when the
 * new gen's heartbeat moves (its first value only baselines). */
static void test_fast_restart(void) {
    struct peerwatch pw;
    uint64_t age;
    peerwatch_init(&pw);
    TEST_EQ(peerwatch_update(&pw, 100, T0, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 101, T0 + TICK, &age), PEER_NONE);
    TEST_EQ(peerwatch_restarted(&pw, T0 + 2 * TICK), PEER_DOWN);
    TEST_EQ(pw.down_ns, T0 + 2 * TICK);
    TEST_EQ(peerwatch_update(&pw, 0, T0 + 3 * TICK, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 0, T0 + 4 * TICK, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 7, T0 + 5 * TICK, &age), PEER_BACK);
    TEST_EQ(age, 3 * TICK);
}

/* Already down (frozen, then the new gen shows): no second DOWN, and the
 * outage still runs from the freeze. */
static void test_restart_while_down(void) {
    struct peerwatch pw;
    uint64_t age;
    peerwatch_init(&pw);
    TEST_EQ(peerwatch_update(&pw, 1, T0, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 2, T0 + TICK, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 2, T0 + TICK + STALL_MS * MS, &age), PEER_DOWN);
    TEST_EQ(peerwatch_restarted(&pw, T0 + 5000 * MS), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 50, T0 + 5000 * MS + TICK, &age), PEER_NONE);
    TEST_EQ(peerwatch_update(&pw, 60, T0 + 5000 * MS + 2 * TICK, &age), PEER_BACK);
    TEST_EQ(age, 5000 * MS + 2 * TICK - TICK);
}

int main(void) {
    test_unarmed();
    test_down_once();
    test_back();
    test_fast_restart();
    test_restart_while_down();
    return test_failures();
}
