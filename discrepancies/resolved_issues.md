# Resolved issues (moved from issues.md, 2026-10-28)

History only. Nothing here needs action.
- **Sections A, B and E** were fixed in 0cc5520 ("fix issues A B E and part of C") and
  c882d91 ("fix c5-c7 issues"). This was checked by re-grepping each stale phrase across
  ProposedStructure.md, rework.md, Components.md and both SVGs; only the corrected
  wording remains.
- **C1-C7** were decided. Their original text is kept below. The decisions are restated
  as plan entries in [plan.md](plan.md), and the hardware checks they leave behind are
  tracked in [issues.md](issues.md).
- **C8** was decided and implemented on 2026-10-29. Aaron's ctld-side review closed
  2026-11-28; see the C8 entry below.
- **C9** was decided and implemented on 2026-10-29. Only Hazel's daemons use the ring, so
  nothing is left in issues.md.
- **C10** was decided and implemented on 2026-10-29. Aaron's ctld-side review closed
  2026-11-28; see the C10 entry below.
- **C11** was decided on 2026-10-29. The decision is restated as a plan entry in
  [plan.md](plan.md); Aaron's ctld-side review closed 2026-11-28, see the C11 entry
  below.
- **C12** was decided and implemented on 2026-10-29. It also decided F8, which is restated
  in plan.md. Aaron's ctld-side review is tracked in issues.md.
- **Hazel's stale-text items** (issues.md §7) were fixed on 2026-10-29. Aaron's stale-text
  items are still tracked in issues.md.
- **The audiod and systemd items** (C13-C16, F1, F2, F9-F11 and D2) were decided on
  2026-10-29, restated in plan.md. C15, F2 and D2 are fully closed. Aaron's hardware
  checks for C16, F1 and F11 (the rt-tune.sh fix) were resolved on hardware on
  2026-10-29/30 and are also fully closed; the unplug check in C13 and C14's pop check
  are still tracked in issues.md. analyzerd's F10 codes followed the same day.
- **F5** was decided and implemented on 2026-10-29. It's restated in plan.md. The `-lm`
  note it leaves for Aaron (F4) was resolved the same day; fully closed.
- **F6** was decided on 2026-10-29. It's restated in plan.md and is fully closed.
- **F7** was closed on 2026-10-29: CLAUDE.md's Ownership section lists systemd under
  Hazel.
- **D4** and the dsp-architecture.png re-export were fixed on 2026-10-29. Fully closed.
- **H1, H3 and H4** (hardware checks split from F3) were resolved on hardware on
  2026-10-29/30. H2 is still open, tracked in issues.md.
- **F14** (RT throttling vs. the busy-polling RT thread) was resolved on hardware on
  2026-10-29. Fully closed, with a reopen-if-the-soak-shows-it caveat.
- **Aaron's OsOutline.md stale-text item** (issues.md §7) was fixed on 2026-10-29.
- **F13** (unoptimised `-O0` builds) was resolved 2026-12-02: `-O2` added to `CFLAGS`
  (Makefile), keeping `-g` and deliberately not adding `-ffast-math` (the biquads/limiter
  depend on IEEE float behaviour). Verified on real Linux (WSL): `make`/`make all` build
  cleanly, and `make test`, `make asan` and `make memcheck` all pass with no new
  `-Werror` warnings from turning optimisation on.
- **F9's user-creation half** was resolved 2026-12-02: `os/sysusers.d/dspunit.conf`
  creates `dspunit` as a system user (`systemd-sysusers --dry-run` confirmed UID/GID 986,
  under 1000), no login shell. `Makefile`'s `deploy` target prints the install step before
  `daemon-reload`. F9's `[HW CHECK]` half (the `EPERM`/`CONFIG_RT_GROUP_SCHED` check) is
  still open in issues.md.
- **Two real Makefile bugs, found and fixed 2026-12-02** (not previously tracked as
  issues, found by actually running `mingw32-make`/WSL `make` against the file):
  - Bare `make` built the wrong thing: `-include`-ing the `.d` dependency files (needed
    before the pattern rules) put a real target from a `.d` file ahead of `all:` in
    parse order, silently hijacking GNU Make's default-goal selection. Fixed with
    `.DEFAULT_GOAL := all`.
  - `make all` would fail linking `ctld`: the `ifneq ($(strip $(CTLD_OWN)),)` guard only
    checked that *some* `.c` file existed in `src/ctl/`, not that `main.c` did, so it
    queued up a link with no `main()` as soon as `ctldproto.c`/`ctldstate.c` landed.
    Fixed by checking `$(wildcard src/ctl/main.c)` (and the matching audiod/analyzerd
    checks, for consistency) instead.
- **F10 (ctld codes)** closed 2026-12-05: `ctld_exit.h` and `ctld.service` match the
  shared scheme. See the F10 entry below.
- **Pi bring-up, 2026-12-03** (summary of the dated notes formerly in `ShortPlan.md`):
  - The `-O2`/Makefile fixes above were additionally confirmed on real hardware
    (audioPiCS370, aarch64), not just WSL: `make`/`make audiod analyzerd` build cleanly
    against the real `-lasound`/`-lsystemd`, and all 22 tests pass under
    `TMPDIR=/var/tmp make test`.
  - `audiod`'s RT thread confirmed via `ps -eLo pid,tid,psr,rtprio,cls,comm`: `psr 3`,
    `rtprio 80`, class `FF`, matching `ProposedStructure.md` §2's self-pinning design
    exactly; the non-RT/watchdog thread sits at `SCHED_OTHER` with no fixed affinity.
  - Mechanism D (the crash-consistency storage log) confirmed twice on real disk: a
    simulated torn write (`truncate -s -7`, correctly reported and recovered as a 73-byte
    torn tail) and a genuine hard power pull (data survived intact, clean record
    boundary, sequence continued with no gap). Caveat recorded in `ShortPlan.md`: `/tmp`
    on this Pi is `tmpfs`, so any power-loss test needs the log on real disk (e.g.
    `/var/tmp/...`) to mean anything.
  - Both sensors (desk line input, mic) confirmed responding independently via
    `storelog_dump.py`, with real level data. A `coh: nan` alongside a valid `delay` in
    one record is flagged as a new, not-yet-investigated finding for Hazel in
    `ShortPlan.md`.
  - Mic phantom check partially confirmed: input 1 isolation measured directly (≈0V),
    phantom's presence on input 2 confirmed functionally (mic responds correctly) rather
    than by direct XLR pin voltage (no spare XLR cable on hand). The doc updates
    (Components.md +48 V/power/Connections lines, TRS desk feed, ProposedStructure §7.1,
    the phantom USB current under "VERIFY current draw") landed the same day. Only the
    C17 gain re-measurement is still open.
  - Card ID on this hardware: `U192k` (`hw:CARD=U192k`). audiod locked S32_LE / 96 kHz /
    48-frame periods and created all four segments at 0600.
  - **Evening: first systemd bring-up.** `dspunit` was installed via `systemd-sysusers`,
    plus the udev rule and all four units. Then
    `systemctl enable --now rt-tune audiod analyzerd ctld`.
    - The udev → `dev-umc202hd.device` → `BindsTo=`/`WantedBy=` chain (C13) works: audiod
      stayed inactive while the UMC202HD was unplugged and started by itself once the
      card enumerated.
    - rt-tune, analyzerd and ctld came up clean as `dspunit`. ctld attached to both
      segments and published the default params with no manual step.
    - `/dev/umc202hd` is never a device node. `ENV{SYSTEMD_ALIAS}` only names the device
      unit, which is intended (no `SYMLINK+=`).
    - `ctld.sock` (0600, `dspunit`) refused a connection from another login. The
      ui-access decision is still open (ShortPlan).
    - `/etc/sysusers.d/` doesn't exist on this Pi OS Lite image, so the printed
      `cp .../sysusers.d/*.conf /etc/sysusers.d/` step fails with `Not a directory`.
      The `mkdir -p` fix described in the notes isn't in the Makefile at 35a02ae
      (ShortPlan tracks it). *Later: landed in 5dcd069; see the bullet below.*
    - audiod exited 12 (stall) instead of 0 on two `BindsTo=`-driven stops right after
      plug-in. Waiting on the journal (ShortPlan tracks it). *Later: resolved 2026-12-05;
      see "audiod exit 12".*
  - Tips: run hand-started daemons in `tmux`, because a dropped SSH session kills a
    foreground daemon.
- **D1, D3 and Aaron's remaining stale-text items** (old issues.md §6 and part of §7:
  the Schematic.svg text-overlap, rework.md's "works without the mic" wording,
  CtldOutline.md §2, ProposedStructure.md:67, rework.md's `nrpacks` wording, and the
  Makefile/VERIFY.md/rt-tune.sh "issues.md C2/C6/C7" references) were rechecked
  2026-12-02 and found **already fixed** in the current files -- by edits made at some
  point after the 2026-10-28 recheck that never got reflected back into issues.md. No new
  edit was needed; issues.md itself was the only thing out of date.
- **Bypass in the status block** (ShortPlan, Hazel) was implemented on 2026-12-05 and
  passes on the lab box. The Pi check and the METERS field are Aaron's, tracked in
  ShortPlan. See the entry below.
- **EQ gains across restarts** (ShortPlan, Hazel) was implemented on 2026-12-05 and
  passes on the lab box. See the entry below.
- **audiod exit 12** (the stop-drain stall) was resolved on 2026-12-05. See the entry
  below.
- **The deploy `mkdir -p /etc/sysusers.d` fix** (ShortPlan, Aaron) landed in 5dcd069
  (2026-12-05), after the 35a02ae check that flagged it. HEAD's `deploy` recipe prints
  `sudo mkdir -p /etc/sysusers.d ...` before the `cp`. Closed 2026-12-06; no action
  left.
- **plan.md C11 recheck (2026-12-06):** every "still to do" and "outstanding" bullet was
  already done in the code, and plan.md now says so:
  - audiod's gate wiring, rejected-block counters and `mute_state`/`mute_reason`
    (`src/audio/main.c`);
  - `param_valid()`;
  - analyzerd's reattach-and-republish on `-ESTALE` (see "EQ gains across restarts");
  - `SELFCHECK_MS` (final at 250 ms, `src/common/mutegate.h`);
  - Aaron's C11 ctld review (closed 2026-11-28, above).
- **ui** (ShortPlan, Hazel) was implemented on 2026-12-06 and passes on the lab box. The
  Pi run waits on the ctld.sock decision; the unit, port and deploy step are Aaron's
  (ShortPlan). See the entry below.
