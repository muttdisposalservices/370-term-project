# Overnight bring-up session, 2026-12-08 into 2026-12-09 -- what was tried, and what we
# actually got from each thing

This is a plain summary of one overnight debugging session on `audioPiCS370`, written
for whoever picks this up next (Hazel, or later-today Aaron). The detailed raw evidence
for each item lives in `BringUpNeeds.md` sections 5-7; this file is the short version,
in order, with an honest confidence rating on each claim -- some things here were
originally overstated in the moment and are corrected below.

## Starting point

`BringUpNeeds.md` (pre-existing) described a recurring Pi crash under real use (phone/
mic or similar), with two untested trial configs proposed: RT kernel with isolation
params removed (trial 1), and RT kernel with isolation restored (trial 3).

## What was tried, in order, and what we actually got

1. **Trial 1 (RT kernel, no `isolcpus=3 nohz_full=3 rcu_nocbs=3`), real audio load.**
   Reproduced a real crash. Found an 8-line xHCI buffer-overrun transient at every
   `audiod` start (harmless, recovers in ~1.3s, happens in every config tested all
   night) and, separately, `rcu: INFO: rcu_preempt self-detected stall on CPU`, naming
   CPU 3 and `audiod` directly, ~209s after start, repeating every ~63s until reboot.
   **Confidence: solid.** This is a named kernel message pointing at a specific
   mechanism, not an inference from timing alone.

2. **Mechanism check: does `rcu_nocbs=3` actually do anything on this kernel?**
   No. `dmesg` lists `nohz_full=3 rcu_nocbs=3` under "Unknown kernel command line
   parameters" (passed to userspace instead of consumed), and `rcuc/3` exists as its own
   kernel thread when it shouldn't if offloading worked. **Confidence: solid**, direct
   evidence both ways (the kernel's own message, and the thread list).

3. **Trial 3 (RT kernel, isolation restored), same real audio load.** Ran 49 minutes
   clean (zero `rcu_preempt` stalls), interrupted by an accidental physical power-off,
   then ran 22 more minutes clean on a fresh boot before attention moved to item 4
   below. **Confidence: solid for what it shows** (isolation prevents the stall in two
   separate real runs) **but not exhaustive** -- never completed a full single
   100+ minute unbroken run matching trial 1's eventual failure window.
   **Action taken: keep `isolcpus=3` in `cmdline.txt`.** This part of the picture is
   trustworthy.

4. **A second, separate bug found while re-testing: continuous `audiod` xrun storm.**
   `analyzerd` stuck on "no estimate yet" traced (via `tools/storelog_dump.py`, copied
   onto the Pi by hand) to `audiod` hitting ALSA xruns continuously, far faster than any
   real audio period rate. Ruled out, each with its own test: stale binary, plain
   process restart, full device power-cycle, USB port change, cable sag (`vcgencmd
   get_throttled` = `0x0`), cable flex, IRQ affinity. **Confidence: solid that the storm
   is real and none of those are the cause.**

5. **Candidate cause: `wait_capture()`'s one-period (0.5ms) deadline**, a prior,
   explicitly-unverified change (`src/audio/main.c`, dated 2026-12-05, marked in its own
   comment as "not yet verified on hardware"). Tested by reverting to the original
   unbounded spin: the daemon's own heartbeat read `xruns=0` over `periods=59983` in a
   **30-second** window, against a build that had been storming continuously for over an
   hour. **Confidence: plausible, but overstated in the moment.** Thirty seconds is weak
   evidence against a problem that in other runs took anywhere from minutes to hours to
   show up. This should be treated as "a real lead," not "confirmed."

6. **Candidate fix: widen the deadline instead of removing it (`AUDIOD_STALL_PERIODS =
   8`)**, to keep the bounded hang protection the 2026-12-05 change was trying to add
   (a real prior bug, `exit 12`, stop-drain stall) while giving more slack than one
   period. Builds/tests/`asan` clean locally (commit `f94026d`). **Never actually
   confirmed running clean on hardware** -- the Pi lost power before this could be
   watched run for any length of time. **Confidence: untested on hardware. Do not treat
   this as done.**

7. **A separate, still-unresolved problem: intermittent full power loss**, on both the
   Pi and (separately, once) the UMC202HD itself, auto-recovering with a clean reboot
   each time. `/proc/device-tree/chosen/power/power_reset` and
   `.../usb_over_current_detected` read all-zero every single time this was checked, no
   exceptions, across the whole night. Several specific causal theories were proposed in
   sequence over the course of the night -- insertion-moment brownout, weak PSU (ruled
   out: official 27W supply, nothing else drawing power), UMC/cable fault -- each stated
   with more confidence than the evidence actually supported, and each discarded when a
   new data point didn't fit. **Confidence: none of these theories are established.
   Honest status: cause unknown, not reproduced on demand, zero register/log evidence of
   any kind pointing at a specific mechanism.** Do not trust a confident-sounding
   explanation for this from earlier in the night (or in a future session) unless it
   comes with a named register, log line, or kernel message the way items 1-4 above do.

## What's actually solid vs. not, in one place

- **Solid, keep:** `isolcpus=3` in `cmdline.txt` (item 3).
- **Solid, keep:** the xrun-storm ruled-out list (item 4) -- none of those are the cause.
- **Plausible lead, not confirmed:** `wait_capture()`'s deadline is involved (item 5).
- **Untested on hardware, do not claim fixed:** the `AUDIOD_STALL_PERIODS = 8` widening
  (item 6).
- **Genuinely unresolved:** the power-loss pattern (item 7). No mechanism found. This is
  the real open risk to an unattended soak, and guessing at a new specific cause each
  session without register/log evidence has not worked -- stop doing that until there's
  something concrete to point at.

## Repo state

Local commits only, nothing pushed (manual per `CLAUDE.md`):
- `e737b36` trial 1 reproduction
- `ed1c2ab` RCU-stall root cause + isolation finding
- `49917c7` xrun-storm found, ruled-out list
- `264bc28` `wait_capture()` identified as the storm's cause (diagnostic revert)
- `f94026d` `AUDIOD_STALL_PERIODS` widening (untested on hardware, see above)

`tools/storelog_dump.py` was hand-copied to `~/storelog_dump.py` on the Pi; it's not in
`make deploy`'s file set yet.
