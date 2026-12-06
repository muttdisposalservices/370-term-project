#include "peerwatch.h"

#include <string.h>

void peerwatch_init(struct peerwatch *pw) {
    memset(pw, 0, sizeof(*pw));
    stall_init(&pw->st);
}

enum peer_event peerwatch_update(struct peerwatch *pw, uint64_t hb, uint64_t now_ns,
                                 uint64_t *age_ns) {
    enum peer_event ev = PEER_NONE;
    uint64_t age = 0;

    if (!pw->down) {
        if (stall_check(&pw->st, hb, now_ns, &age)) {
            pw->down = 1;
            pw->down_ns = now_ns - age;
            stall_init(&pw->st); /* the next change of hb is the way back */
            ev = PEER_DOWN;
        } else {
            age = 0;
        }
    } else {
        (void)stall_check(&pw->st, hb, now_ns, NULL);
        if (pw->st.armed) {
            pw->down = 0;
            age = now_ns > pw->down_ns ? now_ns - pw->down_ns : 0;
            ev = PEER_BACK;
        }
    }
    if (age_ns)
        *age_ns = age;
    return ev;
}

enum peer_event peerwatch_restarted(struct peerwatch *pw, uint64_t now_ns) {
    stall_init(&pw->st);
    if (pw->down)
        return PEER_NONE;
    pw->down = 1;
    pw->down_ns = now_ns;
    return PEER_DOWN;
}
