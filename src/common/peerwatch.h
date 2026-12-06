/* Is audiod alive? A peer daemon's view, from the status block heartbeat.
 *
 * The shm segments outlive audiod, so after kill -9 or an unplug a reader
 * keeps "succeeding" against a frozen block: the heartbeat not moving is the
 * signal. The threshold is audiod's own (stall.h, STALL_MS): audiod exits
 * itself if its heartbeat stalls that long, so a frozen heartbeat past it
 * means audiod is gone or going.
 *
 * A restart faster than that would show only as a new gen (-ESTALE, or a
 * re-initialised block), so the caller reports that too, through
 * peerwatch_restarted. Each outage gives exactly one PEER_DOWN, then one
 * PEER_BACK when the heartbeat moves again. */
#ifndef PEERWATCH_H
#define PEERWATCH_H

#include <stdint.h>

#include "stall.h"

enum peer_event { PEER_NONE, PEER_DOWN, PEER_BACK };

struct peerwatch {
    struct stall st;
    int down;
    uint64_t down_ns; /* when the outage began, as best known */
};

void peerwatch_init(struct peerwatch *pw);

/* hb: the last good heartbeat read (after a failed read, the previous one).
 * PEER_DOWN once when it has been frozen for STALL_MS (*age_ns: how long);
 * while down, PEER_BACK on the next change (*age_ns: the outage so far).
 * age_ns may be NULL; it is 0 for PEER_NONE. */
enum peer_event peerwatch_update(struct peerwatch *pw, uint64_t hb, uint64_t now_ns,
                                 uint64_t *age_ns);

/* audiod came back under a new gen. PEER_DOWN unless already down; either
 * way the new gen's heartbeat is baselined afresh, and the next change of it
 * gives PEER_BACK. */
enum peer_event peerwatch_restarted(struct peerwatch *pw, uint64_t now_ns);

#endif
