# M3 Checkpoint: next steps

**Checkpoint:** (1) both sensors → real pipeline → real storage; (2) ≥1 menu mechanism.
Transcripts deferred to final submission.

**Status (2026-12-02)**
- Written and passing the lab-box battery: audiod, analyzerd (levels, delay, storage log,
  H(f), EQ solver), storelog, `tools/storelog_dump.py`.
- Lab-box end-to-end run through the real ring and coeff block, with a scratch audiod
  stand-in (not in the repo).
- Not run on the Pi yet. Missing: `systemd/`, `ui/`, ctld `main.c`.
- **All hardware (Pi, interface, AT2020 mic) is with Aaron.** Hazel can't reach the Pi:
  Aaron runs every hardware step and sends back evidence.

**Checkpoint path, in order**
1. Aaron: mic phantom check.
2. Aaron: Pi bring-up.
3. Aaron: demo checklist; send the evidence.
4. Hazel: fix whatever the evidence shows.

---

## Aaron

### Blocks the checkpoint
- **Mic phantom check.** The AT2020 is a condenser: no +48 V means almost no System
  signal. Components.md has +48 V off because phantom is shared with input 1 (the desk
  feed). On most combo jacks phantom reaches only the XLR pins; unconfirmed for the
  UMC202HD.
  - Meter test (no Pi needed): +48 V on, input 1 empty.
    - Input 1's 1/4" tip→sleeve and ring→sleeve: ≈ 0 V means isolated.
    - XLR pins 2 and 3 → pin 1: ≈ 48 V confirms phantom is on.
  - The desk feed must enter on TRS, not XLR (use a balanced TRS-TRS cable).
  - Isolated → phantom on, docs only. Not isolated → check the desk manual's phantom
    tolerance, or use an inline phantom supply on the mic lead. A new interface means
    re-measuring everything in Components.md.
  - Then update docs:
    - Components.md: the +48V line, the "no phantom needed" power line, and the
      Connections entries for the mic and the desk feed (TRS).
    - ProposedStructure §7.1: still describes a dynamic mic at 50–60 dB of gain.
    - Note the extra USB current under "VERIFY current draw".
    - Re-measure the mic level for C17.
- **Pi bring-up**
  - Build natively on audioPiCS370 (no aarch64 sysroot, F12): `make audiod analyzerd`.
    Bare `make` builds nothing (Makefile bug below).
  - `TMPDIR=/var/tmp make test`, so `test_storelog` runs on the SD card's ext4.
  - Run `sudo audiod --device <card-ID>`, then `sudo analyzerd --log-dir <dir>`.
    - Both run as root until the units and the `dspunit` user exist. audiod needs
      RTPRIO 80 + memlock and creates root-only shm.
    - The card ID is the string from `/proc/asound/cards`; indices change across boots.
    - Without `--log-dir`, analyzerd uses `$STATE_DIRECTORY`; with neither it exits 1.
  - Afterwards: `sudo rm /dev/shm/dspunit-*`, or a later audiod run as `dspunit` exits 21.
- **Demo checklist**
  - Drive the desk and the mic separately. `storelog_dump.py --follow` shows Source and
    System levels responding to each, plus a plausible delay.
  - `ps -o psr,rtprio,cls`: the audiod RT thread is on PSR 3, RTPRIO 80, FF.
  - Mechanism D: stop analyzerd, `truncate -s -7` the log, restart. The journal reports
    the torn tail truncated and seq continues. (`kill -9` rarely tears anything.) Then
    one power pull while logging.
  - Live mechanisms: F (SPSC ring), C (SCHED_FIFO), B (polling), D (storage log). E
    waits on the units.
  - Expected: audiod output muted (no ctld; C11 fail-safe), so STATUS shows the EQ
    "warming up" throughout.
- **Evidence to send Hazel** (no fixes from a verbal description):
  - build and `make test` output;
  - audiod and analyzerd stderr, including the STATUS lines;
  - `storelog_dump.py --follow` while driving each input;
  - the `ps` line;
  - on any xrun, bad exit or crash: `dmesg` and `/proc/asound/cards`.

