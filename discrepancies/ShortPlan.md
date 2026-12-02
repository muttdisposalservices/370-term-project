# M3 Checkpoint: next steps

Checkpoint needs (1) both sensors → real pipeline → real storage, (2) ≥1 menu mechanism.
Transcripts deferred to final submission.

**Status (2026-12-01):** audiod, analyzerd, storelog and `tools/storelog_dump.py` are
written and pass the lab-box battery. analyzerd → storage log is verified on the lab box
with a synthetic ring writer. Nothing has run on the Pi yet. `systemd/`, `ui/` and
ctld's `main.c` don't exist.

## Pi bring-up (only remaining checkpoint step)
- Build natively on audioPiCS370 (no aarch64 sysroot, F12): rsync/clone, then
  `make audiod analyzerd` (not bare `make`; see Makefile bugs below).
- `TMPDIR=/var/tmp make test` so `test_storelog` runs on the SD card's ext4, not tmpfs.
- Run audiod, then analyzerd, both with `sudo` until the units and `dspunit` user exist.
  - audiod needs RTPRIO 80 + memlock; its shm segments are then root-owned 0600, so
    analyzerd must also be root.
  - `audiod --device` is required: use the card-ID string from `/proc/asound/cards`
    (card indices change across boots).
  - `analyzerd --log-dir <dir>` is required by hand (else it uses `$STATE_DIRECTORY`;
    exits 1 if neither).
  - Afterwards: `sudo rm /dev/shm/dspunit-*`, or a later audiod running as `dspunit`
    exits 21.
- audiod output stays muted until ctld publishes a param block (C11 fail-safe). Fine for
  the checkpoint; capture → ring doesn't depend on it.

## Pi demo checklist
- Drive the desk and the mic separately; `tools/storelog_dump.py --follow` shows
  non-zero Source/System levels that respond to each, plus a plausible delay.
- `ps -o psr,rtprio,cls` shows the audiod RT thread on PSR 3, RTPRIO 80, FF.
- Mechanism D: stop analyzerd, `truncate -s -7` the log, restart → journal reports the
  torn tail truncated and seq continues. (`kill -9` alone rarely tears anything.) Then
  one power pull while logging.
- Mechanisms live after bring-up: F (SPSC ring), C (SCHED_FIFO), B (polling), D
  (storage log). E (supervisor) waits on Aaron's units.

## Aaron: open items (raise at next meeting)
- **SSH private key committed** (`raspberrypi_key`, added in 5c4d9d2, not in
  `.gitignore`). Deleting it isn't enough; it stays in history.
  - Generate a new key pair; replace the old public key in the Pi's
    `~/.ssh/authorized_keys`.
  - `git rm` the file and add it to `.gitignore`.
  - If the repo is public: purge history with `git filter-repo` (force-push, by hand).
- **Makefile: bare `make` builds nothing.** `-include` of `.d` files comes before
  `all:`, so the default goal becomes a `.o`. Fix: move `all:` above the `-include` or
  set `.DEFAULT_GOAL := all`.
- **Makefile: `make all` fails linking ctld.** `src/ctl/` has `.c` files but no
  `main.c`. Fix: only build a daemon whose `main.c` exists.
- **F13 `-O2`** before the RT loop runs on the Pi, or xruns may just be the `-O0` build.
- **systemd units** (audiod, analyzerd, rt-tune). analyzerd.service needs
  `StateDirectory=dspunit`. Needed for mechanism E and the C13 unplug check, not for the
  minimum checkpoint.
- **F9 `dspunit` user**: needed before running under systemd.
- **ctld `main.c`** (socket loop + param publish): needed for any processed-audio-out
  demo.

## Future work / known limits
- Coherence reads low at large delays (≈ ((N−d)/N)², e.g. 0.80 at 50 ms) because both
  windows cover the same span. Fix: delay analyzerd's own copy of Source
  (ProposedStructure §4), which comes with H(f).
- After checkpoint: H(f) smoothing, EQ solver, coefficient publishing.
- C17: Input 2 gain range is 46.8 dB (spec 50-60), so the mic channel is quiet;
  analyzerd's −50 dBFS level gate applies to Source only for this reason.
- Clean up `/dev/shm/dspunit-*` after any lab-box test run.