- **audiod xrun storm and RCU stall on core 3** (BringUpNeeds.md §6-8, Hazel's calls)
  were fixed in code on 2026-12-10. The fix passes on the lab box; the hardware run is
  Aaron's (ShortPlan). See the entry below. F14's "no loop-side yield needed" is
  superseded by it.
- **`coh: nan` with a valid delay** (ShortPlan, Hazel) was closed on 2026-12-10 as
  designed behaviour, using Aaron's BringUpNeeds.md §7 records. See the entry below.

Line references (`:NN`, `dsp:NN`) point at the files as they were when each issue was
written, so they no longer match the current files.

**Recheck (2026-10-28, after images/dsp-architecture.svg/.png were restored):**
- **No longer an issue:** the deleted-file part of B7. The restored images are identical to
  the committed versions.
- **Unchanged:** ProposedStructure.md, rework.md, Components.md and images/Schematic.svg.
  Every other issue below is still present.
- **New evidence in dsp-architecture.svg:** the SVG adds support to A1, A4, B9, B11, B13,
  C3, C5 and C6 (cited inline as `dsp:`) and has some problems of its own (section E).

**Recheck 2 (2026-10-28, after 0cc5520 and c882d91):** all of sections A, B and E are
resolved.

---

## A. Stale content from the removed I2S board (definite inconsistencies). RESOLVED (0cc5520)

1. **The data-flow rate table still describes the I2S hardware**
   (ProposedStructure.md:111-115). It has rows for the 24.576 MHz osc → PCM1808/PCM5102A,
   BCK/LRCK, RP1 I2S DIN/DOUT, RP1 DMA, and "DMA-completion IRQ ~1500/s per stream".
   - None of these parts exist any more (§1, §7.2, Components.md, Schematic "What this
     replaces" box).
   - With USB, xHCI interrupts happen per URB completion, not per ALSA period, so the
     1500/s figure is also wrong.
   - dsp-architecture.svg's rate table (dsp:270-292) has already been rewritten for USB,
     so the two tables now disagree.
   - The same I2S-era figure survives on the diagram itself: dsp:172-173 labels the wake
     arrow "~3000/s, 1500 / stream". The SVG's own table row (dsp:291) says "rate set by
     period size; VERIFY".
2. **The XSMT GPIO is still listed** (ProposedStructure.md:125, "audiod non-RT thread →
   journald, XSMT GPIO"). This contradicts §5 (:147, "no GPIO mute pin exists"),
   Schematic.svg:67/97, and dsp:68/343.
3. **The `dts/` directory and device-tree install are still listed.**
   ProposedStructure.md:172 says the Makefile "installs … dts/", and :179 describes a
   "device-tree overlay for the I2S card". This contradicts §1 (:29, "no device-tree
   overlay, no I2S"), :54-55, dsp:190 and dsp:226. No `dts/` directory exists in the repo.
4. **The rate cascade did change** (rework.md:20). It claims "no rate-cascade numbers needed
   to change", but the cascade in ProposedStructure §3 is the I2S clock tree that no longer
   applies (see A1). dsp-architecture.svg confirms this: its table was rewritten for USB,
   and dsp:288/292 notes "hardware changed".
5. **The Context section is out of date** (ProposedStructure.md:4). It says there is "no
   code or Makefile yet", but a Makefile, src/, os/ and systemd/ now exist.
6. **The Schematic "Levels" box is stale.**
   - Schematic.svg:107-108 says "VERIFY exact headroom once the specific interface model
     is chosen", but the model is already chosen.
   - :106 still refers to the "custom-board plan".
   - :126 says "USB Audio Interface" instead of naming the model.

## B. Cross-document contradictions. RESOLVED (0cc5520)

(B12 is fixed in ProposedStructure.md and Terminology.md:6 and :31, but CtldOutline.md §2
still lists the fold-in as open. That leftover is tracked in issues.md under "Stale
text".)

7. **Mechanism tags: now only partly true.** rework.md:7 says the diagrams
   (Schematic.svg, dsp-architecture.svg) tag mechanisms B-F.
   - dsp-architecture.svg is back and does tag B, C, D, E and F (dsp:56, 72, 75, 138, 188,
     225).
   - Schematic.svg still has no mechanism tags, so the claim holds for only one of the two
     diagrams.
8. **The image paths are wrong.**
   - ProposedStructure.md:11 and rework.md:7,17 reference `Schematic.svg`. The file now
     lives at `images/Schematic.svg`, and the old root copy is deleted but not yet
     committed.
   - rework.md:7,20 and Components.md:18 reference `dsp-architecture.svg` without the
     `images/` prefix.
9. **The ring is called "no-drop", but it drops frames.** rework.md:12 and dsp:75 call
   mechanism F a "no-drop SPSC ring". ProposedStructure.md:90-91 says the *reader drops
   frames and counts them*, and dsp-architecture.svg says the same thing itself (dsp:124
   "drops + counts if late", dsp:303). The no-drop guarantee applies to the audio path,
   not the ring. As written, F is claimed for a property the ring doesn't have.
10. **The USB quirk was never added to ProposedStructure.md.** rework.md:22 says the "clock
    source N is not valid" quirk is "carried into ProposedStructure.md". Both SVGs carry
    it (Schematic.svg:99-100, dsp:227-228), but ProposedStructure.md never mentions it.
    The fix landed around kernel 5.19, and §2 requires a 6.12+ RT kernel, so this VERIFY
    can mostly be closed.
11. **memfd vs. persistent `/dev/shm`.** ProposedStructure.md:86 and dsp:194 allow `memfd`
    *or* `shm_open`. §5 (:165-167) and dsp:73 ("survives restarts") rely on segments
    outliving a process so a restarted audiod can reattach. A memfd is freed when its
    last fd closes, so only `shm_open` works. **DECIDE:** use shm_open only.
12. **The option to fold ctld "into the UI backend"** (ProposedStructure.md:83) conflicts
    with other rules.
    - The UI is Python, and :84 says the UI "never maps shm".
    - ctld is the only producer of the param block, which lives in shm.
    - CLAUDE.md allows no graded mechanism in Python and makes ctld C17 and Aaron's.

    The fold-in option breaks all three. dsp-architecture.svg (dsp:114-118) already shows
    ctld only as a separate C17 daemon.
13. **The two statements about syscalls in the RT loop disagree.** :66-67 says the RT loop
    "makes no syscalls", while :81 and dsp:63 say "no blocking syscalls". The ALSA mmap
    loop has to make syscalls (`snd_pcm_mmap_begin/commit`, status ioctls, and some kind
    of wait). :66-67 is the outlier (see C1).
14. **What the measured delay includes is stated two ways.** :22-23 says "any delay between
    them is acoustic", while :135 says it is "one total delay (audiod + converters + air)".
    The second is correct: the mic hears the *processed output*, so the measured lag
    includes the USB OUT path, the DAC and audiod buffering.
15. **"Measurement mic" vs. dynamic mic.** rework.md:30 and Schematic.svg:39 say
    "measurement mic", while §7.1, Schematic:40 and dsp:219 say dynamic with no phantom
    power. This isn't strictly a contradiction, but the UMC202HD's +48V is *shared* across
    both inputs (rework.md:18). Turning it on would also put phantom power on the desk line
    in input 1, so the docs should say "48V OFF". None of the three docs does.

## C1-C7. Decided (2026-10-28). See plan.md

1. **How the RT loop is paced (affects mechanism B). DECIDED (2026-10-28): polling.**
   audiod busy-polls the ALSA mmap hw pointer each period instead of blocking in
   `poll`/`snd_pcm_wait`. Core 3 is isolated for audiod alone, so blocking buys nothing (no
   other work could use the freed CPU), while polling skips the scheduler wakeup
   round-trip and needs no syscall per check. The xHCI completion IRQ (cores 0-1, not
   core 3 -- see C6) still runs on every USB completion; it just updates the hw pointer,
   rather than waking a sleeper, so it doesn't need to share a core with the thread it
   updates. Fixed in ProposedStructure.md §2/§3, rework.md:9, and dsp-architecture.svg
   (wake-arrow label + rate-table row). The .png re-export is still outstanding.
2. **A 64-frame period doesn't line up with USB microframes. DECIDED (2026-10-28): target
   48 frames, fall back to 96.** At 96 kHz a high-speed microframe carries 12 frames, and
   64/12 = 5.33, so period-elapsed lands mid-packet and wakeups jitter by up to a URB. 48
   frames (4 microframes, 0.5 ms, 2000 periods/s) lines up exactly and keeps audiod's own
   buffering contribution to latency lowest, which matters given PROBLEM.md names latency
   as the project's central risk. 96 frames (8 microframes, 1 ms, 1000 periods/s) is the
   documented fallback if `snd-usb-audio`'s minimum period / `nrpacks` rejects 48 --
   **VERIFY** on hardware either way. Fixed in ProposedStructure.md (§1, §3 IPC text,
   §3 data-flow table, §4) and rework.md:20; dsp-architecture.svg's subtitle, per-period
   label, wake-arrow rate, IPC-arrow labels and rate-table rows updated to 48/2000 with 96
   noted as fallback.
3. **The latency budget in ProposedStructure.md leaves out USB (§4). DECIDED (2026-10-28):
   fixed with a cited planning range, not a guess.**
   - "ADC + period×periods + DAC" ignored the isochronous URB queue and the interface's
     internal buffering. dsp:45 already said "output latency = audiod loop + USB
     isochronous buffering (VERIFY via loopback)", so the two docs disagreed.
   - A web search for real UMC202HD measurements (no official Behringer round-trip spec
     exists) found: a Linux/JACK test (44.1 kHz, 64-frame × 2 periods) reporting
     output-only latency of 6.3-7.7 ms ([forum.modartt.com](https://forum.modartt.com/viewtopic.php?id=8026)),
     and a Windows test reporting ~8 ms total processing latency, where a *smaller* buffer
     made it worse (8 ms → 12 ms) ([JamKazam](https://jamkazam.freshdesk.com/support/solutions/articles/66000122529)).
     `nrpacks`, the obvious kernel-side knob, was removed in Linux 3.13 and no longer
     applies, so there's no current tunable to derive a number from either.
   - ProposedStructure.md §1 and §4 now state **≈6-8 ms total output-path latency** as an
     explicitly unverified planning range sourced from other OS/driver/buffer configs, not
     ours, with the DAC→ADC loopback test in Verification as the only way to get a real
     number for this hardware/kernel. No separate ADC/USB/DAC sub-split is claimed, since
     the measurements don't decompose that way.
4. **Capture/playback linkage is unspecified. DECIDED (2026-10-28).** snd-usb-audio exposes
   capture and playback as separate PCMs, and the UMC202HD uses implicit feedback
   (playback timing is slaved to capture).
   - **Start order is forced, not chosen:** by USB Audio Class 2.0's definition of
     implicit feedback, playback's OUT rate is derived from capture's IN packet pattern,
     so capture must be prepared and started first, and must run long enough to establish
     a stable pattern before playback starts. `snd_pcm_link()`'s simultaneous-trigger
     semantics don't fit this sequencing and aren't used.
   - **xrun recovery is coupled:** any xrun in either direction -- not just a capture
     xrun, which obviously breaks playback's clock reference -- stops and relocks *both*
     streams through the same start sequence. A playback-only xrun is deliberately not
     recovered independently, trading a few extra ms of silence on a playback blip for
     one restart code path instead of relying on unverified independent-recovery
     behavior from snd-usb-audio. The settle time between starting capture and starting
     playback is still a hardware VERIFY.
   - Fixed in ProposedStructure.md §1 (new "Capture/playback linkage" bullet) and §5
     (xrun bullet rewritten for the coupled restart).
5. **Unit-level scheduling settings reach the non-RT threads. DECIDED (2026-10-28): don't
   set them at the unit level for audiod at all.** `audiod.service` previously set
   `CPUSchedulingPolicy=fifo`/`CPUAffinity=` process-wide; since systemd has no syntax to
   target one thread of a multi-threaded process, every subsequently `pthread_create`'d
   thread would inherit that as its default, so audiod's non-RT watchdog/logging thread
   would silently run as FIFO 80 on the isolated core 3 unless it remembered to demote
   itself -- the dangerous state as the default. Instead, audiod's unit now sets only
   `LimitMEMLOCK=infinity`; the RT thread calls `pthread_setschedparam(SCHED_FIFO, 80)` +
   `pthread_setaffinity_np()` (core 3) on itself right after it starts -- unconditionally,
   every time audiod starts, before it ever touches the ALSA mmap loop -- and the non-RT
   thread is left alone at `SCHED_OTHER`/default affinity. `isolcpus=3` already keeps an
   unaffined thread off core 3, so nothing needs to actively demote itself, and any future
   thread is safe by default. Fixed in ProposedStructure.md §2/§3 and
   dsp-architecture.svg's audiod box (process label, RT-thread label, non-RT-thread
   label). The .png re-export is still outstanding.
6. **An IRQ is pinned to the "audio-only" core. DECIDED (2026-10-28): pin none there.**
   :52 reserved core 3 for the audio thread, but :53 and dsp:189 pinned the xHCI
   completion IRQ there on the theory it needed to be near the RT thread it updates. It
   doesn't: audiod polls the mmap hw pointer in memory (mechanism B) rather than blocking
   on the IRQ, and a hardirq's memory write is visible across cores via cache coherence
   well within a period. Co-locating it would instead have been a jitter source in its
   own right -- a hardirq preempts even `SCHED_FIFO`, and this one fires every 0.5 ms (one
   per USB completion), directly against "core 3 belongs to the audio thread only." It
   also would have required pinning one device's endpoints independently of the rest of
   the shared RP1 xHCI controller's IRQ, which isn't possible. The xHCI completion IRQ now
   gets no special case: it moves to cores 0-1 with every other IRQ. Whether RP1's
   PCIe-MSI IRQs accept an affinity change at all stays a **VERIFY**, but it's the same
   VERIFY that already covered "every other IRQ," not a new one. Fixed in
   ProposedStructure.md §2, the §3 data-flow table, and the Verification section, and in
   dsp-architecture.svg's xHCI kernel-layer cell, rate-table row, and kernel-space banner.
   `os/VERIFY.md`'s checklist (the CPU3-only assertion and the endpoint-specific-pin item)
   was also stale from before this fix and is now updated. The .png re-export is still
   outstanding.
7. **apt vs. the firewall. DECIDED (2026-10-28): apt runs once at bring-up, before the
   firewall is ever loaded; `make deploy` never installs packages.** The graded
   "no network calls" rule (CLAUDE.md) is about the running product, not the one-time
   provisioning step that puts an OS and RT kernel on the SD card before the product
   exists, and sequencing is forced by the Makefile itself: `make deploy` is copy-only
   (`Makefile:230-260`) and its printed install steps never touch apt, so the RT kernel
   has to already be on the Pi before `nftables` enters the picture. Order: flash →
   boot on an open network → `apt update && apt install` the RT kernel + `apt-mark hold`
   (one-time) → `make deploy` → enable `os/nftables.conf`. A later kernel-package swap
   repeats that bootstrap with the firewall not yet (re-)enabled. Fixed in
   ProposedStructure.md §2 (networking bullet) and `os/VERIFY.md` (new checklist item).

## C8. Decided and implemented (2026-10-29)

**Original text (issues.md §1):** The triple-buffer release protocol is unspecified.
audiod consumes the block and analyzerd produces it. Aaron reviews, since ctld's param
block uses the same protocol. :96-99 says analyzerd "fills the free slot", but not how it
knows which slot is free.
- Knowing requires audiod to *publish* which slot it holds. That is a write, and the text
  only describes audiod doing loads (also dsp:93, 314).
- During a ramp audiod holds two slots. A second publish within one period (e.g. right
  after an audiod restart) would find no free slot.

**Decision:** the standard 3-slot exchange, in `src/common/tbuf.{h,c}` (generic over the
payload size, so the coeff block and the ctld param block share it). Tested in
`tests/test_tbuf.c`.
- **The shared word.** One atomic word holds `{gen:24 | fresh:1 | idx:2}`. Each side
  privately owns one slot and the word names the third (the middle), so the producer always
  has a free slot.
- **Publishing.** The producer fills its slot and CAS-swaps it into the middle with `fresh`
  set. An unread value is replaced (latest wins).
- **audiod's poll.** audiod does one relaxed load per period. It does no store unless
  `fresh` is set, and then it swaps.
- **Ramping.** On a swap, audiod copies the new slot into private state and ramps between
  private copies, so it never holds two slots.
- **Restarts.**
  - audiod mirrors its slot index in `front_shadow`, so a restarted producer recomputes
    its own slot.
  - Reading the shadow mid-swap is detectable (it equals the middle index), and attach
    returns `-EAGAIN`.
  - An audiod re-init bumps `gen`, so a producer from before the restart gets `-ESTALE`
    and must reattach.

ProposedStructure.md §3 (IPC, analyzerd → audiod) updated to match.

**ctld-side review: CONFIRMED (2026-11-28).** No blocker: ctld has no shm/tbuf code
yet, but `-EAGAIN` (retry attach) and `-ESTALE` (reattach + republish) are both fine
for a non-RT event loop, `ctld_state_current()` already always republishes full state,
and the param block's fixed 24 B `slot_size` satisfies tbuf trivially.

## C9. Decided and implemented (2026-10-29)

**Original text (issues.md §1):** Ring overwrite detection is unspecified. (audiod writes
the ring, analyzerd reads it.) For the reader to "drop frames" (:90), it has to detect
that the writer lapped it *while* it was copying (a torn read). src/common includes a
seqlock (:173), but nothing says whether or how the ring uses it. **PROPOSED:** a
monotonic 64-bit write counter. The reader copies a chunk, re-reads the counter, and
discards the chunk if the writer lapped it. No seqlock needed. The generation counter (§5)
goes in the same header.

**Why the proposal wasn't enough.** A single counter is bumped only *after* the writer
writes a chunk. A writer that is part-way through overwriting the reader's frames hasn't
bumped it yet, so the re-read says "not lapped" and a torn chunk gets accepted.

**Decision:** two monotonic 64-bit frame counters, in `src/common/ring.{h,c}` (generic
over the frame size). Tested in `tests/test_ring.c`, including the mid-push case above.
- **claim / commit.** The writer stores `claim` before writing a chunk and `commit` after.
  The reader copies frames below `commit`, then re-reads `claim`. Frame `pos` has been
  overwritten exactly when `claim > pos + cap`, so the check is exact.
- **Writer cost.** Two stores and one release fence per period; no syscalls, no waiting.
- **Reader results.** `-EAGAIN` (not enough data yet), `-EPIPE` (lapped: lost frames are
  added to `dropped`, and the reader jumps to the newest frame) or `-ESTALE` (audiod
  restarted). On either of the last two, analyzerd resets its window.
- **No seqlock.** The claim/commit pair does that job for the ring; the seqlock stays for
  the status block (C10).
- **Generation counter.** It lives in the ring header. On restart, audiod's `ring_init`
  resumes a valid segment under a new gen, keeping the counters monotonic. It replaces a
  crashed writer's half-written chunk with silence. A segment with a bad header is
  re-initialised from scratch; recreating it is C12.
- **Known caveat.** The reader's copy can race the writer's, as in any seqlock-style
  read. The claim check discards those copies. TSan would flag it; `make` doesn't run TSan.

ProposedStructure.md §3 (IPC, audiod → analyzerd) and §5 (restart policy) updated to match.

## C10. Decided and implemented (2026-10-29)

**Original text (issues.md §1):** Status block consistency is unspecified. audiod is the
writer; Aaron reviews as the ctld reader. audiod writes the block 2000 times/s and ctld
reads it at 20 Hz from another process (:105-106, dsp:99, 132). No tearing protection is
stated. **PROPOSED:** the src/common seqlock (one writer: audiod; readers: ctld,
soakcheck).

**Decision:** a single-writer seqlock, in `src/common/seqlock.{h,c}` (generic over the
payload size; the status struct layout is separate shm-contract work). Tested in
`tests/test_seqlock.c`, including a cross-process stress test that fails if the seq
re-check is removed.
- **Why not tbuf or ring.** tbuf allows one consumer and has audiod as its consumer. The
  ring is a stream. Status is a snapshot with one writer and two readers, where only the
  latest value matters.
- **Protocol.** `seq` is even when the data is stable and odd mid-write.
  - The writer stores `seq+1`, issues a release fence, copies the data in, then stores
    `seq+2` (release).
  - The reader loads `seq`, copies the data, issues an acquire fence and re-loads `seq`.
    It keeps the copy only if the two loads are equal and even.
- **Writer cost.** Two stores, one release fence and one small memcpy per period. The
  writer keeps `seq` privately, so there is no RMW, no syscall and no waiting.
- **Readers.**
  - ctld and audiod's own watchdog thread are the readers.
  - `seqlock_read` tries 64 times, then returns `-EAGAIN`. A write takes tens of ns on the
    isolated core, so 64 tries span many writes but stay far below one period.
  - A writer that dies mid-write leaves `seq` odd, so reads return `-EAGAIN` until audiod
    restarts. The watchdog thread treats that as "heartbeat not advanced".
- **soakcheck.** It reads status through ctld's socket, not shm. Python never maps shm,
  the same rule the ui follows, and it couldn't do the acquire fence anyway.
- **Generation counter.** It lives in the seqlock header.
  - On restart, `seqlock_init` resumes a valid segment as one bracketed write: it closes
    any open write, zeroes the data and stores the new gen. `seq` (64-bit) stays monotonic.
  - Readers get `-ESTALE` once and then read the new gen's data.
  - A segment with a bad header is re-initialised from scratch; recreating it is C12.
- **Known caveat.** As with the ring, the reader's copy can race the writer's. The seq
  check discards those copies. TSan would flag it; `make` doesn't run TSan.

ProposedStructure.md §3 (IPC, audiod → ctld) and Terminology.md (seqlock) updated to match.

**ctld-side review: CONFIRMED (2026-11-28).** No blocker: the reader contract
(`-EAGAIN` skip, `-ESTALE` reset+reread, persistent failure/stalled heartbeat = audiod
down) is fine for ctld's eventual non-RT event loop, and the `status_block` payload's
fields/units/windowing/counters all check out. `ctld_proto_fmt_meters`
(`src/ctl/ctldproto.c`) already formats the full block, including `mute_state`/
`mute_reason`, so `GET_METERS` is soakcheck-ready once the socket loop exists. The
linear-to-dB conversion itself isn't implemented anywhere yet; that's deferred to
whichever ctld code ends up owning display formatting, not a blocker here.

## C11. Decided (2026-10-29). See plan.md

**Original text (issues.md §1):** Startup defaults are undefined. Nothing says how audiod
behaves before any coefficients exist (fresh shm) or before ctld has published params
(limiter threshold, bypass state). audiod boots first, so this window always occurs.
**PROPOSED:** compiled-in defaults: flat EQ (unity biquads), limiter on at a conservative
fixed threshold, bypass off.

**Decision:** the proposal, plus a mute gate. The proposal needed one addition:
`tbuf_init` zeroes every slot, and an all-zero biquad outputs silence, not a flat
response. So a fresh slot can never be used as a default.
- **Defaults.** On every start, audiod's private state is compiled in:
  - flat EQ (b0 = 1, the rest 0);
  - limiter on: brickwall, -6 dBFS ceiling, no lookahead;
  - bypass off;
  - output muted.
- **Replacing a default.** A block replaces the state only after `tbuf_consumer_poll`
  returns 1 and the block validates (finite, stable biquads; finite ceiling ≤ 0 dBFS).
  Rejected blocks are counted.
- **Unmute gate.** The output fades in only when all of these hold:
  - both PCMs are locked;
  - `SELFCHECK_MS` of clean periods have passed;
  - ctld has published one valid param block since this audiod started.

  An xrun or a non-finite output sample re-mutes. The status block carries `mute_state`
  and `mute_reason`.
- **Restarts.** Producers republish their full state on `-ESTALE`. ctld's republish
  re-arms the gate, and analyzerd's restores the last accepted coefficients.

ProposedStructure.md §3 (IPC) and §5 updated to match. Work items are in plan.md C11.

**Param-block layout: DECIDED and implemented (2026-10-29).** C11's shared tests
require that a zeroed block is rejected. A zeroed coeff block fails audiod's
validation because of its all-zero numerators (`src/common/biquad.c`); a zeroed
**param** block had nothing like that (0 dBFS is a valid, full-scale ceiling, and
bypass 0 is a valid state), so the layout needed a field that a zeroed slot can't
satisfy.
- `struct param_block` (`src/common/param.{h,c}`, tested in `tests/test_param.c`):
  `magic`, `version`, `bypass` (0/1), an explicit `_reserved` pad (keeps
  `ceiling_dbfs` 8-byte aligned with no compiler-inserted padding), `ceiling_dbfs`.
  24 B, size-asserted, no implicit padding -- same style as `struct status_block`.
- `param_valid()` checks `magic == PARAM_MAGIC && version == PARAM_VERSION` *before*
  the field-level checks (bypass in {0,1}, `limiter_ceiling_valid`), so a zeroed
  `tbuf` slot (`magic == 0`) is rejected regardless of what the other fields happen
  to contain.
- Only carries `bypass` + `ceiling_dbfs`, not a preset id: presets are ctld's own
  concept and resolve to these concrete values before publishing, so audiod never
  needs to know which preset was active.
- `param_default()` gives audiod's compiled-in default (bypass off, -6 dBFS), same
  role as `eq_flat()` for the coeff block.
- Calling `param_valid()` on receipt is audiod's job (plan.md C11); ctld's own
  publisher just needs to fill every field, including magic/version, on every
  publish -- starting from `param_default()` and overwriting `bypass`/`ceiling_dbfs`
  gives that for free.

**ctld-side review: CONFIRMED (2026-11-28).** No conflict on any of the three points:
ctld's full-state republish on `-ESTALE` is trivial once it has a producer loop,
since `ctld_state_current()` (`src/ctl/ctldstate.c`) always rebuilds the complete
param block rather than a delta; audiod staying muted while ctld is down needs no
ctld-side action; and `ctld_proto_fmt_meters` (`src/ctl/ctldproto.c`) already formats
`mute_state`/`mute_reason` into the `METERS` reply. `CtldOutline.md` §3 and §9 now
state all three.

## C12. Decided and implemented (2026-10-29)

**Original text (issues.md §1):** Corrupt shm leads to a crash loop. audiod creates and
recreates the segments; Aaron owns ctld's reattach. "Corrupt shm" is classed as
unrecoverable, so audiod exits and restarts (:159-161). The restarted audiod reattaches to
the same segment (:165) and fails again, until `StartLimitBurst` leaves it dead. Nothing
says who recreates a bad segment. **PROPOSED:**
- audiod creates all four segments.
- On a bad magic/version, audiod unlinks and recreates them (it doesn't exit) and bumps
  the generation counter.
- analyzerd and ctld only attach, and they reattach when the generation changes.

This also decides unit ordering (F8).

Related (from C11): ProposedStructure.md §5 says a restarted audiod "resumes on the
last-good coefficients" from shm, but `tbuf_init` zeroes the slots. Today that holds only
because analyzerd republishes on `-ESTALE`.

**What was already covered.** `ring_init` and `seqlock_init` re-init a segment with a bad
header in place, and `tbuf_init` always does (C8-C10). So a bad magic/version alone can't
loop once audiod has a correctly sized mapping. What was missing was the segment itself:
- no code opened, sized or named the segments;
- some states can't be fixed in place (wrong size, not a regular file, a file audiod can't
  open read-write);
- nothing said where `gen` comes from.

**Why the proposal wasn't enough.** Unlink-and-recreate makes a new object. A reader
still mapping the old one never sees a gen change, so it stalls for good.

**Decision:** the proposal, with the repair split by what's broken. Implemented in
`src/common/shm.{h,c}` and tested in `tests/test_shm.c`, including two regression tests
for the crash loop: a corrupt header and a wrong-size segment, each across repeated
restarts.
- **audiod is the only creator.** `shm_seg_create` maps each segment at exactly its
  expected size:
  - right size: kept, and a bad header is re-initialised by the primitive's init;
  - wrong size, not a regular file, or can't be opened RW: unlinked and recreated (mode
    set with `fchmod`, so umask can't narrow it). Old mappings stay valid, so no reader
    can take SIGBUS.

  audiod never exits over segment contents. The one shm exit is an unusable segment that
  audiod can't unlink (`-EACCES`/`-EPERM`, e.g. another user's file in sticky
  `/dev/shm`). That's a config error with its own exit code in `RestartPreventExitStatus`
  (F10), so systemd stops on a clear log line instead of looping.
- **Segment names:** `/dspunit-ring`, `/dspunit-coeff`, `/dspunit-param` and
  `/dspunit-status`. They are never unlinked on exit.
- **Generation.** One gen per audiod start, shared by all four inits. audiod reads the
  previous gen from the old status block with `seqlock_reader_attach`. The new gen is
  `shm_next_gen(have_prev, prev, seed)`: `prev + 1`, or a CLOCK_MONOTONIC seed if the old
  status header was bad or new. It's masked to tbuf's 24 bits. Every reader holds `prev`
  or older, so it always sees a change; the exceptions are a 2^24 wrap and a seed
  collision after a corrupt header.
- **analyzerd and ctld only attach** (`shm_seg_attach`, read-only for the ring and
  status readers):
  - they never create a segment and never exit over shm state;
  - they send `READY=1`, then retry attach every 100 ms while sending `WATCHDOG=1`.
    `-ENOENT`, `-EPROTO` and `-EAGAIN` all mean audiod hasn't (re)made the segment yet;
  - on `-ESTALE` they reattach the primitive on the same mapping and republish (C11);
  - after `SHM_STALL_MS` (proposed 1 s) without progress, they call `shm_seg_replaced`
    at most once a second. If the name now points at a new object, they close and
    attach by name again.
- **Coefficients after an audiod restart** come only from analyzerd's republish.
  `tbuf_init` keeps zeroing slots, so audiod never trusts slot contents left behind by a
  crash. The EQ stays flat until analyzerd republishes.
- **Unit ordering (F8):** analyzerd.service and ctld.service get `After=` and
  `Wants=audiod.service`, never `BindsTo=`/`Requires=`. Restated in plan.md.

ProposedStructure.md §3 (IPC) and §5 updated to match.

**ctld-side review: CONFIRMED (2026-11-28).** No conflict in the attach-only contract
(never create, retry `shm_seg_attach` with `READY=1`/`WATCHDOG=1`, reattach via
`shm_seg_replaced` after `SHM_STALL_MS`). `CtldOutline.md` §9 is fixed: it no longer
lists "corrupt shm" as unrecoverable, and no longer claims ctld checks magic/version on
restart (that's audiod's job) -- it now describes the actual attach/retry/replace
contract. Whether ctld gets its own `-EACCES`/`-EPERM` config-error exit code (like
analyzerd's 21) is left to F10, still open; not decided here.

## audiod and systemd items (C13-C16, F1, F2, F9-F11, D2). Decided (2026-10-29). See plan.md

Each decision is restated as a plan.md entry with the same ID, and ProposedStructure.md
§1, §2 and §5 were updated to match. The original text follows.

### C13 (issues.md §2)
**Original text:** A missing or lost device leaves audio down for good. Aaron owns the
udev rule (os/); Hazel owns the audiod.service dependency. Nothing orders audiod after the
ALSA card exists. If the UMC202HD is late or unplugged, audiod reports "device lost" and
restarts repeatedly until `StartLimitBurst` stops it. Audio then stays down with no
recovery path. dsp:275 mentions hotplug, but no doc says what happens then.
**PROPOSED:** a udev rule (os/) that tags the card `TAG+="systemd"` with a stable
`SYSTEMD_ALIAS`, plus `BindsTo=`/`After=` on that device unit in audiod.service.

**Decision:** the proposal, plus `WantedBy=dev-umc202hd.device`. `BindsTo=` alone only
stops audiod on unplug, so audio would still stay down after a replug. The rule matches
the ALSA card device, not the USB device. Aaron's rule and an unplug check remain in
issues.md.

### C14 (issues.md §2)
**Original text:** Muting on crash and on stream stop is undefined. §5 covers a clean exit
and calls out a hang. Still undefined:
- A SIGSEGV or a watchdog SIGKILL also skips the silence write.
- What the UMC202HD outputs when the USB OUT stream stops: silence, or a pop.
- What the ALSA `sw_params` (`stop_threshold`) do on underrun. With the defaults the
  stream stops on underrun, so the "hang" gap is actually short. Set these on purpose.

**PROPOSED:**
- **Threshold.** Set `stop_threshold` = buffer size explicitly, so a hung audiod underruns
  and the stream stops within about 1 ms (48 frames × 2 periods at 96 kHz). This needs no
  other process.
- **Watchdog thread as a backstop.** If the heartbeat stalls for a few periods, it calls
  `snd_pcm_drop` on playback, logs why, and stops sending `WATCHDOG=1`. Before relying on
  this, check whether alsa-lib allows a second thread to call `snd_pcm_drop` on a `hw:`
  handle the RT thread is using.
- **No silence writer in systemd.** By `ExecStopPost=` time the kernel has closed the PCM
  fd and stopped the stream, and playing zeros there would start a new OUT stream.

Whether the UMC202HD pops when its OUT stream stops still needs a check on the hardware.

**Decision:** the threshold and no systemd silence writer, as proposed. Two changes:
- `start_threshold` = boundary as well. Otherwise the playback silence pre-fill would
  autostart playback before capture settles (C4).
- The watchdog thread exits with code 12 instead of calling `snd_pcm_drop`. The threshold
  already stops the stream, and exiting gets an immediate restart without touching
  alsa-lib from a second thread.

The pop check remains in issues.md. If it pops, the fallback is free-running silence fill
(plan.md C14).

**Hardware check: RESOLVED (2026-11-28).** Tested on `audioPiCS370`, card `hw:2,0`:
`aplay -D hw:2,0 -f S32_LE -r 96000 -c2 -t raw /dev/zero` (matches this hardware's
confirmed negotiated format), monitored on the UMC202HD's front headphone jack, with
`dmesg -w` running throughout.
- **Clean stop (Ctrl-C):** `aplay` printed `Playing raw data '/dev/zero' : Signed 32
  bit Little Endian, Rate 96000 Hz, Stereo`, then on Ctrl-C: `Aborted by signal
  Interrupt...`, exit code 0 (a self-caught, clean shutdown). `dmesg -w` printed
  nothing. Audible: a constant, low-level background noise is present continuously --
  before, during and after `aplay` runs -- completely unaffected by the stop. No pop,
  click or transient at the moment of Ctrl-C.
- **Abrupt stop (`kill -9`):** confirmed `aplay` running via `pgrep aplay`, then
  `kill -9 <pid>`. Its terminal went silent with no exit message (expected --
  SIGKILL can't be caught). `dmesg -w` printed nothing. Audible: same result -- no
  change at all, same constant background noise straight through the kill.
- **Conclusion:** the UMC202HD does not pop under either a clean or an abrupt OUT
  stream stop. Hazel's free-running silence-fill fallback (plan.md C14) is not needed.

### C15 (issues.md §2)
**Original text:** Sample-rate negotiation has no failure rule. The rate is "negotiated …
target 96 kHz" (:27, dsp:45). If hw_params returns a different rate, every constant
shifts: period length in ms, FFT window, ring length in seconds, and biquad design.
**PROPOSED:** anything other than 96 kHz with 48 or 96 frames is a config error with a
distinct exit code listed in `RestartPreventExitStatus` (see F10).

**Decision:** the proposal (exit 20). In addition, capture and playback must agree on
rate, period and buffer size, and `-EBUSY` on open is a normal restartable error, not a
config error. Fully closed.

### C16 (issues.md §2)
**Original text:** The sample-format conversion point isn't specified. UMC202HD capture is
likely S24_3LE or S32_LE (confirm with `/proc/asound/card*/stream0` on the Pi). The ring
holds float32 and the biquads use float64. **PROPOSED:** convert in the RT loop (int →
float64 for the biquads, float32 into the ring), with a switch on whichever format
hw_params negotiated.

**Decision:** the proposal, with these specifics:
- a whitelist of S32_LE, S24_3LE and S24_LE (else exit 20);
- the switch made once per period, outside the per-sample loop;
- pure conversion functions with unit tests in src/common/.

**Format check: RESOLVED (2026-10-30), real evidence attached.** `S32_LE` (24 significant
bits), both directions. `cat /proc/asound/card2/stream0`: playback Altset 1 = `S32_LE`/24
bits (implicit feedback, synced off the capture endpoint), Altset 2 = `S16_LE`/16 bits
(fallback, explicit feedback, not needed); capture Altset 1 = `S32_LE`/24 bits only, no
fallback. `S24_3LE` isn't offered by this hardware at all. Confirmed live via
`arecord`/`aplay -f S32_LE -r 96000 --dump-hw-params`: both open and run successfully at
`Signed 32 bit Little Endian, Rate 96000 Hz, Stereo`. Fully closed.

### F1 (issues.md §2)
**Original text:** Polling with no syscall (mechanism B) is probably not true on arm64.
ProposedStructure.md and rework.md say audiod reads the hw pointer "directly in memory"
with "no syscall per check". The kernel likely allows mmap of the PCM status/control pages
only on x86/PPC/Alpha; on arm64, alsa-lib falls back to the `SNDRV_PCM_IOCTL_SYNC_PTR`
ioctl, which takes the PCM stream lock that the xHCI IRQ thread also takes. Check with
`strace -c` on the Pi before writing the loop around it.

**Decision:** write the loop so it doesn't depend on the answer: a time-gated poll that
spins on vDSO `clock_gettime` and calls `snd_pcm_avail_update()` only near the predicted
boundary.

**strace check: RESOLVED (2026-10-30), real evidence attached.** Yes, confirmed. `strace -c
-f arecord -M -D hw:2,0 -r 96000 -c 2 -f S32_LE -d 5 /dev/null`: 356 `ioctl` calls over 5s,
0 errors. Named trace (`strace -f -e trace=ioctl ...`) confirms it's repeated
`SNDRV_PCM_IOCTL_SYNC_PTR` calls (16+ in the first 1s alone) after setup
(`HW_REFINE`/`HW_PARAMS`/`SW_PARAMS`/`PREPARE`/`START`). arm64 does take the real ioctl
fallback, not pure mmap status-page reads. C1's "no syscall per check" wording
(ProposedStructure.md §2, rework.md's B entry) was corrected to reflect a real but
poll-gated ioctl cost. Fully closed.

### F2 (issues.md §2)
**Original text:** `READY=1` timing is undefined. Before or after both streams are locked?
This sets audiod's `TimeoutStartSec` and when units ordered `After=audiod` start. Suggest:
after lock.

**Decision:** after lock (and after the shm segments exist), before unmute. Waiting for
unmute would deadlock, since unmute needs ctld and ctld is ordered after audiod.
`TimeoutStartSec=15s`. Fully closed.

### F9 (issues.md §4)
**Original text:** The service user and permissions are undefined. The unit files are
Hazel's; creating the user on the Pi is os/ work, so Aaron's. Do the daemons run as root
or as a dedicated user? If not root: audiod needs `LimitRTPRIO=80` (or `CAP_SYS_NICE`) and
`SupplementaryGroups=audio`, on top of `LimitMEMLOCK=infinity`; all three daemons need a
shared group for the `/dev/shm` segments; it should be a *system* user, so logind's
`RemoveIPC` never deletes the segments.

**Decision:** one system user, `dspunit`, for all three daemons, with segments at mode
0600. A single user needs no shared group, and per-daemon users with group write would
add setup without adding isolation. No `DynamicUser=`. Creating the user and an EPERM
check remain in issues.md.

### F10 (issues.md §4)
**Original text:** There's no exit-code table. Hazel lists the codes for audiod and
analyzerd and puts them in the units' `RestartPreventExitStatus`. Aaron lists the codes
for ctld. audiod's list must include the shm config error from C12 (a segment it can't
unlink).

**Decision (audiod):** the table in plan.md F10 and ProposedStructure.md §5. The scheme is
1 internal, 10-19 restart, 20-29 config, with `RestartPreventExitStatus=20 21 22`.

**Decision (analyzerd, 2026-10-29):** 0 clean stop, 1 internal, 21 shm permission
(`-EACCES`/`-EPERM` from `shm_seg_attach`), with `RestartPreventExitStatus=21`
(plan.md F10 (analyzerd), ProposedStructure.md §5). Every other runtime condition is
handled in-process. Code 21 narrows C12's "never exit over shm state" above: a
permission error is config, not state.

**Decided and implemented (ctld, 2026-12-05):** `src/ctl/ctld_exit.h`: 0 clean stop, 1
internal, 21 shm permission (`-EACCES`/`-EPERM`), 22 control socket can't be
created/bound/listened on. `systemd/ctld.service` has the matching
`RestartPreventExitStatus=21 22`. Docs and code agree, so it closed without a separate
sign-off.

### F11 (issues.md §4)
**Original text (written when systemd/ was Hazel's; ownership moved to Aaron on
2026-10-30, F15):** Writing `systemd/rt-tune.service` itself, and whether audiod uses
`Requires=` or `Wants=` on it.

**Decision:** a oneshot with `RemainAfterExit=yes` and `Conflicts=irqbalance.service`.
audiod uses `Wants=` during bring-up, so a spurious rt-tune failure costs jitter, not all
audio, and moves to `Requires=` once the rt-tune.sh fix lands. The switch is
plan.md F11's Outstanding item.

**The rt-tune.sh fix (os/, Aaron's throughout): RESOLVED (2026-10-29), real evidence
attached.** Confirmed exactly as predicted: the RP1 controller's IRQ is named
`xhci-hcd:usb1`/`xhci-hcd:usb3` on the real Pi 5 (hyphen, not underscore) -- real
`/proc/interrupts` paste on hardware. The original `/xhci_hcd/` awk pattern in
`os/rt-tune.sh` never matched, so it `die`d every run. Fixed: pattern changed to
`/xhci[-_]hcd/` (matches both spellings, robust to either naming on future kernels).
Re-run on hardware, confirmed it now finds both IRQs and sets their affinity to `0-1`
(`cat /proc/irq/130/smp_affinity_list` and `/135/` both read `0-1`). Also confirmed
idempotent (two consecutive runs, identical output). Full evidence and the "other IRQs
can't be affinitized" follow-on gap (per-CPU timers/dormant display hardware, not a bug)
are in `os/VERIFY.md`. This unblocks the `Requires=` switch above: rt-tune.sh no longer
fails on this. Separately, the script runs `systemctl disable --now irqbalance` from
inside a boot oneshot; masking irqbalance once at deploy, plus
`Conflicts=irqbalance.service` in the unit, avoids changing unit state during boot. Fully
closed.

### D2 (issues.md §6)
**Original text:** The watchdog doesn't cover exit codes. ProposedStructure.md:103 says
the watchdog setup "covers … clean exit codes", but exit codes come from the
error-handling policy in §5.

**Fix:** ProposedStructure.md §2 now says the watchdog covers the heartbeat and hangs, and
that exit codes come from §5 and its table. Fully closed.

## F5. Decided and implemented (2026-10-29). See plan.md

**Original text (issues.md §3):** The FFT source is undecided. SOFT. `LDLIBS_ANALYZERD`
has no FFT library, which suggests writing our own 32768-point FFT. Decide our own FFT vs
FFTW explicitly, given the "intelligence in analysis/ is ours" boundary.

**Decision:** our own FFT.
- The boundary (CLAUDE.md) bans LLMs, cloud inference and pretrained models, and an FFT
  library is none of those. The graded intelligence is the GCC-PHAT delay estimate, the
  H(f) smoothing and the EQ derivation, all built on top of the FFT.
- Still, the boundary is graded, and our own FFT is about 150 lines. It also avoids a new
  library in the missing aarch64 sysroot (F12), GPL code, and FFTW planner state under
  valgrind.
- It's in `src/common/fft.{h,c}` with tests in `tests/test_fft.c`. It isn't in
  `analysis/` because of F4.
- It leaves one Makefile item for Aaron, tracked as F4: `LDLIBS_CTLD` needs `-lm`.

**F4: RESOLVED (2026-10-29).** `TESTABLE_SRCS` now filters out `analysis/main.c`;
`LDLIBS_CTLD` now includes `-lm`. Verified: `make test`/`make asan` pass clean, and a
scratch `analysis/main.c`+`analysis/dummy.c` pair confirmed `main.c` is excluded from
every test binary while other analysis files still link and test. Since then, two more
src/common objects need libm (2026-10-29, checked with `nm -u`): `pcmfmt.o` (`lrint`) and
`limiter.o` (`pow`, `expm1`). A static archive wouldn't help ctld if it calls
`limiter_ceiling_valid` for param validation, since that pulls in all of `limiter.o`;
adding `-lm` is the simpler fix. Fully closed.

## F6. Decided (2026-10-29). See plan.md

**Original text (issues.md §3):** The scheduling class is undecided. SOFT.
ProposedStructure.md:161 says "SCHED_OTHER (or FIFO 10)". The unit file needs one answer.

**Decision:** SCHED_OTHER, with `CPUAffinity=2` in the unit.
- analyzerd's deadlines are soft. A late analysis only delays a correction, and falling
  far behind is already handled by the ring's `-EPIPE` reset. It needs well under 10% of
  a core.
- FIFO 10 would risk starving core 2's kworkers if analyzerd ever spins. That's worse if
  F14 disables RT throttling. It would also need `LimitRTPRIO` and could hit F9's `EPERM`
  case.
- ProposedStructure.md's analyzerd row now gives the one answer. Fully closed.

## F7. Closed (2026-10-29)

**Original text (issues.md §4):** systemd/ ownership isn't recorded. SOFT. Hazel took
systemd/ on 2026-10-28, but CLAUDE.md's Ownership list doesn't include it yet. Add it
there.

**Fix:** CLAUDE.md's Ownership section now lists "systemd: system controls" under Hazel.
The "not yet in CLAUDE.md" notes in issues.md's legend and plan.md's intro are removed.
Fully closed.

## F15. Closed (2026-10-30)

**Original text:** systemd/ was Hazel's (F7, 2026-10-28). Ownership moved to Aaron on
2026-10-30.

**Fix:** CLAUDE.md's Ownership section now lists "systemd: system controls" under Aaron.
issues.md's legend and plan.md's intro and per-entry Owner tags (F8, C13, F2, F9, F10
audiod/analyzerd, F11, F6) updated to match. Fully closed.

## Stale text (Hazel's items). Fixed (2026-10-29)

**Original text (issues.md §7):**
- Terminology.md:31 has the same stale fold-in note (as CtldOutline.md §2; settled by
  B12).
- ProposedStructure.md:197 still names `nrpacks` as the period constraint (part of
  audiod's period config), but C3 says it was removed in Linux 3.13. The real limit is
  snd-usb-audio's minimum period (`snd_pcm_hw_params_get_period_size_min`).

**Fixes:**
- Terminology.md:32 now names only the seqlock as unclear; since Aaron's C10 ctld-side
  review closed 2026-11-28, that pointer now reads resolved_issues.md C10.
- ProposedStructure.md's data-flow table (audiod RT loop row, now :203) verifies against
  `snd_pcm_hw_params_get_period_size_min` (issues.md H1) instead of `nrpacks`.
- The C9 comment references in `src/common/ring.h` and `tests/test_ring.c` now point at
  resolved_issues.md, since C9 left issues.md. The `issues.md C8` references were swapped
  to `resolved_issues.md C8` the same way on 2026-11-28, once Aaron's C8 review closed
  (see the C8 entry above).

## D4 and the dsp-architecture refresh. Fixed (2026-10-29)

**Original text (issues.md §6):** The dsp-architecture subtitle probably runs off the
canvas. dsp:45 is about 348 characters at 12.5 px starting at x=30, roughly 2,100 px wide
on a 1,700 px canvas. Check in a browser.

**Also closed:** plan.md's leftover action to re-export `images/dsp-architecture.png`
after the C1, C5 and C6 edits. It was listed under C1, C5 and C6 as well. The old PNG
still showed the custom PCM1808/PCM5102A board.

**Fixes:**
- Layout, confirmed with an `rsvg-convert` render:
  - The subtitle is split onto two lines and fits.
  - Two audiod thread lines that overflowed their slots and overprinted arrow labels
    were shortened.
  - The notes box no longer touches the UMC202HD box.
  - The dead gap above the legend is closed. The canvas is now 1700×1372.
- Content, brought in line with ProposedStructure.md's 2026-10-29 decisions:
  - **audiod:** time-gated hw-pointer poll (F1); mute gate (C11); stall exit 12; the
    non-RT thread never touches the ALSA handles (C14). It used to say that thread
    "mutes by writing silence".
  - **systemd:** READY < 15 s (F2); RestartPreventExitStatus (F10); User=dspunit and
    BindsTo (C13, F9). This replaces "unit files set affinity + FIFO prio".
  - **shm:** segment lifecycle (C12); claim/commit (C9); mute state and seqlock in the
    status block.
  - **analyzerd and ctld:** own radix-2 FFT (F5); ctld's republish lifts the mute.
  - **Hardware row:** 48 × 2-period ALSA buffer (C15); implicit-feedback start order;
    the clock-source quirk marked as closed by the 6.12+ kernel.
  - **Rate table:** bases updated to match.
- `images/dsp-architecture.png` was re-exported from the SVG at 2× (3400×2744).
- ProposedStructure.md §2 no longer gives analyzerd and ctld unit-level
  `CPUSchedulingPolicy=fifo`. Both stay `SCHED_OTHER`, matching §3 and plan.md F6.

## E. New: issues within images/dsp-architecture.svg. RESOLVED (0cc5520)

1. **Mechanism D is still claimed.** dsp:72 ("shared memory (D)") and dsp:225 ("mechanisms
   we use: B, C, D, E, F") claim D for `/dev/shm`. rework.md:13 says that shm is tmpfs,
   has no power-cut story, and that D should be treated as unclaimed. The diagram and the
   rework notes disagree about the mechanism count.
2. **The legend says agreed values are missing from ProposedStructure.md, but they are
   there.**
   - dsp:249 says teal = "value agreed in the rate review (not yet in
     ProposedStructure.md)". ProposedStructure.md already contains every teal value:
     - 19 × ⅓-oct float64 biquads (:81, :92);
     - FFT 32768 / hop 8192 (:82);
     - 2¹⁷-frame ring (:88);
     - 20 Hz meters (:83-84);
     - WatchdogSec=10 / 5 s (:61-62);
     - the ctld param triple buffer (:100-104).
   - dsp:312 says the param buffer "fixes the two-writer gap in §3", but §3 already
     includes that fix.
3. **The capture rate is given as "48/96 kHz"** (dsp:279). 48 kHz appears nowhere else.
   Every other doc and the rest of the SVG (dsp:45, 59, 252) target 96 kHz.
4. **There is no §7.4.** dsp:284 cites "§7.4" for the mono-on-L+R decision, but
   ProposedStructure.md §7 has only items 1-3. The decision is §7.3.

## H1, H3 and H4 (issues.md §2/§4; split from F3). Resolved on hardware, 2026-10-29/30

H2 (the DAC->ADC loopback latency measurement) is still open, tracked in issues.md.

### H1 (issues.md §2)
**RESOLVED (2026-10-30), real evidence attached.** Is a 48-frame period accepted? Yes,
both directions. Forced `--period-size=48` at 96 kHz/S32_LE on `hw:2,0`, then read the
live committed params: `/proc/asound/card2/pcm0c/sub0/hw_params` and `pcm0p/sub0/hw_params`
both show `rate: 96000 (96000/1)`, `period_size: 48`. No 96-frame fallback needed.

### H3 (issues.md §2)
**RESOLVED (2026-10-30), real evidence attached.** How long should capture run before
playback starts? ~0 ms. Swept delay (0, 0.01, 0.05, 0.1, 0.2, 0.5, 1s) between `arecord`
start and `aplay` start on `hw:2,0` at 96 kHz/S32_LE, 6 runs total (including delay=0 every
time). Zero `underrun!!!` at any delay, all 6 runs. No deliberate settle wait needed in
C4's coupled start, just capture-then-playback ordering.

### H4 (issues.md §4)
**RESOLVED (2026-10-29), real evidence attached.** Do RP1's PCIe-MSI IRQs accept an
affinity change? Yes, confirmed for the xHCI IRQs specifically: real `/proc/interrupts`
paste showed irq 130/135 (`xhci-hcd:usb1`/`usb3`) hitting CPU0 only before tuning; after
`rt-tune.sh`, `cat /proc/irq/130/smp_affinity_list` and `/135/` both read `0-1`. No
fallback needed for these. A fixed subset of *other* IRQs (per-CPU timers/pmu, plus
dormant i2c/display hardware) can't be affinitized, but that's expected (kernel property /
zero-count dormant hardware), tracked separately in `os/VERIFY.md`'s "Known gaps," not a
RP1-PCIe-MSI-wide limitation.

## F14. RT throttling vs. a busy-polling RT thread. Resolved on hardware, 2026-10-29

**RESOLVED (2026-10-29), real evidence attached.**
- audiod's RT thread spins at SCHED_FIFO 80 on core 3 and never sleeps (C1, F1).
  `kernel.sched_rt_runtime_us` caps RT tasks at 95% of each second by default
  (950000/1000000 µs); the worry was the thread getting held off up to ~50 ms once a
  second -- a guaranteed xrun -- and that `cyclictest` sleeps between samples, so it can't
  see this.
- Checked on the real Pi 5: `uname -r` is `6.18.50+rpt-rpi-v8-rt`, `sched_rt_runtime_us` is
  still the unmodified default `950000`.
- `os/rt-busycheck.c` (new, standalone, same pattern as rt-tune.sh -- not built by the
  Makefile) busy-spins on `CLOCK_MONOTONIC` with no syscalls in the hot path (unlike
  cyclictest), and logs any gap between consecutive reads over 100 µs; it also installs a
  SIGINT handler so an early stop still prints the summary instead of losing it.
- Run as `sudo chrt -f 80 taskset -c 3 ./rt-busycheck 180`. Confirmed mid-run via
  `ps -o pid,psr,rtprio,cls,comm` that it actually held `PSR=3 RTPRIO=80 CLS=FF`, so this
  wasn't silently running under weaker conditions than claimed.
- Result, two runs: **0 gaps over 100 µs** with the core otherwise idle (180 s, ~4.69
  billion samples), and again with cores 0-2 saturated by independent busy loops for the
  same 180 s (~4.50 billion samples) to simulate real contention elsewhere on the box.
  Because `CLOCK_MONOTONIC` keeps advancing regardless of which task is scheduled, any
  forced de-scheduling of this thread -- RT throttle, fair-server, anything -- would show
  up directly as a gap on the next sample once it resumes. None did, under either
  condition.
- Conclusion: on this kernel, with core 3 isolated for audiod's RT thread alone
  (`isolcpus=3`, and rt-tune.sh moves every other IRQ off it), RT throttling does not
  stall the loop in practice at the default `sched_rt_runtime_us`. No os/ sysctl change
  and no loop-side yield are needed.
- Caveat: this is 180 s, not the 48-hour soak (CLAUDE.md's test of last resort). If the
  soak ever shows xruns correlated with throttling, re-open this with that evidence.
- *Superseded 2026-12-10:* the gap test couldn't see RCU starvation. `rcuc/3` is FIFO 1,
  so it starves under the loop without the loop itself ever losing the CPU. A yield is
  now needed; see "audiod xrun storm and RCU stall".

## Stale text (Aaron's item): OsOutline.md. Fixed (2026-10-29)

**Original text (issues.md §7):** OsOutline.md §4/§5 had stale rt-tune.sh claims. §4 said
rt-tune.sh "pins the UMC202HD's xHCI IRQ(s) to core 3" (backwards -- it moves them to
cores 0-1, never core 3) and §5 stated a fictional `IRQ_THREAD_PRIO=85` contract against
audiod's unit priority (the real script sets no IRQ thread priority at all; hardirqs
preempt `SCHED_FIFO` regardless of any priority number, per C6).

**Fix:** both corrected to match the real script and `os/VERIFY.md`'s confirmed hardware
behavior. Fully closed.

## Bypass in the status block. Implemented (2026-12-05)

**Original text (ShortPlan.md, Hazel):** "Bypass: add a bypass field to `status_block`;
analyzerd freezes the solver while it's on."

**Problem.** audiod already honoured bypass from ctld's param block, but nothing
downstream could see it. analyzerd kept running its Source copy through the EQ that audiod
was no longer applying, so H(f) measured the wrong thing and the solver could move the
gains.

**Implemented:**
- `struct status_block` gains `uint32_t bypass` and `uint32_t reserved`, so it goes from
  80 B to 88 B with no padding. audiod sets `bypass` in `setup_dsp` and `poll_param`.
  An old 80 B segment is replaced by `shm_seg_create` (wrong size), and an old reader gets
  -EPROTO from `seqlock_reader_attach`.
- analyzerd attaches `/dspunit-status` read-only beside the coeff block, and drops it on
  every audiod-restart path (`audiod_new`, `detach`, and -ESTALE from `seqlock_read`).
- While `bypass` is set, the Source copy skips `eq_source()` and `solve()` returns early.
  `solve()` also returns early until the status block has been read once.
- Each change of `bypass` calls `reset_window()` and `reset_transfer()` and drops the
  next `AZ_BYPASS_SETTLE_HOPS` (2) hops. The ring trails the status read by up to about
  one hop. The solver then waits out its 64-update warm-up.
- A reattach doesn't reset anything unless `bypass` then reads differently.
  Before the first read, the Source copy runs through `eq_cur`, which is flat after an
  audiod start; that matches audiod in either bypass state.
- The STATUS line shows `EQ frozen (bypass)`.
- Docs: ProposedStructure.md §3 (field list, analyzerd as a reader) and §4 (*Bypass*).

**Evidence (lab box):** `make`, `make test` and `make asan` pass (23 test binaries).
`test_status` checks the 88 B size, the `bypass`/`reserved` offsets (80, 84) and that a
zeroed block reads `bypass == 0`.

**Still open (Aaron, ShortPlan):** the Pi check under systemd and the METERS field.

## EQ gains across restarts. Implemented (2026-12-05)

**Original text (ShortPlan.md, Hazel):** "EQ gains across restarts: persist them in the
state dir, so a restarted analyzerd doesn't re-converge from flat."

**Implemented:**
- New `analysis/eqstore.{h,c}`: a 164 B v1 file, `eq_gains`. It holds `"DSEQ"`, a u16
  version, a u16 band count, 19 little-endian f64 gains, and a CRC-32 (`storelog_crc32`).
  - `eqstore_save` writes `eq_gains.tmp`, fdatasyncs it, renames it over `eq_gains` and
    fsyncs the directory. It uses `O_NOFOLLOW` and goto-cleanup, and removes the temp
    file on failure.
  - `eqstore_load` rejects a wrong size, magic, version, band count or CRC, and any gain
    that is non-finite or outside [-12, +3] dB. The output is untouched on any failure.
- analyzerd (`analysis/main.c`):
  - At start, `eq_restore()` loads the file and also runs it through `eqd_solve`. A gain
    set the design refuses would leave `need_publish` stuck and block `solve()` for good.
  - Any failure logs and starts flat. A good file becomes `eq_db`, and the existing
    `coeff_attach` republish sends it to audiod.
  - `solve()` marks the gains dirty after a successful publish. A republish of the same
    gains doesn't. Dirty gains are saved at most once every 60 s (`AZ_SAVE_NS`), and again
    on SIGTERM/SIGINT. Save errors are counted, logged with a rate limit, and never fatal.
- Docs: ProposedStructure.md §4 (*Across restarts*).

**Evidence (lab box):**
- `make`, `make test`, `make asan` and `make memcheck` pass (24 test binaries).
- `test_eqstore` covers: the round trip (bit-exact, -0.0 included); a single flipped bit
  at every byte; each header field under a valid CRC; NaN, ±Inf and ±0.01 dB past each
  cap; a truncated, overlong or empty file; a missing file or directory; a stale `.tmp`;
  a failed save that leaves the old file intact (`.tmp` as a directory gives -EISDIR);
  `O_NOFOLLOW` on both paths; and no leaked fds.
- `analyzerd --log-dir` by hand: with no file it logs "no saved EQ gains: starting flat";
  with a valid file written by a script, "EQ gains restored"; with one byte corrupted,
  "invalid file: starting flat". SIGTERM exits 0.

**Not yet shown:** a restart on the Pi after convergence. The journal should show
"restored", and audiod should get the same gains at the coeff attach.

## audiod exit 12 (stop-drain stall). Resolved 2026-12-05

**Closes:** ShortPlan's "audiod exit 12 evidence" blocker and Hazel's stall-cause
question.

**Evidence (audioPiCS370):**
- `ps -eLo pid,tid,psr,rtprio,cls,comm`: RT thread confirmed `psr 3`, `rtprio 80`, `FF`.
  Also closes F9's EPERM check.
- `journalctl -u audiod -o short-monotonic`:
  ```
  [287.388125] systemd: Stopping audiod.service...
  [287.388777] audiod: Terminated: stopping
  [287.479653] audiod: RT thread stalled: heartbeat 175477 unchanged for 101 ms
  [287.481114] systemd: Main process exited, code=exited, status=12/n/a
  [287.481588] systemd: Consumed 1min 27.919s CPU time
  ```
  "stopping" logs first; the heartbeat freezes 91 ms later, mid-stop. CPU time
  (87.9s over an 88.6s lifetime) shows ~100% of one core the whole run.
- Startup (this run and the `BindsTo=` restart 3.6s later) logs clean and fast,
  no stall either time.

**Conclusion:** the stall only occurs during the stop drain, never at startup.
Confirms Hazel's first hypothesis -- `run_period`'s capture-ready spin has no
deadline -- not the slow-first-lock theory.

**Separately ruled out:** ShortPlan's "Supply load exceeded" power hypotheses.
`vcgencmd get_throttled` = `0x0`, `max_current` = 5000, no undervolt/over-current
dmesg lines, `pmic_read_adc` nominal unplugged and plugged. One `xhci-hcd` buffer
overrun burst on ep4 at UMC202HD enumeration, never repeated -- unrelated to
power, no fix needed.

## ui. Implemented (2026-12-06)

**Original text (ShortPlan.md, Hazel):** "`ui/`: treat an unchanged METERS `heartbeat` as
'audiod down', since the segments outlive audiod. Blocked on the ctld.sock decision."

**Problem.** ui/ was empty. After an audiod kill -9 or an unplug, ctld keeps serving
`GET_METERS` from the frozen status block, so a reply that parses fine says nothing about
audiod.

**Implemented** (Python 3.9-compatible, stdlib only):
- `ui/liveness.py`: pure, with no I/O. A heartbeat frozen for `DOWN_S` = 0.5 s gives one
  DOWN; the next change gives BACK; a value that goes backwards gives RESTARTED.
  - Why 0.5 s: audiod exits itself after `STALL_MS` = 100 ms, and ui polls every 50 ms,
    so this is 5×`STALL_MS` and 10 polls.
  - `ERR 4` and a lost ctld connection reset the baseline, so neither gives a false BACK
    or RESTARTED.
- `ui/ctld_client.py`: the parsers, plus one asyncio connection serialised by a lock.
  METERS with 9 or 10 fields is accepted (the 10th is Aaron's pending `bypass`).
- `ui/ws.py`: a minimal RFC 6455 server side. Client frames must be masked; it rejects
  fragmentation and frames over 1 KiB.
- `ui/server.py`:
  - listens on port 8080; serves `GET /` and `/ws` (up to 8 clients); an Origin that
    doesn't match Host gets 403;
  - polls `GET_METERS` at 20 Hz, and `GET_PRESET`/`LIST_PRESETS` at 1 Hz;
  - forwards `SET_BYPASS`/`SET_PRESET`/`SET_CEILING`, checking only their shape;
  - logs liveness changes in analyzerd's wording;
  - supervision: READY=1, WATCHDOG=1 every 5 s from the poll loop, and the procstat-style
    heartbeat line at 30 s, then every 10 min;
  - exit codes: 0 stop, 1 internal, 2 args/page, 3 can't listen.
- `ui/static/index.html`: meters, a status banner, and the controls. It makes no
  external fetches.
- Docs: ProposedStructure.md §3 (ui row), §5 (ui's outage view, heartbeat line), §6,
  Verification; Terminology.md (ui).

**Evidence (lab box):**
- `python3 -m unittest discover -s ui/tests`: 31 tests pass. They cover liveness, the
  parsers, the RFC 6455 §1.3 accept key, frame lengths 0-65536, and the rejected frames.
- `make`, `make test` and `make asan` pass (no C changed).
- End to end: a real `ctld --socket` and a scratch fake audiod that writes
  `/dspunit-status`:
  - no audiod: `no_status`;
  - fake running: `up`, with meters;
  - `kill -9`: `down` about 0.6 s after the kill, logged as
    `audiod down: status heartbeat 1530 unchanged for 500 ms`;
  - restart: `audiod restarted: heartbeat 1530 -> 73` and `audiod back after 1000 ms`;
  - `SET_BYPASS 1` returned OK; a bad preset got `ERR 2 no such preset`; a string ceiling
    was refused by ui;
  - HTTP: 200, 404, 405, and 403 for a foreign Origin;
  - ctld kill and restart: `ctld_down`, then it reconnected;
  - SIGTERM: exit 0.

**Not yet shown:** a run on the Pi as `dspunit`, and a ui.service unit (Aaron).

## audiod xrun storm and RCU stall on core 3. Fixed in code (2026-12-10)

**Original text (BringUpNeeds.md §7-8, Aaron, flagged for Hazel):**
- §7: a continuous xrun storm (`xrun: 234873 total`, `hops 0/0`). With the unbounded
  spin it went away (`xruns=0` over 59983 periods).
- §8: with the deadline widened to 8 periods (f94026d) there were no xruns, but an
  `rcu_preempt self-detected stall on CPU 3, Comm: audiod` appeared at t=28 s with
  `isolcpus=3` set.
- §6 adds that `nohz_full=3 rcu_nocbs=3` are ignored ("Unknown kernel command line
  parameters"), so `rcuc/3` stays on core 3.

**Cause, from that evidence (taken as given per Hazel, 2026-12-10):**
- **Storm:** `wait_capture()`'s deadline starts about 50 µs before the boundary.
  plan.md F1 already notes that the first period after `snd_pcm_start` takes a few ms.
  With a one-period deadline every relock times out, so a single xrun never stops.
- **Stall:** a FIFO-80 thread that never sleeps starves the FIFO-1 `rcuc/3`. The storm's
  relocks (drop/prepare) gave `rcuc/3` time to run. Once the widening stopped the storm,
  the stall surfaced.

**Fix (`src/audio/main.c`, `src/common/pace.{h,c}`):**
- `wait_capture()`/`wait_playback()`: the steady-state deadline stays at
  `AUDIOD_STALL_PERIODS` = 8. The first capture wait after a lock gets
  `AUDIOD_FIRST_WAIT_NS` = 50 ms, which is under `STALL_MS`, so a stuck start still
  relocks instead of exiting 12.
- `run_period()`: before the clock spin, `sleep_to_poll()` sleeps with an absolute
  `clock_nanosleep` until `pace_sleep_until()`, which is the poll point minus
  `PACE_WAKE_NS` (100 µs, proposed). That leaves about 300 µs of each 0.5 ms period for
  `rcuc/3`. A late period skips the sleep. An error other than EINTR goes through
  `classify()` to exit 1.
- Aaron's 2026-12-05/09 SUGGESTED FIX and DIAGNOSTIC comment blocks, and the
  commented-out unbounded spin, were replaced by plain comments.
- Docs: plan.md C1 and F1 amendments; ProposedStructure.md §2.

**Evidence (lab box):** `make` passes. `make test` and `make asan` pass with exit 0
(26 test binaries each, 0 failures), including the new `test_sleep_until`.

**Not yet shown:** a hardware run (Aaron, ShortPlan): ≥30 min with live signal, no
`rcu_preempt` lines, and the heartbeat's `xruns=` flat after startup.

## `coh: nan` with a valid delay. Closed (2026-12-10)

**Original text (ShortPlan.md, Hazel):** "`coh: nan` with a valid delay (needs Aaron's
record and journal). Likely by design..."

**Evidence (BringUpNeeds.md §7, Aaron, 2026-12-09):** these records, with no storm
present:
```
seq 27346 ... hops 12/12 src -45.4 rms ... sys -85.0 rms ... delay 9.34 ms coh nan ... resets 0
seq 27363 ... hops 12/12 src -45.4 rms ... sys -83.3 rms ... delay 4.07 ms coh nan ... resets 0
seq 37099 ... hops 11/11 src -44.2 rms ... sys -86.2 rms ... delay 20.61 ms coh nan ... resets 0
Status: "analysing: delay 4.88 ms, transfer: waiting for a trusted delay"
```

**Conclusion:** this matches the "peak < `AZ_PEAK_MIN`" signature: `resets 0`, no
reset journal line, and the status still waiting for a trusted delay.
- The system mic is about 40 dB under the source, near the noise floor.
- The GCC-PHAT delay wanders between 4 and 21 ms, never reaches `AZ_PEAK_MIN` (0.3,
  analysis/main.c:80), and `transfer()` is never reached.
- Coherence stays NaN, as designed (summary.h).

There is no code change. A real `coh` needs the mic to hear audiod's output, as
ShortPlan's Notes describe.

## dsp-architecture.png re-export (issues.md §7, Hazel). Fixed (2026-12-10)

**Original text:** "`images/dsp-architecture.png` needs re-exporting from
`images/dsp-architecture.svg` ... No SVG-rendering tool was available to do the
re-export in that session."

**Fix:** `rsvg-convert -z 2` on the lab box gives 3400×2744, the same 2× size as the
2026-10-29 export. The render was checked visually.

**SVG text updated the same day** to match the 2026-12-10 RT-loop fix, then exported
again at the same size:
- RT thread box: "time-gated poll of the mmap hw ptr (B)" became "sleep → time-gated
  poll of the hw ptr (B)", and "no blocking syscalls" became "sleeps each period so
  rcuc/3 runs".
- Kernel box: `isolcpus=3 nohz_full=3 rcu_nocbs=3` became `isolcpus=3 (nohz_full/rcu_nocbs:
  ignored by this kernel)` (BringUpNeeds.md §6).

A crop of both regions was checked visually: everything stays inside its box.

## soakcheck: kernel RCU stalls and xrun growth. Implemented (2026-12-10)

**Problem:**
- `tools/soakcheck.py` read only the units' journals (`journalctl -u`), so the kernel's
  `rcu_preempt ... stall` lines (BringUpNeeds.md §6, §8) never reached it.
- audiod's `xruns=` counter was only shown in the report table, not checked.
- A soak that stalled CPU 3 or had an xrun storm could still pass.

**Implemented (`tools/soakcheck.py`):**
- A second `journalctl -k -o short-iso-precise --since <start>` call, saved as `kernel.log`
  next to `journal.log`. It's a separate call because `-k` with `-u` would return
  nothing. If the read fails, `kernel-rcu` fails rather than being skipped.
- **`kernel-rcu`:** fails on any `rcu_... detected stall(s)` or `self-detected stall`
  line. The detail gives the count, the first time, and the `CPU: n ... Comm:` line.
- **`xruns`:** audiod's heartbeat `xruns=` growth, measured per instance and starting
  from each start's first heartbeat.
  - A startup line, uptime going back, or the counter dropping starts a new instance.
  - The check fails if growth is above `--xrun-max`, which defaults to 0 (the soak
    target).
- Offline: `--check-log J --check-kernel-log K`. Without `--check-kernel-log`,
  `kernel-rcu` reports SKIP.
- The root-required error now says `ctld.sock` is 0660, not 0600.

**Evidence (lab box):**
- `python3 -m unittest discover -s tools/tests`: 17 tests pass. They use synthetic
  journals in the Pi's line formats and cover:
  - both stall forms, the startup xHCI overrun transient (passes), and a missing or
    unreadable kernel log;
  - xrun growth, a counter reset across a restart, startup xruns, and `--xrun-max`;
  - the `--check-log` command line end to end.
- ui's 31 tests still pass.
- `make`, `make test` and `make asan` pass (26 binaries each; no C changed).

**Not yet shown:** a run on the Pi (needs Aaron's `make soakcheck` target), and
`make test` running the Python suites (Makefile, Aaron; see ShortPlan).
