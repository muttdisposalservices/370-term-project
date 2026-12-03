# M3 Checkpoint: next steps

Checkpoint needs (1) both sensors → real pipeline → real storage, (2) ≥1 menu mechanism.
Transcripts deferred to final submission.

**Status (2026-12-02):** audiod, analyzerd, storelog and `tools/storelog_dump.py` are
written and pass the lab-box battery. analyzerd → storage log was verified on the lab box
(2026-12-01) with a synthetic ring writer; that writer isn't in the repo. H(f) was added
2026-12-02 and passes the battery, but hasn't been re-run end to end through the ring.
The EQ solver and coefficient publishing were added 2026-12-02. They pass the battery and
a lab-box closed-loop run, with a scratch harness standing in for audiod (not in the repo).
Nothing has run on the Pi yet. `systemd/`, `ui/` and ctld's `main.c` don't exist.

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
  demo, and for H(f) and the EQ loop on the Pi. Until audiod unmutes, the mic hears no
  speaker.
- **Bypass is invisible to analyzerd (review).** analyzerd filters its copy of Source
  through the EQ it published, assuming audiod applies it. With ctld's bypass on, audiod
  skips the EQ, so the solver treats the missing EQ as a change in the room. The
  −12/+3 dB caps bound the damage, but the result is still wrong.
  - Proposed fix: audiod reports the bypass it applies in `status_block`, and analyzerd
    freezes the solver (and stops filtering) while bypass is on.
  - That changes the 80 B status layout ctld reads, so it needs Aaron's agreement.
- **Mic: AT2020 vs phantom power (review).** The mic is now an Audio-Technica AT2020 (may
  change). It is a condenser and needs +48 V. Components.md keeps +48 V off because the
  UMC202HD's phantom supply is shared with input 1, the desk line feed. Decide on one:
  - phantom on, after checking that the desk output tolerates it;
  - a dynamic mic;
  - an inline phantom supply on the mic lead only.
  - Either way, update Components.md and ProposedStructure §7.1. Those still describe a
    dynamic mic run at 50-60 dB of preamp gain. A condenser would also ease C17 (quiet
    mic channel).

## H(f) (2026-12-02)
- `analysis/xfer.{h,c}`: H1 = Sxy/Sxx, smoothed per bin (α = 1/32, ≈ 2.7 s). It is
  reduced to 19 exact third-octave bands, with edges 100·2^(b/3) Hz up to 8 kHz.
  - Band gain = coherent mic power / Source power.
  - Band coherence = coherent / total mic power.
  - Gains are absolute: they still include the mic response and preamp gain.
- analyzerd keeps 49152 frames of history. H compares System over the newest 32768 frames
  with Source delayed by the GCC-PHAT delay.
  - Updates only when the GCC-PHAT peak is ≥ 0.3.
  - The alignment is held. A move of more than 2 frames resets H.
- Same-span coherence bias, fixed by this: it was the Hann ρ², not ((N−d)/N)².
  - The real values are 0.75 at 50 ms and 0.32 at 100 ms.
  - The old "0.80 at 50 ms" was a 4-window reading, biased upward.
  - The log's coherence field now holds the aligned value. Payload stays v1.
- **H needs the processed output in the room.** audiod stays muted until ctld publishes,
  so on the Pi H waits for ctld `main.c`. For bring-up, split the desk feed to a powered
  speaker instead. The delay then leaves out audiod's latency.
- STATUS= shows the band gains relative to the trusted bands (coherence ≥ 0.5).

## EQ solver (2026-12-02)
- `analysis/eqsolve.{h,c}` (policy), `eqdesign.{h,c}` (biquads), `miccurve.{h,c}`
  (table). Details are in ProposedStructure §4.
- **Applied EQ:** analyzerd filters its own copy of Source through the EQ it published
  (flat after an audiod start). H then never contains the EQ, so there is no divide-out
  and no reset on publish.
- **Solver policy:**
  - warm-up of 64 H updates;
  - freeze below coherence 0.5, and no change with fewer than 10 trusted bands;
  - mic curve, then level removed by the coherence-weighted mean;
  - caps −12 / +3 dB;
  - 1 dB per band per publish, 0.25 dB deadband, at most one publish a second.
- **Design:** RBJ peaking filters, Q 2.87, interaction-matrix solve plus one correction
  pass. The 0.05 dB centre error and the ripple figures are in §4.
- **Lab-box closed loop** (scratch harness as audiod, synthetic room, 4× real time):
  within 0.3 dB of the target after 6 publishes, and republished immediately after a
  simulated audiod restart.
- **On the Pi it waits on ctld `main.c`.** The split-feed workaround for H plays raw
  Source, so the EQ loop can't close through it.
- STATUS= adds the solver state, the publish count and the applied band gains.

## Future work / known limits
- **Mic curve is flat (uncalibrated).** `miccurve.c` is all zeros for the AT2020. Fill
  it in from the published response, or measure it, before trusting the absolute shape.
- **analyzerd restart drops the correction.** A new analyzerd can't know what audiod is
  running, so it republishes flat and converges again: about 1 dB a second after its
  warm-up. Persisting the gains in the state dir would fix this.
- **Bypass is not seen by analyzerd.** See Aaron's open items.
- **Centre vs band:** the design matches the centres, but H reads power averages over the
  band. On a peaky room the residual is about the deadband (0.3 dB measured).
- Reverb longer than the 341 ms window lowers coherence and |H| a little at long-decay
  (bass) frequencies.
- The delay search covers the *total* delay, 0–100 ms. After the 6–8 ms output path,
  rooms up to about 92–94 ms of acoustic path (≈ 32 m) are supported.
  - Raising `AZ_MAX_LAG` works up to about 125 ms in practice. Beyond that, GCC-PHAT's
    same-span peak falls under the 0.3 gate at −6 dB SNR: measured 0.43 at 125 ms and
    0.28 at 150 ms (ProposedStructure §4).
- plan.md F5 estimated about 3 FFTs per analysis. It is now 5 (≈ 150 MFLOP/s). The Source EQ copy
  adds 19 biquads × 9 flops × 96000/s ≈ 16 MFLOP/s. The total is still well under 10%
  of a core.
- C17: Input 2 gain range is 46.8 dB (spec 50-60), so the mic channel is quiet;
  analyzerd's −50 dBFS level gate applies to Source only for this reason.
- Clean up `/dev/shm/dspunit-*` after any lab-box test run.
