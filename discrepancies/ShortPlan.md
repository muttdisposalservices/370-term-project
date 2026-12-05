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
- **Update (2026-12-03): Pi bring-up and most of the demo checklist are done**, with real
  evidence (see the dated notes under each item below). Mic phantom check is partially
  confirmed. Still missing before the full closed-loop demo: `ctld` (output stays muted
  without it, as designed), and the phantom check's own follow-up doc updates.
- **Update (2026-12-03, later): `ctld` is written.** `src/ctl/main.c` and `src/ctl/sock.c`
  exist: shm attach (status read, param publish), the socket accept/poll loop, `sd_notify`,
  and reattach on `-ESTALE`/a replaced segment. Unit-tested (`tests/test_sock.c`, real
  `AF_UNIX` sockets) and exercised end-to-end against a scratch audiod stand-in (status
  read, param publish/round-trip, a forced segment replace, a disconnecting ui client).
  `make`/`make test`/`make asan`/`make memcheck` all pass. Also done: `systemd/` unit
  files (`rt-tune`, `audiod`, `analyzerd`, `ctld`), and the mic phantom check's doc updates
  (Components.md, ProposedStructure.md §7.1). Not yet done: running the closed loop with
  `ctld` on the Pi itself (needs hardware), and re-measuring the AT2020's gain for C17.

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
  - **Partially confirmed (2026-12-03):** input 1's TRS tip→sleeve and ring→sleeve both
    measured ≈0V with +48V on -- isolated, as hoped. Phantom's actual presence on input 2
    wasn't measured directly at the XLR pins (no spare XLR cable on hand); confirmed
    functionally instead -- the AT2020 plugged into input 2 with +48V on produced a clear,
    responsive `sys` level in `storelog_dump.py` (rose from the ~-92 dBFS noise floor to
    real signal when driven), which wouldn't happen at all without phantom actually
    reaching the mic.
  - **RESOLVED (2026-12-03).** Doc updates done: Components.md's +48V line, the old "no
    phantom needed" power line, and the Connections entries for the mic and the desk feed
    (TRS) now match the AT2020 + phantom-on setup; ProposedStructure §7.1 no longer
    describes a dynamic mic; the extra USB current for phantom is noted under "VERIFY
    current draw".
  - **Still outstanding (hardware):** re-measure the mic level for C17.