### Urgent, not checkpoint
- **SSH private key committed** (`raspberrypi_key`, 5c4d9d2). It stays in history.
  - Generate a new key pair and replace the public key in the Pi's `authorized_keys`.
  - `git rm` the file and add it to `.gitignore`.
  - If the repo is public: `git filter-repo`, then force-push by hand.

### Next
- **Makefile: bare `make` builds nothing.** The `-include` of the `.d` files comes before
  `all:`. Move `all:` up or set `.DEFAULT_GOAL := all`.
- **Makefile: `make all` fails linking ctld** (no `main.c`). Only build daemons whose
  `main.c` exists.
- **F13 `-O2`.** The build has no `-O` flag, so it is `-O0` and xruns may just come from
  that.
- **systemd units** (audiod, analyzerd, rt-tune). analyzerd.service needs
  `StateDirectory=dspunit`. Needed for mechanism E and C13.
- **F9 `dspunit` user**, before running under systemd.
- **ctld `main.c`** (socket loop + param publish). Without it audiod stays muted, so the
  mic never hears the speaker: no processed-audio demo, no H(f) and no EQ loop on the Pi.
- **Review: bypass is invisible to analyzerd.** With bypass on, audiod skips the EQ, but
  analyzerd still assumes it's applied and "corrects" the room. The −12/+3 dB caps bound
  the error.
  - Proposed fix: audiod reports bypass in `status_block`; analyzerd freezes the solver
    while it's on.
  - This changes the 80 B status layout ctld reads, so it needs Aaron's agreement.

---

## Hazel

### Checkpoint
- Triage the Pi evidence and fix audiod, analyzerd or tools as it shows. No other
  checkpoint software is outstanding.

### Next (no hardware needed)
- **Mic curve:** `analysis/miccurve.c` is all zeros. Fill it in from the AT2020's published
  response.
- **Keep EQ gains across an analyzerd restart.** A new analyzerd republishes flat and
  re-converges at about 1 dB/s after warm-up. Fix: persist the gains in the state dir.
- **Bypass, audiod + analyzerd side**, after Aaron agrees to the status-layout change.
- **`ui/`**: ungraded but needed.
- **Ring writer tool (optional):** move the scratch audiod stand-in into `tools/`, so
  the lab-box end-to-end run can be repeated.

---

## Reference: done 2026-12-02 (details in ProposedStructure §4)
- **H(f)** (`analysis/xfer.{h,c}`): H1 = Sxy/Sxx, smoothed (α = 1/32), in 19 third-octave
  bands from 100 Hz to 8 kHz.
  - Gains are absolute: they include the mic response and preamp gain.
  - Updates only when the GCC-PHAT peak is ≥ 0.3; a delay move > 2 frames resets H.
  - The log's coherence field holds the aligned value (payload still v1).
  - For a bring-up test of H, split the desk feed to a powered speaker. The measured
    delay then leaves out audiod's latency, and the EQ loop can't close.
- **EQ solver** (`eqsolve`, `eqdesign`, `miccurve`):
  - analyzerd filters its copy of Source through the EQ it published, so H never contains
    the EQ.
  - Waits for 64 H updates; skips bands with coherence < 0.5; needs ≥ 10 trusted bands.
  - Caps −12/+3 dB; moves 1 dB per band per publish, 0.25 dB deadband, ≤ 1 publish/s.
  - Filters: RBJ peaking, Q 2.87, interaction-matrix solve.
  - Lab-box closed loop: within 0.3 dB after 6 publishes; republished at once after an
    audiod restart.
- **STATUS=** shows the band gains, the solver state, the publish count and the applied
  gains.

## Known limits
- Centre vs band: the residual is about the deadband (0.3 dB measured) on a peaky room.
- Reverb longer than the 341 ms window lowers coherence and |H| in the bass.
- The delay search covers 0–100 ms total, so rooms up to about 32 m.
  - `AZ_MAX_LAG` can go to about 125 ms. At 150 ms the GCC-PHAT peak (0.28) falls under
    the 0.3 gate.
- CPU: 5 FFTs per analysis (≈ 150 MFLOP/s) plus the Source EQ copy (≈ 16 MFLOP/s). Well
  under 10% of a core.
- C17: input 2's gain range is 46.8 dB (spec 50–60). The −50 dBFS level gate applies to
  Source only. Recheck with the AT2020.
- Clean `/dev/shm/dspunit-*` after any lab-box run.
