"""Is audiod alive? ui's view, from the METERS heartbeat (ShortPlan, ui item).

The shm status block outlives audiod. After a kill -9 or an unplug, ctld
keeps answering GET_METERS from the frozen block, so a well-formed reply
proves nothing. Only a heartbeat that moves means audiod is alive. This is
src/common/peerwatch.h's idea, seen through ctld's socket instead of shm:
each outage gives exactly one DOWN event, then one BACK when the heartbeat
moves again.

DOWN_S is 0.5 s. audiod exits itself after STALL_MS = 100 ms without a
heartbeat (src/common/stall.h), so a heartbeat frozen for longer than that
means audiod is gone or going. 0.5 s is 5x STALL_MS and 10 polls at 20 Hz.
That absorbs Python/GC pauses and ctld's sampling jitter (ctld samples once
per loop wake, src/ctl/main.c), and still shows within a second.

A new audiod starts its heartbeat from 0, so a value that goes backwards is
a restart. A restart faster than DOWN_S shows only that way.

Pure: no I/O and no clock. The caller passes monotonic seconds."""

DOWN_S = 0.5

# states
CTLD_DOWN = "ctld_down"   # ctld's socket can't be reached
NO_STATUS = "no_status"   # ctld answered ERR 4: it has no status block
CHECKING = "checking"     # one reading, no change seen yet
UP = "up"
DOWN = "down"

# events from update(); several can come at once (RESTARTED with BACK)
EV_DOWN = "down"
EV_BACK = "back"
EV_RESTARTED = "restarted"


class Liveness:
    def __init__(self, down_s=DOWN_S):
        self.down_s = down_s
        self.state = CTLD_DOWN
        self.last_hb = None
        self.changed_at = None    # when last_hb was first seen
        self.down_since = None    # changed_at at the moment DOWN fired

    def _reset(self, state):
        self.state = state
        self.last_hb = None
        self.changed_at = None
        self.down_since = None

    def ctld_down(self):
        """ctld unreachable. Its next reply comes from a fresh sample, so the
        old baseline means nothing."""
        self._reset(CTLD_DOWN)

    def no_status(self):
        """ctld has no status block (never attached, or it detached after
        audiod replaced the segment). Same reasoning as ctld_down."""
        self._reset(NO_STATUS)

    def update(self, hb, now):
        """hb: the METERS heartbeat; now: monotonic seconds.
        Returns (events, age_s). age_s is how long the heartbeat had been
        frozen, for EV_DOWN and EV_BACK; otherwise 0."""
        if self.last_hb is None:
            self.last_hb = hb
            self.changed_at = now
            self.state = CHECKING
            return [], 0.0

        if hb != self.last_hb:
            events = []
            age = 0.0
            if hb < self.last_hb:
                events.append(EV_RESTARTED)
            if self.state == DOWN:
                events.append(EV_BACK)
                age = now - self.down_since
            self.last_hb = hb
            self.changed_at = now
            self.down_since = None
            self.state = UP
            return events, age

        frozen = now - self.changed_at
        if self.state != DOWN and frozen >= self.down_s:
            self.state = DOWN
            self.down_since = self.changed_at
            return [EV_DOWN], frozen
        return [], 0.0