- **Pi bring-up**
  - Build natively on audioPiCS370 (no aarch64 sysroot, F12): `make audiod analyzerd`.
    Bare `make` builds nothing (Makefile bug below).
  - **RESOLVED (2026-12-03).** Both the bare-`make` default-goal bug and `make all`'s
    ctld-link failure were found and fixed in the Makefile (see `resolved_issues.md`).
    Confirmed on real hardware (audioPiCS370, aarch64): bare `make` and
    `make audiod analyzerd` both build `audiod`/`analyzerd` cleanly against the real
    `-lasound`/`-lsystemd`, correctly skipping `ctld` (`src/ctl/main.c` still doesn't
    exist) instead of failing to link it.
  - `TMPDIR=/var/tmp make test`, so `test_storelog` runs on the SD card's ext4.
  - **RESOLVED (2026-12-03).** Ran on the Pi: all 22 test binaries pass, confirming
    today's `-O2` Makefile change (see F13 in `resolved_issues.md`) holds on aarch64 too,
    not just the dev machine.
  - Run `sudo audiod --device <card-ID>`, then `sudo analyzerd --log-dir <dir>`.
    - Both run as root until the units and the `dspunit` user exist. audiod needs
      RTPRIO 80 + memlock and creates root-only shm.
    - The card ID is the string from `/proc/asound/cards`; indices change across boots.
    - Without `--log-dir`, analyzerd uses `$STATE_DIRECTORY`; with neither it exits 1.
    - **RESOLVED (2026-12-03).** Card ID on this hardware is `U192k`
      (`hw:CARD=U192k`). Both daemons run cleanly; `audiod` locks capture/playback at the
      decided format (S32_LE, 96 kHz, 48-frame periods) and creates all four shm
      segments at mode 0600, matching the design exactly.
    - **Tip for next time:** run both inside `tmux` (`tmux new -d -s audiod "..."`) from
      the start. A dropped or idle-timed-out SSH session kills a bare foreground process
      (no SIGTERM/SIGINT handling for that case) -- cost real time twice tonight.
  - Afterwards: `sudo rm /dev/shm/dspunit-*`, or a later audiod run as `dspunit` exits 21.
  - **Update (2026-12-03, evening): first systemd-based bring-up, real hardware.**
    `make`/`make test` rebuilt clean on the Pi (now including `ctld`). Installed
    `dspunit` (`systemd-sysusers`), the udev rule, all four `systemd/*.service` units,
    then `sudo systemctl enable --now rt-tune audiod analyzerd ctld`.
    - **Confirmed working for the first time end-to-end:** the udev rule → device-unit →
      `BindsTo=`/`WantedBy=dev-umc202hd.device` chain (C13) actually works -- `audiod`
      sat correctly inactive while the UMC202HD was unplugged, then started on its own
      once it was plugged in and enumerated as card `U192k`, with no manual
      `systemctl start`. `rt-tune.service`, `analyzerd.service` and `ctld.service` all
      came up clean under systemd for the first time (previously only run manually,
      as root). `ctld` correctly attached to both shm blocks and published the default
      param state to `audiod` with no manual step.
    - **Makefile bug found and fixed:** the deploy instructions' `cp .../sysusers.d/*.conf
      /etc/sysusers.d/` fails with a confusing `Not a directory` error, because
      `/etc/sysusers.d/` doesn't exist by default on this Raspberry Pi OS Lite image (GNU
      `cp`'s error text for "copy one file into a nonexistent trailing-slash directory" is
      genuinely misleading). Fixed: `deploy` now also prints a `mkdir -p` for every
      destination directory before copying into it.
    - **New finding for Hazel, audiod:** across two `BindsTo=`-driven stop/restart
      cycles right after the interface was first plugged in (USB audio devices often
      enumerate in more than one step, which can flicker `dev-umc202hd.device`), `audiod`
      exited via the stall path (code 12, "RT thread stalled... 100ms") both times
      instead of a clean stop (code 0), right as systemd sent `SIGTERM`. Evidence is in
      the `journalctl -u audiod` output from tonight; worth checking whether the RT
      thread's drain-on-stop path can hang under a stop issued in quick succession after
      start.
    - **Not a bug, corrected my own mid-session misstep:** `/dev/umc202hd` never exists
      as an actual device node/symlink -- the udev rule's `ENV{SYSTEMD_ALIAS}` only names
      the systemd *device unit* (`dev-umc202hd.device`), it doesn't create a `/dev/`
      entry. That would need a separate `SYMLINK+=` rule action, which this rule
      intentionally doesn't have.
    - **Reconfirmed in practice, still open:** `ctld.sock`'s mode 0600 (owned by
      `dspunit`) refused a connection from a different local login, exactly the
      ui-access question flagged as unresolved when `ctld.service` was written -- `ui/`
      doesn't exist yet, so still nothing to decide here tonight.
    - **Still outstanding:** confirm `audiod` stays up for a sustained run under systemd
      (not just a few minutes) and collect the full demo-checklist evidence
      (`storelog_dump.py`, `ps` RT-thread check, EQ convergence) with the daemons
      systemd-managed rather than run by hand.
  - **Update (2026-12-04): real `ctld` bug found and fixed.** With `audiod` genuinely
    restarting in place (same shm object, new gen -- `shm_seg_replaced` sees no
    difference) and no `SET_*` ever issued afterward, `ctld` had no mechanism to notice:
    `tbuf_publish` is the only place `-ESTALE` surfaces, and it's only called when
    `need_publish` is already true, which nothing sets again once the first publish
    succeeds. `audiod` sat muted (`mute_reason=4`, `MUTE_WAIT_PARAMS`) indefinitely after
    a restart. **Fixed:** `ctld` now forces a republish attempt at least once a second
    regardless of whether anything changed, so a restarted `audiod` gets noticed and
    fully republished to automatically, with no `SET_*` needed. Verified with a targeted
    smoke test (same-object restart, zero `SET_*` issued, confirms the new audiod
    instance receives a fresh param within ~1s) before shipping to the Pi; confirmed
    building and passing `make test` on the Pi itself too.
  - **Update (2026-12-04): the `ENXIO` mystery resolved, not a bug.** `audiod` kept
    failing `hw_params` negotiation with `ENXIO` on restart -- turned out the UMC202HD
    was simply unplugged each time (Aaron leaves it disconnected between sessions).
    Checked and ruled out first: a stale tmux session (none existed) and anything else
    holding `/dev/snd/*` (nothing was). With the interface actually plugged in, `audiod`
    negotiated cleanly on the first try. No code issue.
  - **CONFIRMED (2026-12-04): the Pi's power budget doesn't hold under full system load
    with the UMC202HD attached.** With `audiod`+`analyzerd`+`ctld` all running together
    under systemd for the first time (heavier sustained load, more active cooling, than
    any earlier single-daemon session), the Pi repeatedly browned out and rebooted
    whenever the UMC202HD was attached -- confirmed via the official 27W/5.1V supply (not
    a weak/third-party one), fan spin-up and LED behavior consistent with undervoltage
    right before each reboot, independent of whether a display was even attached.
    Isolated step by step: +48V phantom off made it less frequent, not fixed; unplugging
    the UMC202HD entirely made the Pi fully stable with nothing else attached. Doc'd in
    Components.md's Power section. **Next step, not done tonight:** put the UMC202HD on
    a powered USB hub (the fallback that section already anticipated) before attempting
    the full closed-loop demo again -- the demo specifically needs all three daemons
    *and* the interface attached at once, which is exactly the combination that fails.
- **Demo checklist**
  - Drive the desk and the mic separately. `storelog_dump.py --follow` shows Source and
    System levels responding to each, plus a plausible delay.
    - **RESOLVED (2026-12-03).** Confirmed independently: `sys` rose from the ~-92 dBFS
      floor to -10 to -27 dBFS driving the mic; `src` rose from the ~-85/-91 dBFS floor to
      -54 to -79 dBFS driving a line source into input 1 -- each with the other channel
      staying flat. "Plausible delay": one window incidentally produced a real GCC-PHAT
      estimate (~3.96 ms) from acoustic coupling between the two sources in the room, not
      a controlled measurement. **New finding, not yet investigated:** that same record
      showed `coh: nan` alongside the non-NaN `delay` -- see the note under Hazel's
      `analysis/xfer.c`/`summary.c` below.
  - `ps -o psr,rtprio,cls`: the audiod RT thread is on PSR 3, RTPRIO 80, FF.
    - **RESOLVED (2026-12-03).** Confirmed exactly via
      `ps -eLo pid,tid,psr,rtprio,cls,comm`: RT thread `psr 3, rtprio 80, FF`; the
      non-RT/watchdog thread sits at `SCHED_OTHER` (`TS`) with no fixed affinity, as
      designed.
  - Mechanism D: stop analyzerd, `truncate -s -7` the log, restart. The journal reports
    the torn tail truncated and seq continues. (`kill -9` rarely tears anything.) Then
    one power pull while logging.
    - **RESOLVED (2026-12-03), both halves, on real disk.** `truncate -s -7` correctly
      produced a 73-byte torn-tail report (the fixed 80-byte record format means 7
      missing bytes invalidates the whole trailing record), and the restart recovered
      cleanly with the sequence continuing from the right point. A genuine hard power
      pull (physical plug cut, no shutdown command or button involved) showed the same:
      data survived intact, ending clean on a record boundary, sequence continuing with
      no gap. **Caveat for future runs: `/tmp` on this Pi is `tmpfs`** (RAM-backed) --
      any storelog test needs `--log-dir` pointed at real disk (e.g. `/var/tmp/...`) or a
      power-loss test is meaningless (the file would just vanish, not show recovery).
  - Live mechanisms: F (SPSC ring), C (SCHED_FIFO), B (polling), D (storage log). E
    waits on the units.
  - Expected: audiod output muted (no ctld; C11 fail-safe), so STATUS shows the EQ
    "warming up" throughout.
    - **Confirmed (2026-12-03).** `audiod` ran muted the entire session (no `ctld`), as
      designed -- raw `src`/`sys` levels still flowed into the ring/log the whole time
      despite the output staying silent.
- **Evidence to send Hazel** (no fixes from a verbal description):
  - build and `make test` output;
  - audiod and analyzerd stderr, including the STATUS lines;
  - `storelog_dump.py --follow` while driving each input;
  - the `ps` line;
  - on any xrun, bad exit or crash: `dmesg` and `/proc/asound/cards`.

### Urgent, not checkpoint
- **SSH private key committed** (`raspberrypi_key`, 5c4d9d2). **RESOLVED (2026-12-03),
  including history.** Never actually trusted on the Pi. `git rm`'d + added key patterns
  to `.gitignore`. **Decided: no history purge.** It was never a live credential, so a
  `filter-repo` + force-push buys nothing worth the disruption (rewriting published
  history, every collaborator re-cloning). Left in history as-is.
- **Hazel's access:** department machines, not a personal one -- using password auth for
  now (matches current Pi state; key-only isn't deployed yet). Revisit before final demo.

### Next
- **RESOLVED (2026-12-03).** `systemd units` (audiod, analyzerd, rt-tune, ctld) written
  in `systemd/`. `analyzerd.service` has `StateDirectory=dspunit`. Not yet run on the Pi
  (needs `make deploy` + the install steps it prints).
- **RESOLVED (2026-12-02).** F9 `dspunit` user: `os/sysusers.d/dspunit.conf`.
- **RESOLVED (2026-12-03).** ctld `main.c` (socket loop + param publish). Still needs a
  real run on the Pi with audiod/analyzerd to confirm the mic actually hears the speaker
  and the EQ loop closes there, not just on the dev machine against a stub.
- **AGREED (2026-12-03).** Bypass is invisible to analyzerd: with bypass on, audiod skips
  the EQ, but analyzerd still assumes it's applied and "corrects" the room. The −12/+3 dB
  caps bound the error, but the fix is agreed: audiod reports bypass in `status_block`;
  analyzerd freezes the solver while it's on. Also agreed: once that field exists, ctld's
  `METERS` line should surface it too (`ctld_proto_fmt_meters`/`ctldproto.h`'s wire format),
  not just the raw status read. Hazel implements the audiod/analyzerd side (below); the
  `ctld`-side wire-format change is Aaron's, once the `status_block` field lands (changing
  the shared `src/common/status.h` layout isn't ctld's to do alone).

---

## Hazel

### Checkpoint
- Triage the Pi evidence and fix audiod, analyzerd or tools as it shows. No other
  checkpoint software is outstanding.

### Next (no hardware needed)
- **New finding (2026-12-03), not yet investigated:** a real Pi bring-up run captured an
  `analyzerd` summary record with a valid (non-NaN) GCC-PHAT `delay` (~3.96 ms) but
  `coh` reported as `nan` in that same record. Worth checking in `analysis/xfer.c`/
  `summary.c` for whether coherence can legitimately be unset on a freshly-valid hop, or
  if this is a real bug.
- **Mic curve:** `analysis/miccurve.c` is all zeros. Fill it in from the AT2020's published
  response.
- **Keep EQ gains across an analyzerd restart.** A new analyzerd republishes flat and
  re-converges at about 1 dB/s after warm-up. Fix: persist the gains in the state dir.
- **Bypass, audiod + analyzerd side.** Aaron agreed to the status-layout change
  (2026-12-03, above): add a bypass field to `status_block`; freeze the solver while it's
  on. Unblocked -- ready to implement.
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
