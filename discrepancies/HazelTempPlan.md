# Checkpoint readiness: what Hazel has to do next

## Context
Checkpoint demo requires: **(1)** both sensors flowing through the real pipeline into real
storage; **(2)** at least one menu mechanism working. (Transcripts: deferred to final
submission, per Hazel.)

State of the tree (2026-12-01, after steps 1-3):
- **Done and tested:** every pure building block in `src/common/` (ring, tbuf, seqlock,
  shm, fft, biquad, limiter, mutegate, pace, pcmfmt, stall, status, param, storelog) plus
  ctld's pure protocol/state (`src/ctl/ctldproto.*`, `ctldstate.*`) and analyzerd's
  estimator and summary (`analysis/gccphat.*`, `summary.*`). Hardware checks H1, H3, C16,
  F1, F11, F14, H4 and the udev rule are resolved with real evidence.
- **Written, lab-box only:** audiod (`src/audio/main.c`, step 1; it links, but is
  unverified on the Pi), analyzerd (`analysis/main.c`, step 3; verified end to end on the
  lab box against a synthetic ring writer) and `tools/storelog_dump.py`.
- **Empty:** `systemd/`, `ui/`. ctld has no `main.c`.

**Gap vs. checkpoint:** only step 4 (bring-up on the Pi) is left on Hazel's side.
audiod → ring → analyzerd → storage log has run end to end on the lab box with a stand-in
writer, but not yet with audiod and the UMC202HD. Mechanism F (the SPSC ring) becomes a
live demo once audiod → analyzerd runs on the Pi.

## Critical path (Hazel). Each step gets its own plan/approval, per CLAUDE.md
Order is strict: each step needs the one before it to demo anything.

### 1. audiod `main.c`: checkpoint slice (`src/audio/`)
**Status (2026-12-01): written and builds; unverified on the Pi.** `src/audio/main.c`,
`src/audio/audiod_exit.h`. Lab box: build and battery pass. Everything past PCM open
still needs the Pi.

Glue only. All logic is in tested `src/common/` modules. Build the minimal slice that
gets both channels into the ring:
- exit-code header (plan.md F10 table), plus `AUDIOD_RELOCK_MAX` = 5 (F10 never set
  N; now recorded in plan.md);
- segment create/repair for ring + status + coeff + param (`shm.h`, plan.md C12). Status
  is created first so the previous gen can be read. Ring shape is now
  `SHM_RING_CAP_FRAMES`/`SHM_RING_FRAME_SIZE` in `shm.h`, so analyzerd uses the same values;
- PCM open + hw/sw_params negotiation: 96 kHz, 48 frames, S32_LE, stop/start thresholds
  (plan.md C14-C16; `pcmfmt.h`);
- capture-then-playback start + coupled relock (plan.md C4; H3 says no settle wait);
- RT thread: self-pin core 3, SCHED_FIFO 80, exit 22 (C5). `mlockall` moved to main,
  before `pthread_create`, with a 256 KiB RT stack: `MCL_FUTURE` would otherwise lock
  glibc's 8 MiB default stack;
- RT loop: `pace` → `pcmfmt` → **`ring` push of raw L/R** → `tbuf_consumer_poll` →
  `biquad` → `limiter` → `mutegate` → playback → `seqlock` status write (plan.md F1).
  Reordered so the ring push goes first and nothing later affects it, and so a new block
  applies in the same period. Playback waits up to one period for buffer room before
  counting an xrun, since the USB playback position moves in chunks;
- watchdog thread (main): `stall`, `_exit(12)`, `READY=1`/`WATCHDOG=1` (F2). It also
  does all logging and handles SIGTERM/SIGINT: the RT thread plays 2 periods of silence,
  drops both PCMs, and audiod exits 0. This is added because the original list had no
  clean-stop path;
- `--device` is required. Card indices aren't stable across boots, so pick the card-ID
  string from `/proc/asound/cards` on the Pi.

Output stays **muted** until ctld publishes a param block (C11). That's the fail-safe,
and it's fine for the checkpoint, since capture → ring doesn't depend on it.
Smoke test on the lab box: ~~hw:0 should exit 20 at negotiation~~. Done: it exits 1 at
capture open (EACCES: not in `audio`, and `ulimit -r` is 0). Segment sizes and gen
prev + 1 on rerun are confirmed. Remove `/dev/shm/dspunit-*` after test runs.

### 2. Storage log: new pure module (claims mechanism D)
**Status (2026-12-01): module done and tested on the lab box** (battery clean, 7/7
mutants caught). Design and rationale: plan.md "Mechanism D". Files:
`src/common/storelog.{h,c}`, `tests/test_storelog.c`, `tools/storelog_dump.py`.

Changes from the first draft, after review:
- **`src/common/`, not `analysis/`.** F4 fixed only the test link. Any analysis/*.c
  without a main.c still breaks `make`.
- **Corruption rule:** truncate only a tail of at most one maximum-size record (a crash
  can't tear more). Bigger damage is media corruption: quarantine the file as
  `.corrupt-<seq>-<n>` and continue seq in a new file.
- **Writer undo:** a failed append truncates back to the last good record.
- **Rate:** analyzerd writes 1 aggregated record/s, not one per hop. Per-hop logging
  would be ≈ 11.7 `fdatasync`/s, ~15 GB/day of SD writes, with analysis stalls.
- `flock` single writer, directory fsync, and our own CRC-32 (no zlib).

Left for step 3: the payload v1 (`u16 version`; REALTIME and MONOTONIC ns; hops
aggregated; Source and System mean RMS and max peak; delay; mean coherence; ring drop
delta) and the 1 Hz writer. The dir is `--log-dir`, else `$STATE_DIRECTORY` (needs
`StateDirectory=dspunit` in Aaron's analyzerd.service).

### 3. analyzerd `main.c` + GCC-PHAT (`analysis/`)
**Status (2026-12-01): written and tested on the lab box; unverified on the Pi.** Files:
`analysis/{main.c,analyzerd_exit.h,gccphat.*,summary.*}`, `tests/test_gccphat.c`,
`tests/test_summary.c`, plus payload v1 decoding in `tools/storelog_dump.py`. The
battery is clean, and 13/13 mutants were caught.
- **Estimator:** GCC-PHAT on exponentially smoothed Sxx/Syy/Sxy (α = 1/8, ≈ 0.7 s),
  limited to the trusted 100 Hz-8 kHz band. It searches lags 0-9600 (100 ms) with
  parabolic sub-frame interpolation. Coherence comes from the same smoothed state, since
  coherence over one window is always 1.
- **Gate:** an estimate needs Source RMS ≥ −50 dBFS over the hop. System isn't gated
  (C17: the mic is quiet).
- **Resets:** `-EPIPE` resets the window only. `-ESTALE` and a new segment also reset the
  estimator, since an audiod restart can change the output latency.
- **Log dir:** with no `--log-dir` and no `$STATE_DIRECTORY`, it exits 1 (usage). It's
  config, like audiod's `--device`.
- **Payload v1** is 60 bytes; the layout is in `analysis/summary.h`.
- **Known limitation:** the two windows cover the same time span, so coherence is biased
  down by about ((N−d)/N)². For example, it reads 0.80 at 50 ms. Delaying our own copy of
  Source (ProposedStructure §4) fixes that, and comes with H(f).
- **Lab-box evidence:** a synthetic writer (System = 0.05 × Source delayed 480, then 960
  frames) logged delays of 5.00 and 10.00 ms at coherence 0.99-1.00, with System 26 dB
  below Source. The writer's restart logged ESTALE. A 2 s SIGSTOP logged 200416 dropped
  frames, and records resumed with no burst. `truncate -s -7` followed by a restart logged
  "73 torn-tail bytes truncated", and seq continued.

Original plan:
- Attach the ring (retry on `-ENOENT`/`-EAGAIN`, exit 21 on `-EACCES`; plan.md F10),
  SCHED_OTHER core 2 (F6), sd_notify.
- Per hop (8192 frames): `ring_read` the new frames into analyzerd's own sliding
  32768-frame window (`ring_read` consumes, so the window is analyzerd's to keep; reset
  it on `-EPIPE`/`-ESTALE`). Compute levels for both channels and run **GCC-PHAT delay
  estimation** on `fft.c` (graded intelligence), then fold the hop into the current
  1-second aggregate.
- Once a second: append one storage-log record (payload v1, step 2) and reset the
  aggregate. If the log can't be opened or an append fails, keep analysing, count it, log
  it at a limited rate and retry the open (plan.md Mechanism D). Never exit over storage.
- `analysis/main.c` must land in the same change as the first other `analysis/*.c`
  (GCC-PHAT), or the link breaks.
- H(f) smoothing, the EQ solver and coefficient publishing can follow the checkpoint.
  The checkpoint only needs sensors → pipeline → storage.

### 4. Bring-up on the Pi
- No aarch64 sysroot (F12), so clone/rsync the tree to audioPiCS370 and run `make` natively.
- Run `audiod` then `analyzerd` by hand (or under Aaron's units if they've landed), feed the
  desk and the mic, and show the log growing with live levels on both channels plus a
  plausible delay.
- By hand, both daemons run with sudo until the units and the `dspunit` user (F9) exist.
  audiod needs RTPRIO 80 and memlock. Its segments are then root-owned 0600, so analyzerd
  must be root too. Afterwards, `sudo rm /dev/shm/dspunit-*`, or audiod running as
  `dspunit` later exits 21.

## Aaron-side dependencies (raise at the next meeting)
- **Security: an SSH private key is committed.** `raspberrypi_key` (repo root, an OpenSSH
  private key, added in 5c4d9d2) is tracked in git, and nothing in `.gitignore` covers
  it. If the GitHub repo is or becomes public, or a clone is shared, anyone who has it can
  log in to the Pi. Deleting the file in a new commit isn't enough, because the key stays
  in history. Fix:
  - generate a new key pair and replace the old public key in the Pi's
    `~/.ssh/authorized_keys`, so the leaked key stops working;
  - remove the file from the tree and add it to `.gitignore`;
  - if the repo is public, purge it from history (`git filter-repo`), since that's a
    force-push, which only Aaron or Hazel does by hand.

  Found 2026-12-01.
- **Makefile bug: bare `make` builds nothing.** The `-include` of the `.d` files comes
  before `all:`, so the default goal becomes the first rule in a dependency file
  (`make -p` shows `.DEFAULT_GOAL := build/native/obj/src/audio/main.o`). Bare `make`
  passes without checking that any daemon links. Fix: move `all:` above the
  `-include`, or set `.DEFAULT_GOAL := all`. Found 2026-12-01.
- **Makefile bug: `make all` fails linking ctld.** `src/ctl/` has `ctldproto.c` and
  `ctldstate.c` but no `main.c`, so ctld is linked with no `main()`. It's the same trap
  F4 left for analysis/. Fix: build a daemon only when its `main.c` exists, not when its
  directory has any `.c`. Found 2026-12-01. Until both bugs are fixed, Hazel verifies with
  `make audiod analyzerd` plus the battery.
- **systemd units** (audiod/analyzerd/rt-tune, + `StateDirectory=dspunit` in
  analyzerd.service for the storage log). These are needed to
  demo mechanism E and the C13 unplug check. They aren't needed for the minimum checkpoint.
- **ctld `main.c`**: socket loop + param publish. Without it, audiod output stays muted.
  It's needed for any "processed audio out" demo.
- **F13 `-O2`**: add it before the RT loop runs on the Pi. Otherwise any xruns may come
  from the `-O0` build, not the design.
- **F9 `dspunit` user**: needed before running under systemd.
- C17: Input 2's measured gain range is 46.8 dB, short of the 50-60 dB spec. The mic
  channel will be quiet, so set the analyzer's level gate with that in mind.

## Menu mechanisms at checkpoint
| Mech | Status after steps 1-4 |
|---|---|
| F: SPSC ring | live, audiod → analyzerd (already tested) |
| C: SCHED_FIFO RT | live in audiod (check with `ps -o psr,rtprio,cls`) |
| B: polling | live in audiod's pace loop |
| D: crash-consistent storage | live via the storage log (scripted tail tear / pull power, then recover) |
| E: supervisor | waits on Aaron's units |

## Verification (each step)
- Lab box: `make audiod`, plus `make analyzerd` once step 3 lands (not bare `make` until
  Aaron's Makefile bugs are fixed), then `make test`, `make asan`, `make memcheck` (the `battery` skill), with output
  shown, and no test weakened.
- Pi, before the demo: `TMPDIR=/var/tmp make test`, so `test_storelog` runs against the
  SD card's ext4 even if the Pi's `/tmp` is tmpfs.
- Pi demo: `audiod` + `analyzerd` running. A log record dump shows non-zero Source and
  System levels that respond when each input is driven alone. Stop analyzerd,
  `truncate -s -7` the log, and restart: the journal reports the torn tail truncated, and
  `tools/storelog_dump.py` shows seq continuing. (`kill -9` alone rarely tears anything,
  because the page cache keeps completed writes.) Then do one power pull while logging.
  `ps` confirms the audiod RT thread is on PSR 3, RTPRIO 80, FF.
