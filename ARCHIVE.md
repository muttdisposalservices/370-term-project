# Archive: design history, decisions and hardware evidence

**History only. DESIGN.md and EVALUATION.md are the sources of truth;** where this file
disagrees with them, they win. Open work lives in final_plan.md.

On 2026-12-10 the project's planning and tracking docs were consolidated into this one
file. Each part below is a **verbatim copy** of one former file, as committed at d2a58c9,
under a heading naming that file. Nothing was edited inside the parts, so line references,
dates and wording are exactly as they were. Links between the old files (e.g.
`[plan.md](plan.md)`) now point at the matching part of this file.

**Citations.** Code comments cite this file as `ARCHIVE.md/<old file> <section>`, e.g.
`ARCHIVE.md/plan.md C11` means the C11 entry in the "plan.md" part, and
`ARCHIVE.md/BringUpNeeds.md §7` means §7 of the "BringUpNeeds.md" part. An older citation
of plain `plan.md C11` (or `discrepancies/plan.md`) means the same place.

| Part | Former file | What it holds |
|---|---|---|
| 1 | ProposedStructure.md | the original design walkthrough DESIGN.md was built from; its rationale and derivations were folded into DESIGN.md on 2026-12-10 |
| 2 | discrepancies/plan.md | the decision record, by ID (C1-C16, F1-F11, Mechanism D), with build and test status |
| 3 | discrepancies/issues.md | the last open-issue list (C13, C17, F9, F12, H2) with its legend and partial measurements |
| 4 | discrepancies/resolved_issues.md | original issue text and dated evidence for every closed item |
| 5 | discrepancies/BringUpNeeds.md | raw Pi bring-up logs, 2026-12-06 to 12-09: the RCU stall, dead `rcu_nocbs`, the xrun storm |
| 6 | discrepancies/OvernightSession-2026-12-09.md | confidence-rated summary of the 2026-12-08/09 overnight session, with its commit list |
| 7 | discrepancies/ShortPlan.md | the M3 checkpoint tracker as last kept (superseded by final_plan.md) |
| 8 | rework.md | the UMC202HD-vs-requirements argument, with spec sources and links |
| 9 | Terminology.md | the project glossary |

Evidence recorded after the consolidation goes in the last section, "Evidence after
2026-12-10", at the end of this file.


---

<!-- ===== Part 1: verbatim copy of ProposedStructure.md (d2a58c9) ===== -->

# ARCHIVE.md/ProposedStructure.md

# DSP unit: proposed OS structure (walkthrough)

## Context
This is a walkthrough of how the OS and software are laid out on the Pi 5 for the
Source-vs-System correcting processor, using the listed parts. A Makefile, `src/`, `os/`
and `systemd/` now exist alongside PROBLEM.md, Components.md and CLAUDE.md; this remains a
design proposal for anything not yet implemented (CLAUDE.md: multi-file work is planned
first).

## 1. Signal path and clock domain (hardware → kernel)
*(Revised: the custom ADC/DAC board below was folded into a single off-the-shelf USB
interface, now decided as the Behringer UMC202HD -- see Components.md, images/Schematic.svg and
rework.md for how that decision was reached.)*
```
Desk ─► UMC202HD input 1 (combo XLR/TRS, line) ──┐
                                                  ├─► internal ADC (L=Source, R=System) ─USB─► Pi 5 (xHCI host)
Mic  ─► UMC202HD input 2 (combo XLR/TRS, MIDAS preamp) ┘                                         │
                                                                                                  ▼
          TRS→XLR adapter cables ◄── UMC202HD internal DAC ◄──USB isochronous OUT── audiod
```
- **One stereo ADC for both sensors, now inside the UMC202HD.** Source and System are sampled
  on the same clock edge inside the interface, so the two channels can never drift apart,
  and no delay is introduced by the *sampling* step itself. The System mic, however, hears
  the *processed output* coming back out of the room, not the raw Source signal, so the
  measured lag between the two channels is one total delay: the output-path latency
  (audiod + USB + converters, ≈6-8 ms unverified planning range -- see §4) plus the room's
  acoustic travel time (≈10-100 ms at ~343 m/s). The delay search bounds the *sum* at
  100 ms, so the usable acoustic path is ≈ 92-94 ms (§4).
- **Clock topology:** the UMC202HD's internal ADC/DAC share one clock, entirely internal to
  the interface and not Pi-configurable. The Pi only sees the negotiated result over USB
  Audio Class 2.0 (isochronous IN/OUT), handled by `snd-usb-audio`, not by a kernel clock we
  own. Sample rate is negotiated up to the interface's 192 kHz ceiling; target 96 kHz
  (VERIFY against the device).
- **Kernel side:** no device-tree overlay, no I2S, no vendor driver. `snd-usb-audio` (stock
  driver) enumerates the UMC202HD as one ALSA card with 2 capture channels and 2 playback
  channels over USB.
- **Capture/playback linkage.** `snd-usb-audio` exposes capture and playback as separate
  ALSA PCMs, and the UMC202HD uses implicit feedback: by USB Audio Class 2.0's definition
  of that mode, the playback (OUT) endpoint's rate is derived by the host from the
  capture (IN) endpoint's packet pattern, so playback cannot lock onto a timing reference
  that isn't running yet. Start sequence is therefore forced, not a free choice: open and
  `snd_pcm_prepare` both PCMs, start capture, let it run long enough to establish a stable
  pattern, then start playback (VERIFY the settle time on hardware). A simultaneous
  `snd_pcm_link()`-style trigger isn't appropriate here for the same reason. **Any xrun
  in either direction stops and relocks both streams** through this same sequence --
  a capture xrun destroys playback's clock reference outright, and a playback-only xrun
  is handled the same way for one code path, even though capture itself was unaffected
  (see §5).
- **DECIDED (2026-10-29): negotiation and stream thresholds (plan.md C14-C16).**
  - *Rate and period.* hw_params sets exactly 96 kHz (no resampling) and 48 frames, else
    96, with a 2-period buffer. Capture and playback must agree on all three. Anything
    else is a config error, exit 20 (§5).
  - *Format.* S32_LE, S24_3LE or S24_LE, per PCM. Conversion is picked once per lock:
    int → float64 for the biquads, float32 for the raw ring push, and float64 → int with
    round and clamp (NaN or ±Inf → 0) for playback.
  - *sw_params, set on purpose on both PCMs:*
    - `stop_threshold` = buffer size, so a hung or dead audiod underruns and the stream
      stops within about 1 ms;
    - `start_threshold` = boundary, so the playback silence pre-fill can't autostart
      playback before capture settles;
    - `avail_min` = one period.
- **Known quirk:** a one-time "clock source N is not valid" dmesg line at USB probe, tied to
  implicit-feedback-mode support on the UMC 202/204/404 HD series. Fixed upstream around
  kernel 5.19+. **CONFIRMED closed on real hardware (2026-10-29), not just inferred from
  kernel version:** forced a fresh USB probe (unplug/replug while watching `dmesg`) on
  `linux-image-rpi-v8-rt` 6.18.50+rpt-rpi-v8-rt -- the message never appears.

## 2. Base OS configuration
Everything in this section is versioned under `os/` and `systemd/` and installed by
`make deploy`. Nothing is hand-edited on the Pi.
- Raspberry Pi OS Lite (64-bit) with the **PREEMPT_RT** kernel (mainline RT, 6.12+).
  PREEMPT_RT is a build-time option, so it has to come from a kernel package, not a setting.
  - Install the prebuilt RT kernel from apt. Forum reports give `linux-image-rpi-v8-rt`
    (labelled experimental, boots on Pi 5). Confirm the exact name with
    `apt search linux-image-rpi` on the Pi before recording it here.
  - `apt-mark hold` the RT kernel package so `apt upgrade` can't swap it out during
    development or the 48 h soak. Release the hold only on purpose, then re-verify.
  - After every deploy, confirm PREEMPT_RT via `uname -v`/`cat /proc/version` (both should
    show `PREEMPT_RT`) and `grep PREEMPT_RT /boot/config-$(uname -r)` (`CONFIG_PREEMPT_RT=y`).
    **Not** `/sys/kernel/realtime` -- confirmed absent on `linux-image-rpi-v8-rt`
    6.18.50+rpt-rpi-v8-rt despite `CONFIG_PREEMPT_RT=y` being true (that sysfs entry is a
    downstream Debian/SUSE/RHEL ksysfs.c patch, not something upstream RT carries
    automatically -- see `os/VERIFY.md`). This catches a deploy where the Pi silently boots
    a non-RT kernel.
  - Confirm the benefit by measurement: `cyclictest` worst-case latency on core 3 under
    load must sit well below the 0.5 ms period (target < 100 µs). Forum reports show
    no gain in some setups, so don't assume one.
  - Fallback if no usable package exists: build the Pi kernel with
    `bcm2712_rt_defconfig` (RT is in the source tree since 6.12, so no patches are
    needed), with the build notes in `os/kernel/`.
- Cmdline `isolcpus=3 nohz_full=3 rcu_nocbs=3` (`os/cmdline.txt`). Core 3 belongs to the
  audio thread only.
- **DECIDED (2026-10-28): no IRQ is pinned to core 3, including the xHCI one.** An
  earlier draft pinned the USB xHCI completion IRQ to core 3 on the theory that it needed
  to be near the RT thread it updates. It doesn't: audiod no longer blocks on it (it polls
  the mmap hw pointer in memory, mechanism B below), and a hardirq write is visible across
  cores via cache coherence in well under a period. Co-locating it would instead be a
  self-inflicted jitter source -- a hardirq preempts even `SCHED_FIFO`, and this one fires
  on every USB completion (2000/s, i.e. every 0.5 ms, the RT loop's own period), directly
  against "core 3 belongs to the audio thread only." It would also have required pinning
  one device's endpoints independently of the rest of the shared RP1 xHCI controller's
  IRQ, which the controller doesn't support. So the xHCI completion IRQ gets no special
  case: it moves to cores 0-1 along with every other IRQ, and `irqbalance` is disabled so
  nothing drifts back onto core 3. Whether RP1's PCIe-MSI IRQs accept an affinity change
  at all is a **VERIFY** that already applied to "every other IRQ" generically, not a new
  risk this decision introduces. Set the CPU governor to `performance` so
  frequency-scaling transitions can't add latency. Both are done by `os/rt-tune.sh`, a
  shell script (Python is not allowed outside `tools/`/`ui/`). It runs from the
  `systemd/rt-tune.service` oneshot, which is ordered before audiod. The Pi's active
  cooler (Components.md) keeps full clock from thermal throttling during the 48 h soak.
- **The RT loop paces itself by polling, not blocking (mechanism B).** Each period audiod
  checks the ALSA hw pointer instead of calling `poll()`/`snd_pcm_wait()`, so there's no
  scheduler wakeup round-trip. On arm64 that check is a real `SNDRV_PCM_IOCTL_SYNC_PTR`
  ioctl, not an mmap-only read (confirmed on hardware, issues.md F1) -- the time-gating in
  F1 below means it only runs a few times per period, not continuously. Core 3 is isolated
  for audiod alone, so there's no other work the CPU time freed by blocking could go to;
  polling spends that time on tighter, more deterministic period-boundary detection
  instead. The xHCI completion IRQ, which now runs on cores 0-1, not core 3 (above),
  still fires on every USB completion -- it just updates the hw pointer that the spin
  loop reads, rather than waking a sleeping thread. Since audiod never waits on it, it
  doesn't need to share a core with the thread it updates.
  - **DECIDED (2026-10-29): the poll is time-gated (plan.md F1).** The loop spins on
    `clock_gettime(CLOCK_MONOTONIC)` (vDSO, no syscall) until about 50 µs before the
    predicted boundary, re-anchored every period. Only then does it poll
    `snd_pcm_avail_update()`, never `snd_pcm_avail()`. On arm64 the hw-pointer check is a
    real ioctl (`SNDRV_PCM_IOCTL_SYNC_PTR`) that takes the stream lock -- confirmed on
    hardware (issues.md F1). Time-gating keeps it to a few calls per period, not
    continuous.
    - **Amended 2026-12-10:** before the clock spin, the loop sleeps
      (`clock_nanosleep`, absolute) until `PACE_WAKE_NS` (100 µs) before the poll point.
      Core 3 is not idle apart from audiod: `rcu_nocbs=`/`nohz_full=` are ignored by this
      kernel, so `rcuc/3` (FIFO 1) lives there, and a FIFO-80 thread that never sleeps
      starves it into an RCU stall (discrepancies/BringUpNeeds.md §6, §8).
    - The loop gates on the capture PCM's avail.
    - Each re-anchor is backdated by the frames already past the boundary:
      anchor = now − (avail − period) frames. So a late detection (a delayed loop, or
      several periods pending) doesn't push the next window late, and a backlog is
      processed straight away.
    - USB's hw pointer moves in packet-sized steps, so the backdate can over-correct
      slightly. That only opens the window early.
    - The first period after `snd_pcm_start` polls for a few ms while the first URBs
      complete, once per lock (`src/common/pace.h`).
- systemd is the **supervisor**. Each daemon is `Type=notify` with `WatchdogSec=10` and
  `Restart=on-failure`, and sends `WATCHDOG=1` every 5 s (half the interval). The
  watchdog covers the CLAUDE.md heartbeat requirement and catches hangs. Clean exit codes
  come from the §5 restart policy and its exit-code table, not from the watchdog. audiod
  sends `READY=1` once its shm segments exist and both PCMs are locked, before unmute.
  ctld is ordered after it and the unmute needs ctld, so waiting for unmute would
  deadlock. `TimeoutStartSec=15s` (plan.md F2). For
  single-threaded daemons (analyzerd, ctld), scheduling setup goes in the unit files,
  not in code. Both stay `SCHED_OTHER` (no `CPUSchedulingPolicy=`), and analyzerd gets
  `CPUAffinity=2` (plan.md F6).
  audiod's unit sets only `LimitMEMLOCK=infinity` (for `mlockall`) -- no
  `CPUAffinity=`/`CPUSchedulingPolicy=`, see below for why. Open every fd with
  `O_CLOEXEC` so restarts don't leave orphaned fds.
- **audiod's watchdog ping comes from a non-RT thread**, because `sd_notify` can block and
  the RT loop makes no blocking syscalls (it still makes non-blocking ones, e.g. the ALSA
  mmap ioctls). That thread sends `WATCHDOG=1` only if the status-block
  heartbeat counter has advanced since its last check, so a stuck RT loop still trips the
  watchdog. If the heartbeat stalls for about 100 ms, the thread logs why and exits with
  code 12 (§5), so systemd restarts audiod at once instead of after `WatchdogSec`. It
  never calls alsa-lib on the RT thread's handles (plan.md C14).
  - The stall timer arms on the first observed heartbeat change, not on the first check.
    A slow but healthy startup (PCM open, hw_params, the capture settle) can't trip it,
    and a hang before the first heartbeat is caught because `READY=1` is never sent
    (`TimeoutStartSec`).
  - Once armed, any 100 ms gap trips it, so the RT thread bumps the heartbeat inside its
    settle and relock loops too.
  - A failed status read counts as no progress.
  - The age runs from when a change was observed, so a delayed watchdog thread detects a
    stall late but never reports a false one (`src/common/stall.h`).
  - **DECIDED (2026-10-28): audiod's RT thread pins itself in code; nothing demotes the
    non-RT thread.** A unit-file `CPUAffinity=`/`CPUSchedulingPolicy=fifo` would apply to
    the whole process at `exec`, and every subsequently `pthread_create`'d thread inherits
    that as its default -- systemd has no syntax to target one thread of a multi-threaded
    process. Setting it at the unit level would therefore leave the watchdog/logging
    thread at SCHED_FIFO 80 on core 3 unless it remembered to demote itself, which is the
    dangerous default to ship: a forgotten demotion silently puts a thread that does
    blocking journald writes on the one core `isolcpus=3 nohz_full=3 rcu_nocbs=3` is
    supposed to reserve for the RT loop alone, and the failure only shows up as rare
    jitter during the soak, not as an obvious startup error.
    Instead, audiod's RT thread calls `pthread_setschedparam(SCHED_FIFO, 80)` and
    `pthread_setaffinity_np()` (core 3) **on itself** right after it starts. The
    watchdog/logging thread gets no special treatment: it stays at the default
    `SCHED_OTHER` and default affinity, and since `isolcpus=3` already removes core 3 from
    the kernel's general scheduling domain, an unaffined thread won't land there on its
    own. If a third thread is ever added, it's safe by default without anyone having to
    remember to demote it. `mlockall()` is process-wide, so which thread calls it doesn't
    matter and stays unaffected by this split.
- **DECIDED (2026-10-29): unit files (plan.md C13, F9, F11).**
  - *User.* All three daemons run as one system user, `dspunit`, not root. A system UID
    is never subject to logind's `RemoveIPC`, and `DynamicUser=` isn't used because it
    implies `RemoveIPC=yes`. audiod adds `SupplementaryGroups=audio`, `LimitRTPRIO=80`
    and `LimitMEMLOCK=infinity`. Segments are mode 0600. rt-tune.service stays root.
  - *Device.* audiod is `BindsTo=`/`After=dev-umc202hd.device` and
    `WantedBy=dev-umc202hd.device`, so an unplug stops it and a replug starts it again.
    The device unit comes from a udev rule in os/ that tags the ALSA card.
  - *Tuning.* audiod `Wants=`/`After=rt-tune.service` for now, so a spurious rt-tune
    failure costs jitter, not all audio. It moves to `Requires=` once rt-tune.sh fails
    only on real tuning failures.
- No outbound networking (graded boundary, CLAUDE.md), **for the deployed product.**
  `os/nftables.conf` accepts inbound traffic only from the LAN subnet, and only to two
  ports: the UI port and SSH. SSH is there for `make deploy` and is key-only
  (`PasswordAuthentication no`, set in `os/sshd_config.d/`). Replies on those connections
  are allowed. Everything else, inbound or outbound, is dropped: no NTP, mDNS or DNS, and
  the Pi never starts a connection. Logs use monotonic timestamps, and the Pi is addressed
  by its LAN IP.
  - **DECIDED (2026-10-28): apt happens once during bring-up, before this firewall is
    ever loaded; `make deploy` never installs packages.** The RT kernel (above) comes from
    apt, which needs outbound HTTP(S) and DNS -- exactly what this firewall drops. The
    graded "no network calls" rule (CLAUDE.md) is about the running *product*, not the
    one-time step that puts an OS and RT kernel on the SD card before the product exists.
    Sequencing is forced by the Makefile itself: `make deploy` is copy-only
    (`Makefile:230-260`) and its printed install steps never touch apt, so by construction
    the RT kernel has to already be on the Pi before `make deploy`/`nftables` enter the
    picture at all. In order: flash Raspberry Pi OS Lite, boot it on an open network,
    `apt update && apt install` the RT kernel package and `apt-mark hold` it (both
    one-time, over that normal unfirewalled connection), *then* run `make deploy` and
    enable `os/nftables.conf` (the Makefile's own printed steps already warn to keep a
    console session open before that, since a bad rule can lock out the only SSH path --
    see `os/VERIFY.md`). If the RT kernel package is ever swapped later, repeat the same
    bootstrap -- unhold, update, re-hold -- before the firewall is (re-)enabled, then
    re-run the Verification checklist below.

## 3. Processes (the "multi-process" mechanism)

| Process | Lang / dir | Sched / core | Job |
|---|---|---|---|
| **audiod** | C17, `src/audio/` | RT thread: SCHED_FIFO 80, core 3 (self-pinned in code, §2); non-RT thread: SCHED_OTHER, cores 0-1 (default affinity, not pinned); `mlockall` (process-wide) | ALSA `hw:` mmap full-duplex loop, paced by polling the mmap hw pointer each period (mechanism B) rather than blocking in `poll()`/`snd_pcm_wait()`. Per period it reads L/R, applies the current EQ biquads (19 × 1/3-octave, float64) and the **limiter** to Source, writes to the DAC, and pushes raw L/R into the analysis ring. No malloc and no logging in the loop. The only blocking syscall is one timed sleep per period, which lets core 3's `rcuc/3` run (§2, F1 amendment 2026-12-10). |
| **analyzerd** | C17, `analysis/` | SCHED_OTHER, core 2 (`CPUAffinity=2` in the unit, plan.md F6) | Reads the ring and estimates the acoustic delay between Source and System (GCC-PHAT, `analysis/gccphat.c`). It then computes the smoothed transfer function H(f) = System/Source (`analysis/xfer.c`) from Source delayed by that amount (§4) and derives *bounded* EQ corrections. These are published as a new coefficient set. Analysis uses a 32768-point FFT (our own radix-2, `src/common/fft.c`, plan.md F5) with a hop of 8192 (341 ms window, 2.9 Hz bins, ≈ 11.7 analyses/s). H(f) is reduced to the EQ's 19 third-octave bands, with edges 100·2^(b/3) Hz up to 8 kHz (centres 112 Hz–7.2 kHz). This is the graded "intelligence" and is all our code. |
| **ctld** | C17, `src/ctl/` | SCHED_OTHER, cores 0-1 | Control plane on a Unix domain socket: presets, limits, bypass, meters. It translates UI requests into parameter writes and is the only producer of the param block. It samples the status block at 20 Hz and serves meters to the ui. Always a separate daemon from the UI: the UI is Python and never maps shm, ctld is the sole producer of the shm param block, and CLAUDE.md keeps graded mechanisms out of Python. |
| **ui** | Python, `ui/` | cores 0-1 | LAN web interface. It talks only to ctld's socket and never maps shm. It pushes meters to the browser over a WebSocket at 20 Hz. **No graded mechanism lives here.** Implemented (2026-12-06), stdlib only, since the Pi has no websocket package and apt is out once the firewall is up (§2). `ui/server.py` listens on port 8080 (`--port`) and serves one page (`ui/static/index.html`) plus `/ws`. It forwards bypass, preset and ceiling requests to ctld, which validates them. audiod's liveness comes from the METERS heartbeat (§5). |

### IPC (all in shared memory via `shm_open`)
audiod creates all four segments; analyzerd and ctld only attach, and attach again by name
if audiod replaces a segment (`src/common/shm.h`, §5, resolved_issues.md C12).
- **audiod → analyzerd:** a lock-free SPSC ring of interleaved (Source, System) float32
  frames, 2^17 frames long (1 MiB, ≈ 1.37 s). That is slack for a late reader only.
  analyzerd copies each 8192-frame hop out, and keeps the analysis window and the
  delayed-Source history (§4) in its own 49152-frame buffer, not in the ring. audiod pushes 48 frames (384 B) per period at 2000 periods/s,
  i.e. 768 KB/s (target period size -- see §3 data-flow rates, 96 frames as fallback).
  If the analyzer falls behind, the *reader* drops frames and counts them. audiod never
  waits, which keeps the no-drop guarantee intact on the audio path. audiod stores a
  `claim` counter before writing each chunk and a `commit` counter after it. The reader
  copies frames below `commit`, then re-checks `claim`: if the writer has reached its
  frames, even mid-chunk, the copy is discarded (`src/common/ring.c`, resolved_issues.md C9).
- **analyzerd → audiod:** a **triple-buffered** coefficient block (19 biquads × 5
  float64 coefficients = 760 B; ≤ 1.5 KB/s at the maximum publish rate). analyzerd
  publishes only when an estimate passes its gates (Source loud enough, coherence high
  enough, change big enough), and never more than about once every 0.5–1 s. Each side
  privately owns one slot, and a shared atomic word names the third (the "middle") plus a
  fresh flag and a generation (`src/common/tbuf.c`, resolved_issues.md C8). To publish, analyzerd
  fills its own slot and swaps it into the middle with the flag set. audiod loads the word
  once at the start of each period. Only if the flag is set does it swap its slot for the
  middle and copy the new coefficients into private state. It then ramps from the old to the
  new coefficients over that period using only private copies, so it never holds a second
  slot. analyzerd therefore always has a slot of its own to write.
- **ctld → audiod:** a second **triple-buffered** param block, `struct param_block` in
  `src/common/param.h` (bypass, limiter ceiling in dBFS), with ctld as its only
  producer. Presets stay entirely on ctld's side: it resolves a preset to concrete
  bypass/ceiling values before publishing, so audiod never sees a preset id. A triple
  buffer allows only one writer, so ctld can't share analyzerd's coefficient block.
  audiod loads both indices once per period, so reading stays wait-free. ctld publishes
  on change, capped at 50/s. Bypass and limits keep working while analyzerd is down.
  After an audiod restart, both producers get `-ESTALE`, reattach and republish their
  full current state; audiod stays muted until ctld's republish arrives and passes
  `param_valid()` -- magic/version first, so a zeroed (never-published) slot is
  rejected regardless of what its other fields contain (§5, C11, resolved_issues.md C11).
- **audiod → ctld:** a meter/status block, `struct status_block` in
  `src/common/status.h` (peaks, gain reduction, xrun count, heartbeat counter,
  `mute_state` and `mute_reason`, separate rejected-block counts for coeff and param
  blocks, and `bypass`). audiod writes it every period (2000/s target) and ctld samples
  it at 20 Hz.
  - Meters are linear and windowed, not per period: each publish covers the last two
    50 ms windows (`METER_WINDOW_MS`) and carries a window index. So a 20 Hz reader sees
    every sample, and can tell when it skipped or re-read a window.
  - A single-writer seqlock (`src/common/seqlock.h`) protects it from torn reads. Its
  other readers are audiod's own watchdog thread and analyzerd, which reads only
  `bypass` (§4). soakcheck reads status through ctld's socket, not shm
  (resolved_issues.md C10).

### Data-flow rates (decided 2026-10-26, fs = 96 kHz)
| Flow | Rate |
|---|---|
| UMC202HD's internal ADC/DAC clock (shared inside the box) | fixed by the hardware, not Pi-configurable |
| Pi 5 (RP1 xHCI host) ↔ UMC202HD enumeration (USB Audio Class 2.0, `snd-usb-audio`) | at boot / hotplug |
| UMC202HD → Pi 5, capture (L = Source, R = System) | USB isochronous IN, 96 kHz (VERIFY against UMC202HD) |
| Pi 5 → UMC202HD, playback (mono on L + R) | USB isochronous OUT, same rate as capture |
| RP1 xHCI host ↔ ALSA mmap buffer ↔ audiod | rate set by ALSA period/buffer config (VERIFY round-trip via loopback) |
| RP1 xHCI completion IRQ (cores 0-1, not core 3) → updates ALSA hw pointer (audiod polls it, never blocks) | rate set by period size (VERIFY in `/proc/interrupts`) |
| audiod RT loop | 48 frames = 0.5 ms, 2000 periods/s -- confirmed accepted on hardware, both directions (issues.md H1); no 96-frame fallback needed |
| audiod → SPSC ring | 2000 pushes/s × 384 B = 768 KB/s |
| ring → analyzerd | ≈ 11.7 analyses/s (hop 8192) |
| analyzerd → coeff triple buffer | ≤ 1–2 publishes/s, 760 B each, gated |
| ctld → param triple buffer | event-driven, capped at 50/s |
| audiod → status block | 2000 writes/s target |
| status block → ctld → Unix socket → ui | 20 Hz |
| ui ↔ LAN browser | WebSocket push 20 Hz (a few KB/s); control requests at human rate |
| every daemon → systemd `WATCHDOG=1` | every 5 s (`WatchdogSec=10`) |
| audiod non-RT thread → journald | event-driven (xruns etc.), target 0 during the 48 h soak |
| audiod → UMC202HD DAC via ALSA playback buffer (silence, software mute) | on events: silence at teardown/startup, no GPIO mute pin |

## 4. Why this layout addresses "The risk" (latency)
- **Output latency is dominated by audiod, but not only by audiod.** The total is ADC
  filter delay + USB isochronous buffering (interface + host queue) + period size ×
  periods + DAC filter delay. audiod's own share, at 96 kHz with 48-frame periods × 2
  (target; 96 frames as fallback -- see §3), is about 1.0 ms. The USB + converter share is
  not audiod's to control and has not been measured on our Pi/kernel/config. Third-party
  measurements of this same interface give a planning range, not a number for our setup:
  a Linux/JACK test (44.1 kHz, 64-frame period × 2) reported output-only latency of
  6.3-7.7 ms, and a Windows test reported ~8 ms total processing latency -- different OS,
  driver, and buffer settings than ours, and shrinking the buffer made the Windows figure
  *worse* (8 ms → 12 ms), a reminder that smaller periods don't guarantee lower end-to-end
  latency once USB/driver buffering dominates. Treat **≈6-8 ms total output-path latency**
  as an unverified planning range until the DAC→ADC loopback measurement in Verification
  gives a real number for this hardware and kernel.
- The analysis path can be slow, around 100s of ms, without hurting latency. The mic is
  physically 10-100 ms "late" anyway, because sound travels about 343 m/s through the room.
  Correction is a slow closed loop over seconds, not per-sample.
- **No delay is added to the output.** The analyzer measures one total delay
  (audiod + converters + air) and delays its *own copy* of Source by that amount before
  comparing it with the mic. A deliberate speaker-alignment delay would be a user setting,
  not compensation.
  - **Implemented (2026-12-02).** GCC-PHAT finds the delay by comparing both channels over
    the same window. H(f) then compares the newest 32768 System frames with Source taken
    that many frames earlier, from a 49152-frame history.
  - The alignment is required, not optional. Over the same span, the cross spectrum is
    scaled by the Hann window's autocorrelation ρ(d/N). Coherence would read ρ² (0.75 at
    50 ms, 0.32 at 100 ms) and |H| would read ρ low (−1.2 dB, −5 dB). A coherence gate
    near 0.5 would then never pass at large delays.
  - The alignment is held between resets, because a change would rotate the phase of
    new windows against the averaged cross spectrum. A delay move of more than 2 frames
    resets H(f).
  - The search covers the *total* delay, 0–100 ms (`AZ_MAX_LAG`). After the 6–8 ms
    output path, the acoustic path can be at most about 92–94 ms, roughly 32 m. A longer
    room needs a larger `AZ_MAX_LAG`. The buffer would allow up to about 170 ms.
  - The practical ceiling is lower, set by GCC-PHAT's same-span windows: its peak falls
    with delay. Measured on synthetic white noise (24 hops, α = 1/8), at −6 dB SNR:

    | delay | 100 ms | 125 ms | 150 ms |
    |---|---|---|---|
    | GCC-PHAT peak | 0.59 | 0.43 | 0.28 |

    At 150 ms the peak is below the 0.3 trust gate, so about 125 ms is the usable limit
    with a 32768-point window. If a lookahead limiter is used, its lookahead counts against the
  latency budget, so keep it at ≤1 ms or leave it out.
- Slow adaptation is a requirement, not just tolerated. The mic hears the system, so the
  EQ loop is a feedback loop. Keep it stable with heavy time smoothing, frequency smoothing
  (≈1/3-octave), a cap on boost (prefer cuts), and a freeze when the Source level is too
  low or too uncorrelated to trust.
  - **The smoothing is implemented (2026-12-02, `analysis/xfer.h`).** The estimator is
    H1 = Sxy/Sxx. It is unbiased for noise at the mic, and crowd and preamp noise are
    exactly that. √(Syy/Sxx) would count that noise as speaker output.
  - *Time:* per-bin exponential averaging of the complex Sxy, and of Sxx and Syy, with
    α = 1/32 (≈ 2.7 s). The average has to come before any magnitude or band step: that
    is what cancels the noise.
  - *Frequency:* the 19 bands. Band gain = coherent mic power / Source power. Band
    coherence = coherent mic power / total mic power. That coherence is the per-band
    gate.
  - The Source level gate (−50 dBFS per hop) and the GCC-PHAT peak gate (≥ 0.3) decide
    whether a hop updates H(f) at all.
  - **The EQ solver is implemented (2026-12-02, `analysis/eqsolve.h`, `eqdesign.h`).**
  - *Applied EQ.* The ring carries pre-EQ Source, so analyzerd runs its own copy of
    Source through the EQ it last published (flat after an audiod start) before GCC-PHAT
    and H(f) see it. H(f) then measures room + mic only, whatever the EQ does, so it
    needs neither a reset nor a divide-out on publish. Dividing out would lag H's 2.7 s
    memory. A reset would restart from one window, which reads coherence exactly 1 in
    every band.
  - *Bypass.* While the status block's `bypass` is set, audiod plays Source around the
    EQ, so analyzerd's copy runs unfiltered and the solver is frozen; it is also frozen
    until the status block has been read. Each change resets the window and H(f) and
    drops the next 2 hops (the ring trails the status read by up to about one hop), so
    the solver waits out its warm-up again.
  - *Across restarts.* analyzerd saves the gains to `eq_gains` in its state directory
    (`analysis/eqstore.h`: CRC-checked, written to a temp file then renamed), at most
    once a minute after the solver moves them, and on stop. At start it restores them if
    every gain is finite and inside the caps and the design accepts them; otherwise it
    starts flat. To reset: stop analyzerd and delete `/var/lib/dspunit/eq_gains`. Gains
    saved for another mic curve or venue are reused, then corrected at ≤1 dB/s per band.
  - *Solver*, per call: a warm-up of 64 H updates since its last reset; a per-band freeze
    below coherence 0.5 (fewer than 10 trusted bands: no change); the mic curve
    subtracted; the level removed by the coherence-weighted mean; the target clamped to
    −12 / +3 dB; at most 1 dB of movement per band per publish, with a 0.25 dB deadband;
    at most one publish a second.
  - *Design.* One RBJ peaking biquad per band at its geometric centre, Q 2.87 (half an
    octave, 1.5× the band spacing). Neighbours overlap, so the filter gains come from
    solving a 19×19 interaction matrix, then one correction pass. Measured: 0.05 dB
    error at the centres on random targets inside the caps, and 0.6 dB on the worst
    shape the caps allow. A constant −12 dB target ripples between −12.2 and −11.4 dB.
    With one-band-wide filters (Q 4.32), the ripple would reach −9.8 dB.
  - Lab-box closed loop (synthetic room, −26 dB, −30 dB mic noise, 4× real time): within
    0.3 dB of the target in every band after 6 publishes, and republished at once after
    a simulated audiod restart.

## 5. Failure behaviour (soak-test relevant)
- **analyzerd dies:** audiod keeps running on the last-good coefficients and systemd
  restarts the analyzer. Audio is unaffected until the new analyzerd attaches. It
  doesn't know what audiod is running, so it republishes flat and converges again.
- **audiod dies:** no GPIO mute pin exists on the UMC202HD, so audiod mutes by writing
  silence to the ALSA playback buffer before teardown, and after restart stays muted until
  the unmute gate below passes. This protects drivers from pops and DC without a hardware
  mute line. The silence write only covers a clean exit. A crash (SIGSEGV, SIGKILL) or a
  hang is covered by `stop_threshold` = buffer size (§1): the playback stream underruns
  and stops within about 1 ms. A hang also trips the watchdog thread's stall exit (§2).
  **Resolved (resolved_issues.md C14, 2026-11-28):** confirmed on hardware -- it does
  not pop under either a clean or abrupt stream stop, so no free-running fallback is
  needed. analyzerd logs the outage from its side. A status heartbeat frozen for
  `STALL_MS` (or a new gen) gives `audiod down: ...`, and the heartbeat moving again
  gives `audiod back after N ms` (src/common/peerwatch.h). This is the soak's daemon-side
  detection and recovery.
  - ui shows the same outage through ctld's socket (`ui/liveness.py`). ctld keeps
    answering `GET_METERS` from the frozen block, so a reply that parses fine proves
    nothing. A METERS heartbeat unchanged for 0.5 s shows as "audiod down", and one that
    goes backwards is a restart. 0.5 s is 5×`STALL_MS` and 10 ui polls: it absorbs Python
    pauses and ctld's per-wake sampling, and by then audiod has exited itself. `ERR 4`
    (ctld has no status block) shows as "waiting for audiod".
- **Heartbeat line:** every daemon logs
  `heartbeat uptime=<s>s rss_kb=<n> fds=<n> <counters>`, 30 s after start and then every
  10 min (src/common/procstat.h; `ui/server.py` writes the same format, with
  `clients=`/`polls=`). tools/soakcheck.py checks these lines in the soak journal. It
  also fails the soak if audiod's `xruns=` grows after each start's first heartbeat
  (`--xrun-max`, default 0), or if the kernel log (`kernel.log`, from `journalctl -k`)
  has any RCU stall line (discrepancies/BringUpNeeds.md §6-8).
- **xrun:** detect it via `snd_pcm_status` on either PCM, count it in the status block,
  and log from a non-RT thread. Recovery stops and relocks **both** capture and playback
  through the start sequence in §1 (`snd_pcm_prepare` both, start capture, let it settle,
  start playback), even when only one direction actually underran -- one restart path,
  no reliance on independently recovering a playback-only xrun while capture keeps
  streaming. The 48 h soak should show zero xruns.
- The limiter is in audiod, at sample accuracy, after EQ. Protection never depends on the
  analyzer being alive.
- **Startup defaults and the mute gate (C11, plan.md).** audiod boots before any
  coefficients or params exist, and `tbuf_init` zeroes every slot. An all-zero biquad
  outputs silence and an all-zero param block gives a 0 ceiling, so a fresh slot is never
  used as a default.
  - *Defaults.* On every start, restarts included, audiod's private state is compiled in,
    not read from shm:
    - EQ: flat, all 19 biquads unity (b0 = 1, b1 = b2 = a1 = a2 = 0).
    - Limiter: on, brickwall peak, -6 dBFS ceiling, no lookahead. It has instant attack
      and a fixed 50 ms exponential release (`LIMITER_RELEASE_MS`). Release can move into
      the param block once that layout exists.
    - Bypass: off.
    - Output: muted. audiod still runs the whole chain (capture, EQ, limiter, ring push)
      and writes zeros to playback, so the self-check measures the real processed output.
      analyzerd's gates reject what it captures meanwhile.
  - *Replacing a default.* A block replaces the current state only when
    `tbuf_consumer_poll` returns 1 and the block validates:
    - coefficients are all finite and every biquad is stable (|a2| < 1, |a1| < 1 + a2);
    - no band has an all-zero numerator (b0 = b1 = b2 = 0). An all-zero slot is finite
      and stable, so this is the rule that rejects it;
    - the limiter ceiling is finite and ≤ 0 dBFS.

    A block that fails is dropped, counted in the status block, and the current state is
    kept.
  - *Unmute gate* (MUTED → FADING_IN → LIVE). All three must hold:
    - (a) both PCMs are locked through the §1 start sequence;
    - (b) `SELFCHECK_MS` (250 ms; H3 resolved at ~0 ms settle, issues.md H3, so this value
      isn't blocked on it) of
      consecutive clean periods: no xrun, every capture and processed sample finite, and
      the |mean| of the processed output under a DC bound;
      - The mean is taken over the whole window, under `DC_BOUND` = 0.01 (−40 dBFS). A
        single 0.5 ms period is too short, since bass looks like DC over one period.
      - While muted and locked, the check re-runs every window until ctld's first param
        block arrives, so the unmute rests on the most recent window.
      - Accepted, fail-safe limitation: a sustained loud sub-bass tone with a non-whole
        number of cycles per window can fail every window. For example, 22 Hz at −6 dBFS
        gives |mean| ≈ 0.029, and the output stays muted while the tone lasts
        (`src/common/mutegate.h`).
    - (c) ctld has published at least one valid param block since this audiod started,
      so the user's ceiling is in force. While ctld is down the output stays muted.

    Unmuting is a linear gain ramp from 0 to 1 over `FADE_IN_MS` (proposed 20 ms), never a
    step.
  - *Re-muting.*
    - Any xrun returns to MUTED, and (b) re-runs after the relock. (c) stays satisfied for
      the life of the process.
    - A non-finite output sample mutes on that period.
    - Unrecoverable exits keep the silence-on-teardown above. Crashes and hangs rely on
      the stream thresholds and the stall exit (plan.md C14).
  - *Between processes.* The status block carries `mute_state` and a `mute_reason`
    bitmask (`WAIT_LOCK | WAIT_SELFCHECK | WAIT_PARAMS`), so ctld and ui can show why the
    output is muted. After an audiod restart, ctld and analyzerd republish their current
    state on `-ESTALE` (§3). ctld's republish lifts `WAIT_PARAMS`, and analyzerd's brings
    back its last accepted coefficients.
- **Restart policy:** errors fall into two classes.
  - *Recoverable* errors are handled in-process and only counted: xrun, a dropped ring
    frame, a rejected estimate.
  - *Unrecoverable* errors (device lost, repeated recovery failures) go through this
    sequence: log, mute, goto-cleanup, exit with a distinct nonzero code. systemd then
    restarts the daemon (`Restart=on-failure`, short `RestartSec`). `StartLimitBurst`
    stops restart storms, and `RestartPreventExitStatus` covers config errors, where
    restarting won't help. A process that hangs misses its watchdog ping and gets killed
    and restarted the same way.
  - *audiod's exit codes* (plan.md F10). 1 is internal, 10-19 restart, 20-29 are config
    errors. Signal deaths restart.

    | Code | Meaning | Restart? |
    |---|---|---|
    | 0 | clean stop (SIGTERM) | no |
    | 1 | unexpected/internal error, incl. `-EBUSY` on open | yes |
    | 10 | device lost mid-run (`-ENODEV`) | yes |
    | 11 | relock failed N times in a row | yes |
    | 12 | RT thread stalled (watchdog-thread backstop) | yes |
    | 20 | rate, period or format negotiation failed | no |
    | 21 | an shm segment can't be unlinked (`-EACCES`/`-EPERM`) | no |
    | 22 | RT setup failed: sched, affinity or `mlockall` | no |

    `RestartPreventExitStatus=20 21 22`.
  - *analyzerd's exit codes* (plan.md F10). Same scheme; a shared code means the same
    thing. Every runtime condition is handled in-process, so the table is short.

    | Code | Meaning | Restart? |
    |---|---|---|
    | 0 | clean stop (SIGTERM) | no |
    | 1 | unexpected/internal error (allocation, unexpected errno, broken invariant) | yes |
    | 21 | an shm segment can't be opened (`-EACCES`/`-EPERM` from `shm_seg_attach`) | no |

    `RestartPreventExitStatus=21`.
  - Corrupt shm is *not* unrecoverable: a restart would find the same segment, so audiod
    repairs it instead (below). The one shm config error is a segment audiod can't
    unlink (`-EACCES`/`-EPERM`).
- **Segment lifecycle (resolved_issues.md C12).** The shm segments (`/dev/shm`) outlive
  any one process and are never unlinked on exit.
  - *audiod creates and repairs.* On every start, `shm_seg_create` maps each segment at
    its exact size. A segment of the wrong size or type, or one audiod can't open
    read-write, is unlinked and recreated. A bad header in a usable segment is
    re-initialised by `ring_init`/`tbuf_init`/`seqlock_init`. audiod never exits over
    segment contents.
  - *One generation per audiod start*, shared by all four segments: the previous gen
    (read from the old status block) + 1, or a clock seed if that header was bad.
    Readers see `-ESTALE` (the ring's tells analyzerd to reset its delay estimate and
    H(f), since the output latency may have changed).
  - *analyzerd and ctld only attach.* They never exit over shm state (a permission error,
    `-EACCES`/`-EPERM`, is config, not state: analyzerd exits 21, and ctld's code is
    Aaron's, plan.md F10): they retry until
    audiod has made a segment, reattach on `-ESTALE`, and after a stall check
    `shm_seg_replaced` and attach by name again if audiod recreated the segment.
  - *Coefficients after an audiod restart* come back only through analyzerd's republish
    above; the EQ is flat until then. `tbuf_init` zeroes the slots, so nothing left in
    shm by a crashed audiod is trusted.
  - *Units:* analyzerd.service and ctld.service are `After=`/`Wants=audiod.service`,
    never `BindsTo=`/`Requires=`, so they survive an audiod restart.

## 6. Proposed repo layout
```
Makefile           # make / test / asan / memcheck / soakcheck / deploy (installs os/, systemd/)
src/common/        # shm ring, triple buffer, seqlock, logging, sd_notify wrapper
src/audio/         # audiod
src/ctl/           # ctld
analysis/          # analyzerd: delay est., transfer fn, EQ solver (graded)
ui/                # Python LAN UI (non-graded): server.py, ctld_client.py, liveness.py, ws.py, static/, tests/
tools/             # Python capture/plot helpers (non-graded)
os/                # cmdline.txt, config.txt fragments, nftables.conf, sshd_config.d/, rt-tune.sh, kernel/ (fallback build notes only)
systemd/           # unit files, incl. rt-tune.service oneshot
tests/             # unit tests (biquads, ring, delay estimator, H(f)) on synthetic in-memory signals
```

## 7. Hardware decisions (resolved 2026-10-16, revised for the UMC202HD) and follow-ups
1. **Condenser mic (AT2020), +48V phantom on.** Not flat: it has a presence peak and a
   low-frequency rolloff. The UMC202HD's input 2 MIDAS preamp gain is still being
   characterized for this specific mic (ShortPlan.md, Known limits, C17: measured 46.8 dB
   so far against a 50–60 dB spec range -- recheck pending). analyzerd needs three things
   to cope:
   - an inverse mic-response curve, a small table taken from the mic's published response
   - a limited band where corrections are trusted, roughly 100 Hz–8 kHz. That band is
     log2(80) × 3 ≈ 19 third-octaves, so it is exactly the EQ's 19 bands (edges
     100·2^(b/3) Hz; the top edge, 8063 Hz, is capped at 8 kHz).
   - a coherence gate, so the preamp noise floor is never "corrected". Per-band
     coherence exists now (§4). The threshold is the EQ solver's.
2. **Power and analog gain staging are now internal to the UMC202HD.** The custom board's
   supply-rail problems (Pi 5 V → preamp/ADC analog VCC filtering, the split-supply need
   for a mic preamp, the 3.3 V LDO dropout issue) no longer apply -- they were specific to
   the THAT1512/PCM1808/MCP1700 parts, which are removed (see Components.md). The
   UMC202HD is bus-powered and self-contained.
3. **Stereo out: ADC's two channels are already used (L=Source, R=mic), so Source stays
   mono on the way out too.** **Decided:** audiod writes the same processed mono signal
   to both output channels. One correction curve serves both speakers, which matches
   having a single mic. This decision is unchanged by the UMC202HD swap -- it's a
   software choice, not a hardware one.

## Verification (once implementation starts)
- `aplay -l`/`arecord -l` show the card; a loopback test (DAC → ADC) measures
  round-trip latency with an impulse.
- `cyclictest -a 3 -p 90` under `stress-ng` load on cores 0-2 confirms the RT
  isolation before audio work begins.
- After `make deploy`, PREEMPT_RT is confirmed via `uname -v`/`/proc/version`/
  `CONFIG_PREEMPT_RT=y` (not `/sys/kernel/realtime`, which doesn't exist on this kernel
  build -- see §2 and `os/VERIFY.md`), `apt-mark showhold` lists the RT
  kernel, and `/proc/cmdline`, `/proc/interrupts` (USB xHCI IRQ count rising only on
  CPU0/1, never CPU3), `scaling_governor` and `nft list ruleset` match the files in
  `os/`. From the LAN,
  the UI port and key-based SSH answer, password SSH is rejected, and every other port is
  refused or times out. From off the LAN subnet, SSH is refused too. An
  outbound probe from the Pi (e.g. `curl` to an external host) fails.
- `make test`, `make asan` and `make memcheck` pass. `make soakcheck` reports 0 xruns
  and a watchdog heartbeat for every daemon.
- `python3 -m unittest discover -s ui/tests` passes. It isn't part of `make test` yet
  (ShortPlan, Aaron).


---

<!-- ===== Part 2: verbatim copy of discrepancies/plan.md (d2a58c9) ===== -->

# ARCHIVE.md/plan.md

# Plan: decided design changes (2026-10-28; C11, C13-C16, F1, F2, F5, F6 and F8-F11 added 2026-10-29)

These are the decisions that came out of the docs review. Each one is already written into
ProposedStructure.md (and the SVGs where noted). This file turns them into work: what to
build, which component it touches, and what's still outstanding. Entries keep their
original IDs (C1-C7, C11, C13-C16, F1, F2, F5, F6, F8-F11), because other files refer to them,
e.g. `os/rt-tune.sh` and `os/VERIFY.md` cite "issues.md C6/C7". The original issue text
is in [resolved_issues.md](resolved_issues.md). Open questions and hardware checks stay in
[issues.md](issues.md).

Owners follow CLAUDE.md's Ownership section. Hazel owns audiod, analyzerd, ui and tools.
Aaron owns the Makefile, ctld, os/ and systemd/ (moved from Hazel on 2026-10-30; see
resolved_issues.md F15). Hardware checks on the unit are Aaron's.

## Decisions

### C1. The RT loop is paced by polling (mechanism B). Component: audiod. Owner: Hazel
- **Decided:** each period, audiod busy-polls the ALSA mmap hw pointer instead of
  blocking in `poll()`/`snd_pcm_wait()`. Core 3 is isolated for audiod alone, so the CPU
  that blocking would free has no other use.
- **Build:** the RT loop spins on the hw pointer and never waits on the xHCI IRQ.
- **Outstanding:** none. **RESOLVED (2026-10-30):** the "no syscall per check" part of
  the rationale does not hold on arm64 -- confirmed real `SNDRV_PCM_IOCTL_SYNC_PTR` ioctl
  calls (issues.md F1). The loop is time-gated either way (F1 below); wording corrected
  in ProposedStructure.md §2 and rework.md's B entry.
- **Amended 2026-12-10:** "the CPU that blocking would free has no other use" is wrong on
  this kernel. `rcuc/3` runs on core 3 and starves under a thread that never sleeps
  (BringUpNeeds.md §6, §8). The loop still polls near the boundary, but it now sleeps for
  most of each period first (F1).

### C2. Period size: 48 frames, falling back to 96. Component: audiod. Owner: Hazel
- **Decided:** at 96 kHz, 48 frames is 4 USB microframes, 0.5 ms and 2000 periods/s. If
  snd-usb-audio's minimum period rejects 48, use 96 frames (1 ms, 1000 periods/s).
- **Build:** hw_params tries 48 first, then 96. Anything else is a config error (C15
  below).
- **Outstanding:** none. **RESOLVED (2026-10-30):** confirmed accepted -- live
  `period_size: 48` on both capture and playback at 96 kHz (issues.md H1).

### C3. Latency budget includes USB. Components: analyzerd, verification. Owner: Hazel (analyzerd); Aaron (measurement)
- **Decided:** plan around **≈6-8 ms total output-path latency**. This is an unverified
  range from third-party measurements. audiod's own share is about 1.0 ms (48 frames ×
  2 periods at 96 kHz).
- **Build:** nothing in code. The delay estimate in analyzerd measures the real total
  anyway.
- **Outstanding:** the DAC→ADC loopback measurement on our hardware and kernel
  (issues.md H2: Aaron).

### C4. Capture/playback start order and coupled xrun recovery. Component: audiod. Owner: Hazel
- **Decided:**
  - Prepare both PCMs, start capture, let it settle, then start playback. Implicit
    feedback forces this order; `snd_pcm_link()` is not used.
  - Any xrun, in either direction, stops and relocks both streams through that same
    sequence.
- **Build:** one start/relock function, shared by startup and every xrun.
- **Outstanding:** none. **RESOLVED (2026-10-30):** ~0 ms -- zero underruns swept across
  0-1 s of delay, 6 runs (issues.md H3). No deliberate wait needed; capture-then-playback
  ordering alone suffices.

### C5. audiod's RT thread pins itself. Components: audiod, systemd. Owner: Hazel (unit: Aaron)
- **Decided:**
  - `audiod.service` sets only `LimitMEMLOCK=infinity`, with no
    `CPUAffinity=`/`CPUSchedulingPolicy=`.
  - When the RT thread starts, it calls `pthread_setschedparam(SCHED_FIFO, 80)` and
    `pthread_setaffinity_np()` (core 3) on itself, before it enters the ALSA loop.
  - The non-RT watchdog/log thread stays at `SCHED_OTHER` with default affinity.
- **Build:**
  - In audiod: the self-pinning at RT-thread start. Check and log every return value,
    and exit with a distinct code if it fails.
  - In `systemd/audiod.service`: `LimitMEMLOCK=infinity` and `LimitRTPRIO=80`, since the
    daemons don't run as root (F9 below).
- **Outstanding:** none.

### C6. No IRQ is pinned to core 3. Component: os. Owner: Aaron
- **Decided:** every IRQ goes to cores 0-1, the xHCI completion IRQ included, and
  `irqbalance` is disabled. This is already done in `os/rt-tune.sh` and `os/VERIFY.md`.
- **Build:** done.
- **Outstanding:** none -- both items below resolved 2026-10-29, real evidence in
  `os/VERIFY.md`/issues.md:
  - ~~Whether RP1's PCIe-MSI IRQs accept an affinity change (issues.md H4: Aaron).~~
    Resolved: yes, for the xHCI IRQs -- confirmed via `/proc/irq/<n>/smp_affinity_list`
    reading `0-1` on real hardware.
  - ~~OsOutline.md still describes the old core-3 pin (issues.md "Stale text").~~
    Resolved: §4/§5 corrected to match the real script's behavior.

### C7. apt runs once at bring-up, before the firewall. Component: os. Owner: Aaron
- **Decided:** the bring-up order is:
  1. flash the SD card;
  2. boot on an open network;
  3. `apt install` and `apt-mark hold` the RT kernel;
  4. `make deploy`;
  5. enable `os/nftables.conf`.
  
  `make deploy` never installs packages. A later kernel swap repeats this bootstrap before
  the firewall is re-enabled.
- **Build:** done (ProposedStructure.md §2, `os/VERIFY.md` checklist, the Makefile's
  printed deploy steps).
- **Outstanding:** none beyond the `os/VERIFY.md` checklist item.

### C11. Startup defaults and mute gate. Components: audiod, analyzerd, ctld. Owner: Hazel (ctld side: Aaron)
- **Decided** (ProposedStructure.md §5):
  - On every start, audiod's private state is compiled in:
    - flat EQ (unity biquads);
    - limiter on: brickwall, -6 dBFS ceiling, no lookahead;
    - bypass off;
    - output muted.
  - A fresh shm slot is never used as a default, because `tbuf_init` zeroes slots.
  - A block replaces the defaults only after `tbuf_consumer_poll` returns 1 and the block
    validates (finite, stable biquads; finite ceiling ≤ 0 dBFS).
    - Added 2026-10-29: a coeff block is also rejected if any band has b0 = b1 = b2 = 0.
      An all-zero slot is finite and stable, so without this rule it would pass. A band
      that outputs silence is never a real EQ band.
  - The limiter has instant attack (no lookahead) and a fixed 50 ms exponential release
    (`LIMITER_RELEASE_MS`, 2026-10-29). Release can move into the param block later, once
    that layout is defined.
  - Unmute (MUTED → FADING_IN → LIVE, linear ramp over `FADE_IN_MS`) needs all of:
    - both PCMs locked (C4);
    - `SELFCHECK_MS` of clean periods (no xrun, finite samples, DC under bound);
      - The DC test is |mean| over the whole `SELFCHECK_MS` window, under
        `DC_BOUND` = 0.01 (−40 dBFS) (2026-10-29). A single 0.5 ms period is too short,
        since bass content looks like DC over one period.
      - While muted and locked, the check re-runs every window until ctld's first param
        block arrives, so the unmute rests on the most recent window (2026-10-29).
      - Known, accepted limitation (fail-safe): a sustained loud sub-bass tone with a
        non-whole number of cycles per window can fail every window. For example, 22 Hz
        at −6 dBFS gives |mean| ≈ 0.029. The output stays muted while the tone lasts.
    - one valid ctld param block since this audiod started.
  - An xrun or a non-finite output sample re-mutes. Re-muting is a step to 0, and a muted
    period is written as exact zeros.
- **Build:**
  - Pure parts: done.
    - biquads, flat default and coeff validation: `src/common/biquad.h`, `biquad.c`;
    - limiter and ceiling rule: `src/common/limiter.h`, `limiter.c`;
    - the mute state machine, self-check, fade-in and `mute_reason` bits:
      `src/common/mutegate.h`, `mutegate.c`.
  - audiod: done (rechecked 2026-12-06 against `src/audio/main.c`).
    - The default state and the gate calls are in the RT loop (`mute_gate_check`, then
      `eq_reset` on a non-finite sample).
    - `rejected_coeff`/`rejected_param` are counted in the status block.
    - `mute_state`/`mute_reason` are published there.
  - Param block validation: done. `param_valid()` (`src/common/param.c`) checks the
    magic and version, then `limiter_ceiling_valid`.
  - analyzerd: done. On `-ESTALE` from `tbuf_publish` it reattaches (`audiod_new()`),
    and the `coeff_attach` republish sends the last accepted gains (resolved_issues.md
    "EQ gains across restarts").
  - Tests (shared): done for the pure parts (`tests/test_biquad.c`,
    `tests/test_limiter.c`, `tests/test_mutegate.c`). They cover:
    - flat biquad is unity;
    - zeroed or unstable blocks are rejected;
    - the gate stays muted until all three conditions hold;
    - an xrun re-mutes.
- **Outstanding:** none.
  - `SELFCHECK_MS` is final at 250 ms (`src/common/mutegate.h`; H3 settled at ~0 ms).
  - Aaron's ctld review (resolved_issues.md C11) closed on 2026-11-28 with no conflict.

### F8. Unit ordering (decided by C12). Component: systemd. Owner: Aaron
- **Decided** (resolved_issues.md C12): audiod is the only shm creator, so
  `analyzerd.service` and `ctld.service` get `After=audiod.service` and
  `Wants=audiod.service`. Never `BindsTo=` or `Requires=`: both must survive an audiod
  restart by reattaching (§5). Device ordering for audiod itself is C13 below.
- **Build:** those two lines, when the unit files are written (with F9).
- **Outstanding:** none.

### C13. audiod binds to the UMC202HD's device unit. Component: systemd. Owner: Aaron
- **Decided:**
  - `audiod.service` gets `BindsTo=dev-umc202hd.device` and `After=dev-umc202hd.device`.
    audiod never starts without the card, and systemd stops it when the card goes.
  - `[Install] WantedBy=dev-umc202hd.device multi-user.target`. A replug then starts
    audiod again. `BindsTo=` alone only stops it, so audio would stay down after a replug.
  - Aaron's udev rule (os/) tags the ALSA **card** device (`SUBSYSTEM=="sound"`,
    `KERNEL=="card*"`, matched on the UMC202HD's USB IDs) with `TAG+="systemd"` and a
    `SYSTEMD_ALIAS` of `/dev/umc202hd`.
    - Matching the card, not the USB device, means the device unit goes active only once
      the PCMs exist.
    - The `WantedBy=` above means the rule needs no `SYSTEMD_WANTS`.
- **Build:** those lines in `systemd/audiod.service`.
- **Outstanding:**
  - udev rule: done (issues.md C13, resolved 2026-10-30);
  - on the Pi, unplug while running. Blocked on `systemd/audiod.service` existing. audiod
    may exit 10 (F10) before systemd sees the device go. Confirm the restart is dropped
    because the bound device is inactive, and that it doesn't count toward
    `StartLimitBurst`.

### C14. Stream thresholds and the stall backstop. Component: audiod. Owner: Hazel (hardware check: Aaron)
- **Decided:**
  - Both PCMs get explicit sw_params:
    - `stop_threshold` = buffer size. This is the ALSA default, but it's set on purpose: a
      hung or dead audiod underruns, and the stream stops within about 1 ms.
    - `start_threshold` = the boundary, so nothing autostarts. Playback is pre-filled with
      silence before `snd_pcm_start`. With the default threshold of 1, that pre-fill would
      start playback before capture had settled (C4).
    - `avail_min` = one period.
  - The non-RT watchdog thread is the backstop for a hang. If the status heartbeat stalls
    for about 100 ms, it logs why and calls `_exit(12)` (F10).
    - The kernel closes the PCM fds, and systemd restarts audiod at once instead of after
      `WatchdogSec=10`.
    - The thread never calls alsa-lib on the RT thread's handles, so it doesn't matter
      whether `snd_pcm_drop` is safe from a second thread.
    - The stall timer arms on the first observed heartbeat change, not on the first check
      (2026-10-29). A slow but healthy startup (PCM open, hw_params, the C4 settle) then
      can't trip it. A hang before the first heartbeat is covered by `READY=1` never being
      sent (`TimeoutStartSec=15s`, F2).
    - Once armed, any 100 ms gap trips it, so the RT thread must bump the heartbeat
      inside its settle and relock loops too.
    - A failed status read (`-EAGAIN`) counts as no progress.
    - The age runs from when a change was observed, so a delayed watchdog thread detects a
      stall late but never reports a false one.
    - `WATCHDOG=1` can be sent unconditionally every 5 s, since a heartbeat stall would
      already have exited.
  - A SIGSEGV or SIGKILL needs nothing extra: the process dies, the kernel closes the fd
    and the stream stops at the threshold.
  - Nothing in systemd writes silence. By `ExecStopPost=` time the stream has already
    stopped, and playing zeros there would start a new OUT stream.
- **Build:**
  - the sw_params, in the shared start/relock function (C4);
  - the stall decision: done (`src/common/stall.h`, `src/common/stall.c`). The watchdog
    thread calls it: done (`stall_check()` in `src/audio/main.c`). Exit 12 was seen on the
    Pi (resolved_issues.md "audiod exit 12").
- **Tests (shared):** done (`tests/test_stall.c`). They cover:
  - unarmed until the first change;
  - the exact 100 ms threshold;
  - progress resets the timer;
  - wraparound;
  - no false stall from a delayed watchdog thread;
  - detection within 100 ms plus one check interval.
- **Resolved (resolved_issues.md C14, 2026-11-28):** confirmed on hardware -- the
  UMC202HD does not pop under either a clean (Ctrl-C) or abrupt (`kill -9`) OUT stream
  stop. The free-running-fill fallback below was not needed and was not built.

### C15. Only 96 kHz at 48 or 96 frames. Component: audiod. Owner: Hazel
- **Decided:**
  - The rate is set exactly: `snd_pcm_hw_params_set_rate_resample(0)`, then
    `snd_pcm_hw_params_set_rate` with dir 0. Anything but 96000 Hz is a config error.
  - The period is 48 frames, else 96 (C2). The buffer is 2 periods.
  - Capture and playback negotiate separately. Both must end up with the same rate,
    period and buffer size, and a mismatch is the same config error.
  - A config error exits 20 (F10), which is in `RestartPreventExitStatus`.
  - `-EBUSY` on open (something else holds `hw:`) isn't a config error. It exits 1 and
    restarts normally.
- **Build:** the negotiation, in the same function as C2.
- **Outstanding:** none.

### C16. Format conversion in the RT loop. Components: audiod, src/common. Owner: Hazel (hardware check: Aaron)
- **Decided:**
  - hw_params accepts S32_LE, S24_3LE or S24_LE, negotiated separately for capture and
    playback. Anything else exits 20.
  - The conversion is picked once per lock. The RT loop switches on the format once per
    period, with the per-sample loop inside each case. It never switches per sample.
  - Capture: int → float64 for the biquads. The raw L/R is cast to float32 for the ring.
  - Playback: float64 → int with rounding (to nearest, ties to even) and clamping. Any
    non-finite sample becomes 0, ±Inf as well as NaN (2026-10-29), so a rail value never
    reaches the drivers. That period also trips the C11 non-finite re-mute.
- **Build:** done (`src/common/pcmfmt.h`, `src/common/pcmfmt.c`).
- **Tests (shared):** done (`tests/test_pcmfmt.c`). They cover:
  - 24-bit sign extension;
  - S24_3LE byte packing;
  - full-scale scaling (2^-23 and 2^-31);
  - round and clamp at both rails;
  - NaN and ±Inf → 0.
- **Outstanding:** none. **RESOLVED (2026-10-30):** `S32_LE` (24 bits), both directions;
  `S24_3LE` isn't offered by this hardware at all (issues.md C16). The S32_LE path runs
  on the unit.

### F1. The poll is time-gated. Component: audiod. Owner: Hazel (hardware check: Aaron)
- **Decided:**
  - The RT loop spins on `clock_gettime(CLOCK_MONOTONIC)` (vDSO on arm64, no syscall)
    until about 50 µs before the predicted period boundary. Only then does it poll
    `snd_pcm_avail_update()` until the period is available.
  - The prediction is re-anchored at every observed boundary, so drift between the
    monotonic clock and the audio clock can't build up.
  - It never uses `snd_pcm_avail()`, which always forces a hwsync ioctl.
  - This works whether or not each hw-pointer check is an ioctl on arm64. If it is, the
    ioctl, and the stream lock it shares with the xHCI IRQ thread, runs a few times per
    period instead of continuously.
  - Added 2026-12-10: before that spin, the loop sleeps with an absolute
    `clock_nanosleep` until `pace_sleep_until()`, which is `PACE_WAKE_NS` (100 µs,
    proposed, not measured) before the poll point. That gives `rcuc/3` time to run (C1
    amendment). The capture wait is bounded at 8 periods, or 50 ms for the first period
    after a lock (BringUpNeeds.md §7). Tested in `tests/test_pace.c`
    (`test_sleep_until`).
  - Added 2026-10-29: the loop gates on the capture PCM's avail.
    - The re-anchor backdates by the frames already past the boundary:
      anchor = now − (avail − period) frames.
    - A late detection (a delayed loop, or several periods pending) therefore doesn't
      push the next window late, and a backlog is processed straight away.
    - With USB's chunked hw pointer the backdate can over-correct slightly, which only
      opens the window early.
    - The first period after `snd_pcm_start` polls for a few ms while the first URBs
      complete. That's a one-off cost per lock.
- **Build:**
  - The prediction: done (`src/common/pace.h`, `src/common/pace.c`, with
    `PACE_MARGIN_NS`).
  - The RT loop's spin and poll around it: done (`run_period()` and `wait_capture()` in
    `src/audio/main.c`; the sleep was added 2026-12-10, see above).
- **Tests (shared):** done (`tests/test_pace.c`). They run on a simulated hw pointer:
  - drift at 0 and ±200 ppm;
  - 12-frame steps with up to 30 µs of IRQ jitter;
  - a hold-up that makes one period late;
  - a hold-up long enough to leave two periods pending.

  In every case the window never opens late, it opens at most margin + jitter + 2 µs
  early, and a period is seen within one poll of becoming visible.
- **Outstanding:** none. **RESOLVED (2026-10-30):** confirmed real
  `SNDRV_PCM_IOCTL_SYNC_PTR` ioctl calls on arm64 (356 over a 5 s capture, issues.md F1).
  Structure unchanged. C1's "no syscall per check" rationale corrected in
  ProposedStructure.md §2 and rework.md's B entry.

### F2. READY=1 after lock, before unmute. Components: audiod, systemd. Owner: Hazel (unit: Aaron)
- **Decided:**
  - audiod sends `READY=1` once all four shm segments exist and both PCMs are locked
    through the C4 start sequence. That is before the C11 unmute.
  - It can't wait for unmute. ctld is `After=audiod.service` (F8), so under `Type=notify`
    ctld doesn't start until audiod is ready, and unmute needs ctld's param block.
    Waiting would deadlock.
  - systemd starts the watchdog only once start-up completes. `TimeoutStartSec=15s` keeps
    the first heartbeat well inside CLAUDE.md's 60 s, since locking is sub-second plus the
    H3 settle time.
  - A relock after an xrun never re-sends READY. The non-RT thread may send `STATUS=`
    lines.
- **Build:** the sd_notify call in audiod's main.c; `TimeoutStartSec=15s` in the unit.
- **Outstanding:** none. H3 resolved at ~0 ms settle (issues.md H3), well inside
  `TimeoutStartSec=15s` -- no raise needed.

### F9. One system user for all daemons. Components: systemd, os. Owner: Aaron
- **Decided:**
  - audiod, analyzerd and ctld run as one dedicated system user, `dspunit`, not as root.
    - A system UID means logind's `RemoveIPC` never deletes the segments.
    - No `DynamicUser=`, which implies `RemoveIPC=yes`.
  - audiod.service adds `User=dspunit`, `SupplementaryGroups=audio`, `LimitRTPRIO=80` and
    `LimitMEMLOCK=infinity` (C5).
  - audiod creates the segments with mode 0600. Per-daemon users would need 0660 and a
    shared group, and group write would still let any daemon write any segment. They'd
    add setup without adding isolation.
  - rt-tune.service stays root, since it writes /proc/irq and cpufreq.
- **Build:** the unit lines; the mode argument to `shm_seg_create`.
- **Outstanding:** none. **RESOLVED:**
  - the `dspunit` system user: `os/sysusers.d/dspunit.conf` (2026-12-02, Aaron);
  - the `EPERM` check (2026-12-05): on the Pi the RT thread holds `psr 3`, `rtprio 80`,
    `FF` as `dspunit`, with no exit 22 (resolved_issues.md "audiod exit 12").

### F10 (audiod). Exit codes. Components: audiod, systemd. Owner: Hazel (unit line: Aaron; ctld codes: Aaron)
- **Decided:** these codes, mirrored in a `src/audio/` header. They avoid 126-127, 128+n
  (signals) and systemd's own 200-243. The scheme: 1 is internal, 10-19 restart, 20-29
  are config errors.

  | Code | Meaning | Restart? |
  |---|---|---|
  | 0 | clean stop (SIGTERM) | no |
  | 1 | unexpected/internal error, incl. `-EBUSY` on open (C15) | yes |
  | 10 | device lost mid-run (`-ENODEV`); absence at start is handled by `BindsTo=` (C13) | yes |
  | 11 | relock failed N times in a row (C4); N = `AUDIOD_RELOCK_MAX` = 5 (2026-12-01) | yes |
  | 12 | RT thread stalled (watchdog-thread backstop, C14) | yes |
  | 20 | rate, period or format negotiation failed (C15, C16) | **no** |
  | 21 | an shm segment can't be unlinked (`-EACCES`/`-EPERM`, C12) | **no** |
  | 22 | RT setup failed: sched, affinity or `mlockall` (C5) | **no** |

  - `RestartPreventExitStatus=20 21 22`.
  - Code 22 counts as config: `EPERM` there means the unit is missing `LimitRTPRIO` or
    `LimitMEMLOCK`, and a restart can't fix that.
  - A signal death (SIGSEGV, the watchdog's SIGKILL) restarts under `Restart=on-failure`.
- **Build:** the header; every exit path uses it; the unit line.
- **Outstanding:** none. **RESOLVED (2026-12-05):** ctld's codes are in the same scheme
  (`src/ctl/ctld_exit.h`, `systemd/ctld.service`). analyzerd's are F10 (analyzerd) below.

### F10 (analyzerd). Exit codes. Components: analyzerd, systemd. Owner: Hazel (unit line: Aaron)
- **Decided:** these codes, in audiod's scheme. A code shared with audiod means the same
  thing in both.

  | Code | Meaning | Restart? |
  |---|---|---|
  | 0 | clean stop (SIGTERM) | no |
  | 1 | unexpected/internal error: a failed allocation (`fft_init` -ENOMEM, analysis buffers), an unexpected errno from a syscall or `shm_seg_attach` (e.g. -EMFILE, -ENOMEM), a broken invariant | yes |
  | 21 | an shm segment can't be opened (`-EACCES`/`-EPERM` from `shm_seg_attach`) | **no** |

  - `RestartPreventExitStatus=21`. Signal deaths restart, including the SIGABRT from
    `WatchdogSec=10`.
  - Every runtime condition is handled in-process, so none needs an exit:
    - shm absent, replaced or stale (C12): retry, reattach, republish (C11);
    - ring `-EPIPE`/`-ESTALE`: reset the window;
    - rejected estimates: counted.
  - No 10-19 codes. audiod's cover device loss, relock failure and an RT stall, and none
    of those exist here. analyzerd is single-threaded, so a hang goes to systemd's
    watchdog. The range stays reserved.
  - No 20 or 22. analyzerd negotiates no device and does no RT setup (F6). systemd
    applies `CPUAffinity=2` before exec, and a failure there is systemd's own 215.
  - 21 narrows C12's "never exit over shm state": a permission error is config, not
    state.
    - It isn't transient. `shm_seg_create` creates as dspunit with owner rw even before
      its `fchmod`, and a half-made segment has size 0, which is `-EPROTO` (retry).
    - So EACCES means analyzerd isn't running as `dspunit` (F9), or a foreign segment is
      in `/dev/shm`, in which case audiod exits 21 as well.
    - Retrying forever would leave a READY, heartbeating daemon that never analyses,
      with nothing in the journal saying why.
  - Non-finite analysis state isn't an exit either. A NaN in a recursive smoother would
    poison every later estimate, so analyzerd resets that state the way it resets the
    window, and counts the reset.
- **Build:** an exit-code header next to analyzerd's main.c (once F4 lands); every exit
  path uses it; `RestartPreventExitStatus=21` in `analyzerd.service`.
- **Outstanding:** none.

### F11 (unit). rt-tune.service, wanted by audiod for now. Component: systemd. Owner: Aaron
- **Decided:**
  - `systemd/rt-tune.service`: `Type=oneshot`, `RemainAfterExit=yes`,
    `ExecStart=/usr/local/sbin/rt-tune.sh`, `Before=audiod.service`,
    `Conflicts=irqbalance.service`. It runs as root.
  - For now, audiod.service gets `Wants=rt-tune.service` and `After=rt-tune.service`.
    - During bring-up, a spurious rt-tune failure must not block audio. The original
      example was the `die` when `/xhci_hcd/` matched nothing -- **fixed and verified on
      hardware 2026-10-29** (issues.md F11), so this is no longer a live spurious-failure
      risk.
    - Running untuned costs jitter, which shows up as counted xruns and dropouts.
    - It costs no safety: the C11 gate and the limiter protect the drivers either way.
- **Build:** both unit files.
- **Outstanding:**
  - **Aaron** (the unit file is his; was listed as Hazel's): switch audiod to
    `Requires=rt-tune.service` now that rt-tune.sh fails only
    on real tuning failures (IRQ affinity, governor) -- Aaron's fix landed and is
    confirmed on hardware (issues.md F11, os/VERIFY.md). From then on, audiod never runs
    untuned. **This was the blocker; it's cleared.**

### F5. Our own FFT, not FFTW. Components: analyzerd, src/common. Owner: Hazel
- **Decided:**
  - analyzerd uses our own FFT, not FFTW or any other library. CLAUDE.md's boundary bans
    LLMs, cloud inference and pretrained models, so a math library would arguably be
    allowed. But the boundary is graded, and writing our own removes the question.
  - Writing our own also means:
    - no new `-l` flag, while there's still no aarch64 sysroot (issues.md F12);
    - no GPL code;
    - no planner state for valgrind to report, or to slow startup.
  - Algorithm: an n-point real transform runs as an n/2-point iterative radix-2 complex
    FFT plus the even/odd split. Twiddles are computed directly, not by recurrence. All
    tables and the work buffer are allocated in `fft_init`, so the transforms never
    allocate.
  - Load: 32768-point transforms come to roughly 150 MFLOP/s, well under 10% of one A76
    core. There are 5 per analysis at ≈ 11.7 analyses/s: GCC-PHAT does 2 forward and 1
    inverse, and H(f) (`analysis/xfer.c`, 2026-12-02) does 2 forward on the aligned
    windows.
  - The code lives in `src/common/`, not `analysis/`: the FFT is a primitive, not the
    graded analysis. (It was first put there to dodge issues.md F4. F4 is now fixed and
    `analysis/main.c` exists, so that reason no longer applies.)
- **Build:** done (`src/common/fft.h`, `src/common/fft.c`).
- **Tests (shared):** done (`tests/test_fft.c`). They cover:
  - rejected sizes;
  - agreement with a naive DFT at n = 4-1024;
  - impulse, DC and single-bin cosines at n = 32768;
  - Parseval's theorem;
  - the forward/inverse round trip to within 1e-12.
- **Outstanding:** none. **RESOLVED:** `LDLIBS_CTLD` has `-lm` (Makefile:35). Every
  src/common object is linked into every daemon, so ctld needs it (issues.md F4: Aaron).

### F6. analyzerd runs SCHED_OTHER on core 2. Components: analyzerd, systemd. Owner: Hazel (unit line: Aaron)
- **Decided:** SCHED_OTHER, not FIFO 10.
  - analyzerd has no hard deadline. A late analysis only makes the correction a little
    stale, since audiod keeps applying the last published coefficients. If it falls far
    behind, the ring returns `-EPIPE` and analyzerd resets its window, which is already
    designed in.
  - It needs well under 10% of a core (F5). Core 2 isn't isolated (`isolcpus=3` only),
    but a fair CFS share is far more than that, even under the planned `stress-ng` load
    on cores 0-2.
  - FIFO would cost more than it gives:
    - A spinning bug could starve the per-CPU kworkers on core 2. That gets worse if
      F14 ends with `sched_rt_runtime_us=-1`, which removes RT throttling everywhere.
    - analyzerd would need `LimitRTPRIO`, and could hit F9's `CONFIG_RT_GROUP_SCHED`
      `EPERM`.
    - Tests and the Pi would no longer schedule it the same way.
- **Build:** `systemd/analyzerd.service` sets `CPUAffinity=2`, and sets no
  `CPUSchedulingPolicy=` or `LimitRTPRIO=`. analyzerd is single-threaded, so the
  affinity covers the whole process.
- **Outstanding:** none. If the soak shows analyses lagging because of other work on
  core 2, try `Nice=-5` (or move that work off core 2) before any RT class.

### Mechanism D. Crash-consistent storage log. Components: analyzerd, src/common. Owner: Hazel (unit line: Aaron)
Decided 2026-12-01. This claims D, which rework.md:13 had left unclaimed because
`/dev/shm` is tmpfs.
- **Decided:**
  - An append-only record log on the SD card. Each record is `{magic, len, seq, payload,
    crc32}`, and every append is `fdatasync`'d. One writer, enforced by `flock`. The
    payload is opaque, so ctld can reuse the log for presets (CtldOutline.md §6).
  - Recovery on open stops at the first record that fails magic, length, CRC or seq + 1:
    - a bad tail of at most one maximum-size record is a torn tail from a crash, and is
      truncated;
    - anything longer can't come from a crash (at most one record is ever in flight), so
      it's media corruption. The file is kept intact as `<name>.corrupt-<seq>-<n>`, and a
      new file continues `seq`. Truncating there would delete valid records.
  - A failed append truncates back to the last good record, so the writer never leaves a
    partial record mid-file.
  - It lives in `src/common/`, not `analysis/`, as a generic primitive. (The original
    reason was F4's link problem, gone since `analysis/main.c` exists.)
  - analyzerd writes **one record per second**, aggregating ≈ 12 hops. Per hop would be
    ≈ 11.7 `fdatasync`/s. With ext4 journal commits that's ~15 GB/day of SD writes, and a
    slow SD sync would stall the single-threaded analysis.
  - Storage errors never exit analyzerd (F10 (analyzerd)). They're counted and logged,
    and the open is retried. The dir is `--log-dir`, else `$STATE_DIRECTORY`.
  - The records carry CLOCK_REALTIME and CLOCK_MONOTONIC. The Pi 5's RTC has no battery
    and the firewall blocks NTP, so `seq` is the record order and REALTIME is advisory.
- **Build:** done for the module (`src/common/storelog.{h,c}`, `tests/test_storelog.c`,
  `tools/storelog_dump.py`). Done for analyzerd (2026-12-01, lab box): payload v1 is in
  `analysis/summary.{h,c}` (`tests/test_summary.c`), and the 1 Hz writer is in
  `analysis/main.c`. The log is `levels.dlog`.
  - Since 2026-12-02, payload v1's coherence field is the aligned H(f) coherence
    (`summary_add_coherence`, `analysis/xfer.h`), not GCC-PHAT's same-span value. The
    old value read ρ² low (0.75 at 50 ms). The layout is unchanged.
- **Outstanding:** none. **RESOLVED:**
  - `StateDirectory=dspunit` is in `analyzerd.service` (Aaron).
  - Demo evidence: on real disk on the Pi, a scripted tail tear (`truncate -s -7`) was
    reported and recovered as a 73-byte torn tail, and a real power pull left the data
    intact with no sequence gap (resolved_issues.md, Pi bring-up 2026-12-03).
- **Known limit:** no rotation. The log grows without bound at about 7 MB/day at 1 Hz,
  which is fine through the soak.

## What can start now
These parts depend only on decided items. The audiod and analyzerd items are Hazel's; the
systemd unit files are Aaron's. Tests are shared (CLAUDE.md "Both").
- **ui:** done (2026-12-06; resolved_issues.md "ui"). Its unit file, firewall port and
  deploy step are Aaron's (ShortPlan).
- **audiod:**
  - ALSA open and hw_params negotiation (C2);
  - the capture→playback start sequence and coupled xrun relock (C4);
  - RT-thread self-pinning plus `mlockall` (C5);
  - the watchdog/log thread;
  - a passthrough loop that writes silence on teardown;
  - biquads and the limiter, in src/common with unit tests;
  - the startup defaults, block validation and mute gate (C11);
  - segment create/repair and the start gen (C12, `src/common/shm.h`);
  - hw_params negotiation and its config-error rule (C15);
  - sw_params and the watchdog-thread stall exit (C14);
  - the format conversions, in src/common with unit tests (C16);
  - the time-gated poll (F1);
  - `READY=1` after lock (F2);
  - the exit-code header (F10).
- **systemd/:** `audiod.service` and `rt-tune.service` (C5, C13, F2, F9, F10, F11), and
  `analyzerd.service` (F6, F8, F9, F10).
- **analyzerd:** pure functions in `analysis/`, tested on synthetic in-memory signals.
  F4 is fixed: `TESTABLE_SRCS` leaves out `analysis/main.c`.
  - GCC-PHAT delay estimation: done (`analysis/gccphat.c`).
  - H(f) smoothing: done (`analysis/xfer.c`, 2026-12-02; see ProposedStructure §4).
  - EQ solver and coefficient publishing: done (`analysis/eqsolve.c`, `eqdesign.c`,
    `miccurve.c`, 2026-12-02; see ProposedStructure §4). The applied EQ is kept out of
    H(f) by filtering analyzerd's copy of Source.


---

<!-- ===== Part 3: verbatim copy of discrepancies/issues.md (d2a58c9) ===== -->

# ARCHIVE.md/issues.md

# Open issues (condensed 2026-10-28)

This file lists only the issues that still need addressing. Related files:
- [resolved_issues.md](resolved_issues.md): sections A, B and E, which are fixed, and the
  original text of C1-C7, which are decided.
- [plan.md](plan.md): the C1-C7 decisions, written as work items.

Legend:
- **Owner tags** follow CLAUDE.md's Ownership section:
  - **[Hazel]** owns audiod, analyzerd, ui and tools.
  - **[Aaron]** has the hardware, owns the Makefile, ctld, os/ and systemd/.
  - **[Hazel; HW: Aaron]**: Hazel owns the code or decision; Aaron does the check on the
    unit.
  - Doc owners (set 2026-10-28):
    - rework.md is Aaron's.
    - Terminology.md and images/dsp-architecture.svg/.png are Hazel's, though both have
      been edited jointly.
    - images/Schematic.svg is the hardware wiring diagram, so Aaron's.
    - Items in ProposedStructure.md are assigned by the component they describe.
- **[HW CHECK]:** the item is neither decided nor addressed, and settling it depends on a
  check on the real Pi 5 + UMC202HD. Paste the evidence (dmesg, /proc output, a capture)
  under the item, per CLAUDE.md.
- **HARD:** code can't be written correctly, or can't pass `make test`/`make asan`, until
  this is decided.
- **SOFT:** work can start, but this must be decided before the component is done.
- **PROPOSED:** a recommendation only. It isn't decided.

F8 was decided by C12 and is now in plan.md. C15, F2, F5, F6, F7 and D2 were settled
on 2026-10-29 and have left this file. Aaron's C8 ctld-side review closed 2026-11-28
and has also left this file. Aaron's C10 ctld-side review closed 2026-11-28 and has
also left this file. Aaron's C11 ctld-side review closed 2026-11-28 and has also left
this file. Aaron's C12 ctld-side review closed 2026-11-28 and has also left this file.
Hazel's sides of C13, C14, C16, F1, F9, F10 (audiod, analyzerd) and F11 were
decided the same day and are in plan.md. Aaron's hardware-check parts of C16, F1 and F11,
plus F4, F14, H1, H3 and H4, were resolved on hardware on 2026-10-29/30 and have also left
this file -- their evidence is in [resolved_issues.md](resolved_issues.md). F13 was
resolved 2026-12-02 (`-O2` added to `CFLAGS`, `make test`/`asan`/`memcheck` reconfirmed
green) and has also left this file. F9's user-creation half was resolved the same day
(`os/sysusers.d/dspunit.conf`); its `[HW CHECK]` half stays open below. F10's ctld codes
closed 2026-12-05 (`ctld_exit.h` and `ctld.service` match the scheme). D1, D3 and
Aaron's stale-text items (old §6/§7) were rechecked 2026-12-02 against the current files
and found already fixed by earlier edits that never got reflected here -- removed below,
no new edit needed. Only the remaining open parts are listed below.

IDs are kept from the earlier version (C8-C17, D1-D4, F1-F12; F3 became H1-H4) so
references elsewhere still work. `:NN` references are to ProposedStructure.md unless
another file is named. They were written against earlier versions of the files, so they
may have drifted.

---

## 1. The shared shm contract (HARD, blocks audiod, analyzerd and ctld)

Nothing defines the byte layout, magic/version or creator of any of the four segments
(ring, coeff block, param block, status block). CtldOutline.md §5 says this has to be
settled jointly. Each item below is owned by the side that writes or creates the segment;
the other side reviews.

## 2. audiod

- **[Aaron]** **C13. The udev rule for the UMC202HD.** The systemd half is decided
  (plan.md C13): audiod.service is `BindsTo=`, `After=` and `WantedBy=dev-umc202hd.device`.
  - **Udev rule: RESOLVED (2026-10-30).** `lsusb`: `1397:0507 BEHRINGER International
    GmbH UMC202HD 192k`. Rule at `os/udev/rules.d/99-umc202hd.rules`:
    `SUBSYSTEM=="sound", KERNEL=="card*", ATTRS{idVendor}=="1397", ATTRS{idProduct}=="0507",
    TAG+="systemd", ENV{SYSTEMD_ALIAS}="/dev/umc202hd"`. `Makefile` `deploy` installs it
    and reloads/triggers udev.
  - **[HW CHECK] Still outstanding.** `audiod.service` exists and the plug-in half of
    the chain was confirmed on 2026-12-03 (resolved_issues.md). Still to do: unplug the UMC202HD and paste the journal. It should show
    whether a restart after exit 10 is dropped (the bound device is inactive), and that
    the restart doesn't count toward `StartLimitBurst`.
- **[Aaron]** **[HW CHECK] H2. What is the real output-path latency?** Left over from
  decision C3 (plan.md). Do the DAC→ADC loopback impulse measurement to replace the
  ≈6-8 ms planning range.

## 4. systemd units

- **[Aaron]** **F9. The `dspunit` service user. SOFT.** Decided (plan.md F9): all
  three daemons run as one system user, `dspunit`, not root. The units add the groups and
  limits.
  - **User creation: RESOLVED (2026-12-02).** `os/sysusers.d/dspunit.conf` creates it as a
    *system* user (`systemd-sysusers --dry-run` confirmed UID/GID 986, under 1000), no
    login shell (`/usr/sbin/nologin`), so logind's `RemoveIPC` never deletes the segments.
    `Makefile`'s `deploy` target now prints the install step
    (`cp .../sysusers.d/*.conf /etc/sysusers.d/` + `systemd-sysusers`) before
    `daemon-reload`/`enable --now`, so the user exists before any unit referencing
    `User=dspunit` starts.
  - **[HW CHECK] Still outstanding.** Once audiod runs: if it exits 22 because
    `pthread_setschedparam` fails with `EPERM` despite `LimitRTPRIO=80`, paste the kernel
    config's `CONFIG_RT_GROUP_SCHED` line.
- **[Aaron]** **F12. `make deploy` can't ship the daemons yet. SOFT.**
  - There's no aarch64 sysroot for `-lasound`/`-lsystemd` (Makefile:27).
  - Until the sysroot exists, build natively on the Pi.
  - (2026-12-05) The old second bullet ("Makefile:247 enables `ctld` and
    `rt-tune.service`, neither of which exists yet") is stale: both exist and ran on the
    Pi on 2026-12-03. Only the sysroot half is still open.

## 5. Hardware

- **[Aaron]** **[HW CHECK] C17. The preamp gain range is unconfirmed.** §7.1 and dsp:219
  need 50-60 dB of gain. Behringer doesn't publish a knob-range spec for the UMC202HD.
  - **Partial measurement, Input 2 only (2026-10-30):** XLR mic, +48V, ambient room noise
    as the test signal, knob full CCW vs full CW, 3s captures: -80.60 dBFS RMS at min,
    -33.84 dBFS RMS at max. Range: 46.76 dB -- short of the 50-60 dB needed.
  - Input 1 could not be verified -- repeated attempts gave no measurable change between
    min and max gain even after confirming the knob affects the live meter, unresolved.
  - Still open: Input 1 unverified, and 46.76 dB on Input 2 doesn't meet the spec as
    measured.

## 8. By owner

- **Aaron:**
  - the unplug check in C13 (udev rule resolved 2026-10-30), C17 and F12;
  - H2;
  - the EPERM check (F9).


---

<!-- ===== Part 4: verbatim copy of discrepancies/resolved_issues.md (d2a58c9) ===== -->

# ARCHIVE.md/resolved_issues.md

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


---

<!-- ===== Part 5: verbatim copy of discrepancies/BringUpNeeds.md (d2a58c9) ===== -->

# ARCHIVE.md/BringUpNeeds.md

# Pi Bring-Up: Evidence Needed

From Hazel, 2026-12-06, about ShortPlan's "RT kernel + full CPU isolation: real
instability, unresolved". `f4f7a60` ("attach Evidence") describes the failures but
attaches no raw output. Under CLAUDE.md's hardware rule, nobody proposes a fix until the
items below are pasted in as real output.

## 1. `os/rt-tune.sh` power concern: check before ruling it out

Only the governor line affects power (`os/rt-tune.sh:46`):
```sh
echo performance > "$gov" || log "WARNING: could not set governor at $gov"
```
Moving IRQs off cores 2-3 and disabling `irqbalance` cost nothing measurable.

That governor line probably changes little while the daemons run:
- audiod keeps core 3 at 100% on purpose. `src/audio/main.c:297-298` loops without
  sleeping:
  ```c
  while (now_ns() < pace_poll_from(&g_pace))
      ;
  ```
  Your 2026-12-05 journal agrees: 87.9 s of CPU time over an 88.6 s run.
- If all four Pi 5 cores share one clock setting, a load-following governor already holds
  every core at full speed whenever audiod runs. Then `performance` only changes the idle
  case. This is unverified. Paste the output of:
  ```sh
  cat /sys/devices/system/cpu/cpufreq/policy0/related_cpus   # expect: 0 1 2 3
  cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
  vcgencmd measure_clock arm    # daemons running, BEFORE running rt-tune.sh
  ```
  If the clock already reads at or near the maximum, `rt-tune.sh` adds about nothing.

## 2. Problems with the power hypothesis

- **CPU load is the same in the stable and failing cases.** audiod uses a full core on
  every setup. Full isolation (`os/cmdline.txt:1`: `isolcpus=3 nohz_full=3
  rcu_nocbs=3`) moves other work off core 3; it doesn't make the loop draw more.
  - Confirm audiod was actually running at 100% during the 100+ min stock-kernel soak.
    If it wasn't, that comparison doesn't hold.
- **Your 2026-12-05 readings found no power problem:** `get_throttled` = `0x0`,
  `max_current` = 5000, no undervoltage or over-current lines in dmesg
  (`resolved_issues.md`, "audiod exit 12"). This contradicts `Components.md:45`
  ("CONFIRMED (2026-12-04)" brownout). One of the two needs correcting once this is
  settled.
- **"Stock kernel is stable" changes two things at once:**
  - stock = `-rpi-2712`, the Pi 5-specific build;
  - RT = `-rpi-v8-rt`, the generic 64-bit build plus PREEMPT_RT.
- **Alternative to test (hypothesis, not a fix):** a FIFO-80 thread looping on an
  isolated core can starve kernel housekeeping that must run on that core. Other cores
  then block on it, and the system slows until it hangs. This would show as
  `blocked for more than N seconds` or `rcu_preempt detected stalls` in the kernel log
  (item D below). It fits the gradual hang better than the instant power-offs.

## 3. Evidence to paste, per trial

### A. Logs captured off the Pi
The Pi's own screen dies with it. Record from another machine:
```sh
ssh pi@audioPiCS370 'dmesg -wT' | tee dmesg-trialN.log
ssh pi@audioPiCS370 'while :; do date +%T.%N; vcgencmd pmic_read_adc; vcgencmd measure_temp; vcgencmd measure_clock arm; vcgencmd get_throttled; sleep 1; done' | tee power-trialN.log
```
- Paste both files whole, especially the last lines before the failure. Include them
  even if nothing unusual showed.

### B. Previous boot's journal
Raspberry Pi OS doesn't keep the journal across reboots by default.
- Before the next trial:
  ```sh
  ls /var/log/journal    # if missing:
  sudo mkdir -p /var/log/journal && sudo systemctl restart systemd-journald
  ```
- After each failure:
  ```sh
  journalctl --list-boots
  journalctl -b -1 -o short-monotonic
  journalctl -b -1 -u audiod -u analyzerd -u ctld -o short-monotonic
  ```

### C. Reset reason (the most direct power test)
The Pi 5 records why it reset, and the record survives the power-off. After the reboot
that follows a failure:
```sh
xxd /proc/device-tree/chosen/power/power_reset
xxd /proc/device-tree/chosen/power/usb_over_current_detected
```
- Note whether the Pi rebooted by itself or stayed off, and the LED state (color, blink
  pattern).

### D. During a gradual hang, while SSH still answers
```sh
echo w | sudo tee /proc/sysrq-trigger; dmesg | tail -200   # dumps blocked tasks
ps -eLo pid,tid,psr,rtprio,cls,stat,wchan:32,comm
cat /proc/sys/kernel/sched_rt_runtime_us /proc/sys/kernel/hung_task_timeout_secs
```

### E. Setup record, for every trial including the stable ones
- `uname -a`
- `cat /proc/cmdline`
- governor (item 1)
- whether audiod was running and at 100% (`ps` line above, or `top -H`)
- run length, time to failure, failure mode (power-off / reboot / gradual hang)
- A "stable" window only counts if it ran longer than the few minutes a failure takes.

## 4. Trials that separate the variables

Each should run about as long as the 100+ min stock soak, with items A-E collected:
- RT kernel (`-rpi-v8-rt`), **no** isolation params.
- Stock kernel (`-rpi-2712`), **all three** params: `isolcpus=3 nohz_full=3 rcu_nocbs=3`.
- Only after both: RT kernel, all three params, plus `rt-tune.sh`. Run it with the
  UMC202HD attached; it exits with an error if no `xhci_hcd` IRQ exists.

## 5. Trial 1 results (2026-12-08): RT kernel, no isolation — crash reproduced

Ran short (~2.5 min to failure, not the full 100+ min) because of time, but it failed fast
enough that duration wasn't the limiting factor. Setup matched the original stock soak:
phone into line-in playing music, mic live picking up the background music.

### Config
- `uname -a`: `Linux audioPiCS370 6.18.65+rpt-rpi-v8-rt #1 SMP PREEMPT_RT Debian
  1:6.18.65-1+rpt1 (2026-11-27) aarch64 GNU/Linux`
- `/proc/cmdline` had `isolcpus=3 nohz_full=3 rcu_nocbs=3` stripped (edited
  `/boot/firmware/cmdline.txt`, backup at `/boot/firmware/cmdline.txt.trial3-backup`,
  rebooted). Everything else in cmdline unchanged.
- `scaling_governor` was already `performance` fresh off this boot, before `rt-tune.sh`
  was run manually at all. It's a boot-time default on this image, not something
  `rt-tune.sh` itself is responsible for setting here — needs tracking down where that
  comes from (no obvious systemd unit found yet).
- `related_cpus` for policy0: `0 1 2 3` — confirmed, one cpufreq policy for all four
  cores, matching item 1's concern.

### Timeline
- `21:02:47` — UMC202HD enumerates: `usb 3-1: New USB device found ... Product:
  UMC202HD 192k, Manufacturer: BEHRINGER`, on `xhci-hcd.1` (USB bus 3).
- `21:02:48–49` — `audiod` starts (`systemctl status`: active, PID 1424);
  `snd-usb-audio` driver registers.
- `21:02:50` — **8 consecutive** `xhci-hcd xhci-hcd.1: WARN: buffer overrun event for
  slot 1 ep 4 on endpoint` lines, back to back, no other message between them.
- Same moment — both external capture sessions (external `dmesg -wT` and the
  power-polling loop, both run from a separate machine per item A) die mid-stream.
  The power log's last clean sample is `21:02:48.179302402`, `throttled=0x0`, temp
  42.2'C, `frequency(0)=2400020480` — nothing unusual right up to the cutoff. The
  dmesg capture file ends mid-burst, right after the 8th overrun line.
- Several minutes later, observed live at the physical console (not in any log):
  shell stopped completing commands — typed characters echoed, Enter never returned
  a new prompt. Tried SysRq at the physical keyboard (Alt+SysRq+W/T/L): kernel
  decoded the key and printed `"this sysrq operation is disabled"` to the screen each
  time — i.e. the kernel was still alive enough to handle an interrupt and write to
  the console, it's just that Raspberry Pi OS's default sysrq policy bitmask doesn't
  include the debug-dump functions. Not evidence either way on its own, but rules out
  a totally dead kernel at that point.
- System then rebooted on its own, hung on the boot/reboot screen, and repeated the
  same failure ~30s later (consistent with `audiod.service` being `enabled` and
  systemd retrying it automatically before the system had fully stabilized). UMC202HD
  was unplugged to break the loop.
- First boot after recovery: `/proc/device-tree/chosen/power/power_reset` =
  `00 00 00 00`, `/proc/device-tree/chosen/power/usb_over_current_detected` =
  `00 00 00 00`. No over-current flagged, no power-loss/brownout reset reason
  recorded.

### What this changes
- **This reproduced with zero isolation params set.** That's evidence against the
  "FIFO thread on an isolated core starves housekeeping" hypothesis in section 2 —
  there is no isolated core in this trial for anything to be starved on.
- The proximate, logged event is a **USB xHCI buffer-overrun storm on the audio
  endpoint**, starting the same second `audiod`'s RT thread goes live, not a generic
  "core pegged at 100%" symptom. Something is keeping the kernel from servicing that
  endpoint's isochronous transfers in time right as the RT thread starts.
- **Zero `power_reset` / zero `usb_over_current_detected` contradicts `Components.md`
  line 45's "CONFIRMED (2026-12-04) brownout."** This looks like a software or
  watchdog-triggered reboot (`reboot=w` is in cmdline, `bcm2835-wdt` is active), not a
  power event. Per section 2's note, one of the two claims needs correcting — this is
  that correction, pending review.

### Still open
- Item B (previous boot's journal) is still unusable: `Storage=persistent` was set via
  an `/etc/systemd/journald.conf.d/` drop-in (which `systemd-analyze cat-config`
  confirms should win over the vendor's `/usr/lib/systemd/journald.conf.d/
  40-rpi-volatile-storage.conf`), restarted, and `journalctl --header` still reports
  the runtime journal path (`/run/log/journal/...`), not a system one. Not resolved
  this session; the boot that just crashed has no retrievable journal (`/run` is
  tmpfs, wiped by the power-off before anything could be flushed).
  *Later: resolved 2026-12-09 -- the drop-in is now tracked as
  `os/journald.conf.d/99-persistent.conf`, installed by `make deploy`'s printed steps
  together with `systemd-tmpfiles --create --prefix /var/log/journal` (a bare `mkdir`
  doesn't set the ownership journald expects, which is the likely reason this needed
  an untracked extra reboot before). Confirmed across a real `sudo reboot` on
  `audioPiCS370`; see `os/VERIFY.md`'s checklist for the pasted
  `journalctl --list-boots`/`--header` evidence.*
- Trial 2 (stock kernel, all three isolation params) not yet run.
- Trial 1 ran ~2.5 min, well short of the 100+ min the stock soak ran — it failed fast
  enough that this likely didn't matter here, but it means we don't have a "ran the
  full comparable duration and stayed up" result for this config, only a fast-failure
  result.
- Why the busy-spin RT thread starting correlates, within ~1-2 seconds, with the xHCI
  endpoint on a *different* USB controller (`xhci-hcd.1`, bus 3) overrunning is not
  explained yet — worth checking `/proc/interrupts` and RT thread CPU affinity /
  `sched_rt_runtime_us` next, not guessing at a fix from this alone.

## 6. Root cause found (2026-12-08/09): `rcu_nocbs=3` has never worked on this kernel

Every claim below has its raw command+output attached. Persistent journaling (section 3)
started working partway through this session (an `/etc/systemd/journald.conf.d/
99-persistent.conf` drop-in setting `Storage=persistent` was added; it took effect on a
later reboot, cause not fully nailed down), which is how we got the Pi's own uncut
journal for the boot that crashed, instead of only the externally-captured log that died
when the network did.

### Claim: the xHCI overrun is a harmless, recovered-from transient, not the failure
Real journal for the boot that crashed under trial-1 config (`journalctl -b -1 -o
short-monotonic`), real phone+mic audio flowing, UMC202HD attached:
```
[ 1594.753157] audioPiCS370 systemd[1]: Starting audiod.service - audiod: UMC202HD I/O daemon...
[ 1594.771955] audioPiCS370 audiod[1333]: audiod: shm ready, gen 13614693 (seeded)
[ 1595.215994] audioPiCS370 audiod[1333]: audiod: capture: S32_LE, 96000 Hz, period 48, buffer 96
[ 1595.635233] audioPiCS370 audiod[1333]: audiod: playback: S32_LE, 96000 Hz, period 48, buffer 96
[ 1595.640034] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.640323] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.640464] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.640623] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.640775] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.640905] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.641064] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.641189] audioPiCS370 kernel: xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[ 1595.652289] audioPiCS370 systemd[1]: Started audiod.service - audiod: UMC202HD I/O daemon.
[ 1596.901549] audioPiCS370 audiod[1333]: audiod: mute state 1 (waiting on 0x0)
[ 1596.916725] audioPiCS370 audiod[1333]: audiod: mute state 2 (waiting on 0x0)
```
8 overrun lines, all within 1.2 seconds of stream start, then normal operation resumes
(`mute state 1`/`2`) 1.26 s later. Same 8-line pattern showed up in trial 1's *external*
dmesg capture too (section 5), independent of isolation config -- it happens every time
audiod starts, isolation or not, and is not what kills the system.

### Claim: the actual killer is audiod's own RT thread starving `rcuc/3`
Same journal, same boot, ~209 s after the lines above:
```
[ 1805.688121] audioPiCS370 kernel: rcu: INFO: rcu_preempt self-detected stall on CPU
[ 1805.691838] audioPiCS370 kernel: CPU: 3 UID: 985 PID: 1337 Comm: audiod Not tainted 6.18.65+rpt-rpi-v8-rt #1 PREEMPT_RT  Debian 1:6.18.65-1+rpt1
[ 1805.692328] audioPiCS370 kernel: rcu: INFO: rcu_preempt self-detected stall on CPU
[ 1805.692375] audioPiCS370 kernel: CPU: 3 UID: 985 PID: 1337 Comm: audiod Not tainted 6.18.65+rpt-rpi-v8-rt #1 PREEMPT_RT  Debian 1:6.18.65-1+rpt1
[ 1805.692635] audioPiCS370 kernel: rcu: INFO: rcu_preempt self-detected stall on CPU
[ 1805.692742] audioPiCS370 kernel: CPU: 3 UID: 985 PID: 1337 Comm: audiod Not tainted 6.18.65+rpt-rpi-v8-rt #1 PREEMPT_RT  Debian 1:6.18.65-1+rpt1
[ 1805.692995] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 1808.488020] audioPiCS370 kernel: usb 1-2: reset low-speed USB device number 2 using xhci-hcd
[ 1868.708122] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 1931.728085] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 1994.748090] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2057.768083] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2120.788081] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2183.808083] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2309.848086] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2309.848457] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2372.868085] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2435.888083] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2498.908085] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2561.928083] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2624.948082] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2687.968112] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2750.988117] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2814.008084] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2877.028083] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 2940.048087] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
[ 3003.068089] audioPiCS370 kernel: rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:
```
Self-detected stall at t=1805.69 (209 s after start), naming `CPU: 3`, `Comm: audiod`
directly. Repeats every ~63 s for the next ~1200 s (20 min) until the log for that boot
ends (the Pi rebooted). `audiod`'s RT thread is confirmed `SCHED_FIFO` priority 80,
pinned to core 3 and never sleeps by design (plan.md C1/C5/F1) -- a thread like that
will never let a lower-priority thread on the same core run, so CPU 3's own `rcuc/3`
kthread (responsible for reporting that core's RCU quiescent states) starves. This is
exactly section 2's "Alternative to test" hypothesis, almost word for word, before we
had any evidence either way.

### Claim: `rcu_nocbs=3`/`nohz_full=3` are no-ops on this kernel -- direct evidence
From the Pi, this boot, with `isolcpus=3 nohz_full=3 rcu_nocbs=3` restored in
`/proc/cmdline` (trial 3):
```
aaronpi@audioPiCS370:~ $ journalctl -b 0 -k | grep -i rcu
Dec 08 22:57:28 audioPiCS370 kernel: Kernel command line: reboot=w coherent_pool=1M 8250.nr_uarts=1 pci=pcie_bus_safe cgroup_disable=memory numa_policy=interleave nvme.max_host_mem_size_mb=32  numa=fake=8 system_heap.max_order=0 smsc95xx.macaddr=88:A2:9E:6A:6B:7E vc_mem.mem_base=0x3fc00000 vc_mem.mem_size=0x40000000  console=ttyAMA10,115200 console=tty1 root=PARTUUID=f1e01dd1-02 rootfstype=ext4 fsck.repair=yes rootwait ds=nocloud;i=rpi-imager-1796519988553 cfg80211.ieee80211_regdom=US isolcpus=3 nohz_full=3 rcu_nocbs=3
Dec 08 22:57:28 audioPiCS370 kernel: Unknown kernel command line parameters "ds=nocloud;i=rpi-imager-1796519988553 nohz_full=3 rcu_nocbs=3", will be passed to user space.
Dec 08 22:57:28 audioPiCS370 kernel: rcu: Preemptible hierarchical RCU implementation.
Dec 08 22:57:28 audioPiCS370 kernel: rcu:         RCU event tracing is enabled.
Dec 08 22:57:28 audioPiCS370 kernel: rcu:         RCU priority boosting: priority 1 delay 500 ms.
Dec 08 22:57:28 audioPiCS370 kernel: rcu:         RCU_SOFTIRQ processing moved to rcuc kthreads.
Dec 08 22:57:28 audioPiCS370 kernel: rcu: RCU calculated value of scheduler-enlistment delay is 25 jiffies.
Dec 08 22:57:28 audioPiCS370 kernel: rcu: srcu_init: Setting srcu_struct sizes based on contention.
Dec 08 22:57:28 audioPiCS370 kernel: rcu: Hierarchical SRCU implementation.
Dec 08 22:57:28 audioPiCS370 kernel:     rcu_nocbs=3
```
`isolcpus=3` is *not* in the "unknown parameters" list -- only `nohz_full=3` and
`rcu_nocbs=3` are, and the last line shows `rcu_nocbs=3` landing as a literal string in
userspace environment, not consumed by the kernel at all.

Second, direct proof CPU 3 still owns its own RCU-core kthread (if `rcu_nocbs=3` worked,
it would not; callback duty would move to `rcuo/*` threads instead):
```
aaronpi@audioPiCS370:~ $ ps -eo pid,comm | grep -i rcu
dmesg | grep -iE "nocb|rcuo|rcuc"
      4 kworker/R-rcu_gp
      6 kworker/R-kvfree_rcu_reclaim
     17 rcu_preempt
     18 rcub/0
     19 rcu_exp_par_gp_kthread_worker/0
     20 rcuc/0
     21 rcu_exp_gp_kthread_worker
     28 rcuc/1
     36 rcuc/2
     44 rcuc/3
     51 rcu_tasks_kthread
     52 rcu_tasks_rude_kthread
     53 rcu_tasks_trace_kthread
    111 kworker/u16:3-kvfree_rcu_reclaim
[    0.000000] Unknown kernel command line parameters "ds=nocloud;i=rpi-imager-1796519988553 nohz_full=3 rcu_nocbs=3", will be passed to user space.
[    0.000000] rcu:     RCU_SOFTIRQ processing moved to rcuc kthreads.
```
`rcuc/3` (PID 44) exists. No `rcuo/*` thread exists anywhere in the list. This is true
on `6.18.65+rpt-rpi-v8-rt` regardless of what `cmdline.txt` says, in every configuration
this team has tested, including before this session -- the original "full isolation:
real instability" claim that opened this file never had raw evidence attached (see
section intro), so we don't know if it hit this same mechanism or something else.

### Claim: with isolation restored anyway, the same real test ran 49+ minutes clean
Same real audio-source setup (computer output -> UMC202HD line-in, mic resting on the
speaker), same UMC202HD, same cmdline otherwise, just with `isolcpus=3 nohz_full=3
rcu_nocbs=3` restored (the two RCU params confirmed dead above, `isolcpus=3` confirmed
live):
```
aaronpi@audioPiCS370:~ $ journalctl -b 0 -k | grep -i rcu_preempt
aaronpi@audioPiCS370:~ $
```
(empty -- zero stalls, checked at the ~209 s mark where trial 1 hit its first one, and
again later)
```
aaronpi@audioPiCS370:~ $ systemctl status audiod | grep Active
     Active: active (running) since Tue 2026-12-08 22:58:03 MST; 49min ago
aaronpi@audioPiCS370:~ $ ps -eLo pid,tid,psr,rtprio,cls,stat,comm | grep -i audiod
   1133    1133   2      -  TS SLsl audiod
   1133    1138   3     80  FF DLsl audiod
```
RT thread confirmed still pinned (`psr 3`, `rtprio 80`, `FF`) 49 minutes in, past both
trial 1's first stall (209 s) and its total failure window (~20-30 min), with zero
stalls logged.

**Caveat, attached honestly rather than left out:** partway through this run,
`analyzerd`'s status read `"analysing: no estimate yet (Source below gate?)"` --
```
aaronpi@audioPiCS370:~ $ systemctl status analyzerd --no-pager | grep Status
     Status: "analysing: no estimate yet (Source below gate?)"
```
-- because the computer's line-in-cabled output had paused/wasn't confirmed live for
part of the run (the user could confirm the mic-audible speaker path but not the
separately-cabled line-in path directly). This doesn't invalidate the RCU-stall
comparison itself -- `audiod`'s RT thread busy-loops on CPU 3 identically whether muted
or gated-closed or not (plan.md C1/F1; confirmed still `FF`/`psr 3` throughout per the
`ps` output above) -- but it does mean this run isn't a complete, fully-loaded,
confirmed-signal-the-whole-way-through soak. A clean rerun with a confirmed live signal
throughout is still worth doing if time allows.

### What this means for a fix
- **Not fixable from `os/cmdline.txt` alone.** `rcu_nocbs=`/`nohz_full=` are dead
  parameters on this kernel (direct evidence above); whatever protection "full
  isolation" provides in practice, it isn't coming from those two.
- **A real fix belongs in audiod (Hazel) or in the kernel build:** either the RT thread
  needs to periodically yield/block long enough for `rcuc/3` to run, or the kernel needs
  an actual `CONFIG_RCU_NOCB_CPU` build -- not verified directly (we inferred it from the
  "Unknown parameter" message and the missing `rcuo/*` threads above, not from reading
  the running kernel's `.config` itself; that'd be worth confirming for certain).
- **Immediate, low-risk recommendation:** keep `isolcpus=3` in `cmdline.txt` -- it's the
  one param here with confirmed real effect -- regardless of what happens with
  `nohz_full=`/`rcu_nocbs=3`, which are dead weight on this kernel and could be dropped,
  or kept as documentation of intent; team's call, not done unilaterally here.
- Still open: a full clean 100+ min trial-3 soak with a confirmed-live signal the whole
  way through, and someone checking the running kernel's actual `.config` for
  `CONFIG_RCU_NOCB_CPU`/`CONFIG_NO_HZ_FULL` to confirm the inference above directly
  instead of from the symptom.

Trial 3 itself ran 49 minutes clean, then (after an accidental physical power-off
interrupted it) 22+ minutes clean again on the restart, before attention moved to
section 7 below. Not yet run to the full 100+ min target in one unbroken stretch.

## 7. New, separate finding (2026-12-09): a continuous audiod xrun storm, unrelated to
## the RCU-stall work above -- not fixed tonight, flagged for Hazel

Every claim below has its raw command+output attached, same as section 6.

### How it was found
`analyzerd` was reading `"analysing: no estimate yet (Source below gate?)"`. Checked the
UMC202HD's own level meter first -- SIG lit, CLIP active (gain was then backed off) --
so a low Source level didn't fit, and the gate itself is generous (`-50 dBFS` RMS,
`analysis/main.c:77`). `tools/storelog_dump.py` (copied by hand onto the Pi tonight as
`~/storelog_dump.py`; not currently in `make deploy`'s file set) read
`/var/lib/dspunit/levels.dlog` directly:
```
aaronpi@audioPiCS370:~ $ sudo python3 ~/storelog_dump.py --follow --last 5 /var/lib/dspunit/levels.dlog
seq      32599  off    2607920  t     4577.5s  hops  0/0   src   -inf rms   -inf pk  sys   -inf rms   -inf pk  no estimate  drop 0  resets 0  frames 0
seq      32600  off    2608000  t     4578.5s  hops  0/0   src   -inf rms   -inf pk  sys   -inf rms   -inf pk  no estimate  drop 0  resets 0  frames 0
seq      32601  off    2608080  t     4579.5s  hops  0/0   src   -inf rms   -inf pk  sys   -inf rms   -inf pk  no estimate  drop 0  resets 0  frames 0
```
Not a low level -- `hops 0/0, frames 0` on every record. `analyzerd` never reads a single
audio hop from the ring, at all. The same log shows this worked earlier the same boot:
```
seq      27346  off    2187680  t     3175.0s  hops 12/12  src  -45.4 rms  -40.0 pk  sys  -85.0 rms  -71.9 pk  delay    9.34 ms  coh  nan  drop 0  resets 0  frames 98304
seq      27363  off    2189040  t     3192.0s  hops 12/12  src  -45.4 rms  -39.9 pk  sys  -83.3 rms  -69.0 pk  delay    4.07 ms  coh  nan  drop 0  resets 0  frames 98304
```
`audiod`'s own journal (not `analyzerd`'s -- that was the original suspect, wrongly)
showed the real cause:
```
aaronpi@audioPiCS370:~ $ journalctl -u audiod -b 0 --no-pager | tail -40
Dec 09 00:44:25 audioPiCS370 audiod[1243]: audiod: xrun: 142217 total, relocked
Dec 09 00:44:25 audioPiCS370 audiod[1243]: audiod: xrun: 142218 total, relocked
Dec 09 00:44:25 audioPiCS370 audiod[1243]: audiod: xrun: 142219 total, relocked
Dec 09 00:44:25 audioPiCS370 audiod[1243]: audiod: xrun: 142220 total, relocked
Dec 09 00:44:25 audioPiCS370 audiod[1243]: audiod: xrun: 142221 total, relocked
Dec 09 00:44:26 audioPiCS370 audiod[1243]: audiod: xrun: 142255 total, relocked
Dec 09 00:44:26 audioPiCS370 audiod[1243]: audiod: xrun: 142256 total, relocked
```
Dozens of xrun/relock cycles logged within the same one-second window -- far faster than
any real audio period rate. This fully explains `hops 0/0`: `audiod` never holds a
stable capture/playback window long enough to write anything `analyzerd` can read.

### Ruled out tonight, each with its own test and evidence

**Not a stale/diagnostic binary** -- `audiod`'s own startup line confirms the real,
reverted config is what's running (`AUDIOD_PERIODS` = 2, section 6's diagnostic was
never left in):
```
aaronpi@audioPiCS370:~ $ journalctl -u audiod -b 0 --no-pager | grep -E 'capture:|playback:' | head -5
Dec 09 00:21:26 audioPiCS370 audiod[772]: audiod: capture: S32_LE, 96000 Hz, period 48, buffer 96
Dec 09 00:21:27 audioPiCS370 audiod[772]: audiod: playback: S32_LE, 96000 Hz, period 48, buffer 96
Dec 09 00:21:29 audioPiCS370 audiod[772]: audiod: close playback: No such device
Dec 09 00:21:29 audioPiCS370 audiod[772]: audiod: close capture: No such device
Dec 09 00:25:27 audioPiCS370 audiod[1243]: audiod: capture: S32_LE, 96000 Hz, period 48, buffer 96
```

**Not fixed by a plain `audiod` restart**, with the UMC202HD confirmed physically
present (SIG lit, no CLIP):
```
aaronpi@audioPiCS370:~ $ sudo systemctl restart audiod; sleep 5; journalctl -u audiod -b 0 --no-pager | tail -15
Dec 09 00:45:30 audioPiCS370 audiod[1405]: audiod: xrun: 866 total, relocked
Dec 09 00:45:30 audioPiCS370 audiod[1405]: audiod: xrun: 867 total, relocked
Dec 09 00:45:30 audioPiCS370 audiod[1405]: audiod: xrun: 879 total, relocked
Dec 09 00:45:30 audioPiCS370 audiod[1405]: audiod: xrun: 880 total, relocked
```
A brand-new process, 880 xruns within 5 seconds of starting.

**Not a USB enumeration/speed problem** -- `lsusb -t` shows the UMC202HD correctly
negotiated at 480M high-speed, no downgrade, before and after the port change tested
below:
```
aaronpi@audioPiCS370:~ $ lsusb -t
/:  Bus 003.Port 001: Dev 001, Class=root_hub, Driver=xhci-hcd/2p, 480M
    |__ Port 001: Dev 003, If 0, Class=Audio, Driver=snd-usb-audio, 480M
    |__ Port 001: Dev 003, If 1, Class=Audio, Driver=snd-usb-audio, 480M
    |__ Port 001: Dev 003, If 2, Class=Audio, Driver=snd-usb-audio, 480M
    |__ Port 001: Dev 003, If 3, Class=Application Specific Interface, Driver=[none], 480M
```

**Not matched by kernel-level USB errors** -- `dmesg -T` right at the restart shows only
the familiar one-time startup overrun transient (section 6), nothing repeating anywhere
near the xrun rate:
```
aaronpi@audioPiCS370:~ $ dmesg -T | tail -20
[Wed Dec  9 00:45:24 2026] xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
[Wed Dec  9 00:45:24 2026] xhci-hcd xhci-hcd.1: WARN: buffer overrun event for slot 1 ep 4 on endpoint
```
Two lines, once, at restart -- not dozens per second. The kernel/USB layer isn't
reporting trouble; whatever's failing is at or above `audiod`'s own ALSA-level recovery
loop.

**Not fixed by a real hardware power-cycle of the UMC202HD itself** (unplugged from
USB -- it's bus-powered, so this fully power-cycles it -- and replugged):
```
[Wed Dec  9 00:51:47 2026] usb 3-1: USB disconnect, device number 3
[Wed Dec  9 00:52:29 2026] usb 3-1: new high-speed USB device number 4 using xhci-hcd
[Wed Dec  9 00:52:29 2026] usb 3-1: Product: UMC202HD 192k
[Wed Dec  9 00:52:29 2026] usb 3-1: Manufacturer: BEHRINGER
```
```
aaronpi@audioPiCS370:~ $ journalctl -u audiod -b 0 --no-pager | tail -15
Dec 09 00:53:15 audioPiCS370 audiod[1483]: audiod: xrun: 5463 total, relocked
Dec 09 00:53:15 audioPiCS370 audiod[1483]: audiod: xrun: 5477 total, relocked
```
A fresh device enumeration (`device number 4`) and a fresh `audiod` process (PID 1483)
still hit 5477 xruns within under a minute.

**Not fixed by moving to a different USB port** on the Pi:
```
aaronpi@audioPiCS370:~ $ lsusb -t
/:  Bus 001.Port 001: Dev 001, Class=root_hub, Driver=xhci-hcd/2p, 480M
    |__ Port 001: Dev 003, If 0, Class=Audio, Driver=snd-usb-audio, 480M
    |__ Port 002: Dev 002, If 0, Class=Human Interface Device, Driver=usbhid, 1.5M
```
```
aaronpi@audioPiCS370:~ $ journalctl -u audiod -b 0 --no-pager | tail -10
Dec 09 00:58:11 audioPiCS370 audiod[1561]: audiod: xrun: 924 total, relocked
Dec 09 00:58:11 audioPiCS370 audiod[1561]: audiod: xrun: 933 total, relocked
```
UMC202HD moved from bus 3/port 1 to bus 1/port 1; PID 1561 (a fresh restart on the new
port) hit 933 xruns within seconds.

**Not a power-delivery/cable-sag problem** -- checked while the storm was actively
running:
```
aaronpi@audioPiCS370:~ $ vcgencmd get_throttled
throttled=0x0
```
No under-voltage detected, ever, this boot.

**Not sensitive to physically flexing the cable.** User gently flexed the USB cable at
both ends while watching `journalctl -u audiod -f` live; reported "doesn't change
anything" -- a direct observation, not a captured log, noted honestly as such.

**Not an IRQ-affinity drift onto the isolated core.** Hypothesis: `rt-tune.service`
redistributes IRQs only once, at boot (`Type=oneshot`), so a *new* IRQ handed to the
UMC202HD after tonight's several hot-unplugs/port-changes could in principle land back
on CPU 3 and be starved by `audiod`'s RT thread the same way `rcuc/3` is (section 6).
Checked directly:
```
aaronpi@audioPiCS370:~ $ grep -iE "xhci" /proc/interrupts
130:     193412          0          0          0 rp1_irq_chip  31 Edge      xhci-hcd:usb1
135:     638481          0          0          0 rp1_irq_chip  36 Edge      xhci-hcd:usb3
```
All interrupt counts for both xHCI lines are in the CPU-0 column; zero on CPU 3. Ruled
out.

### Found: `wait_capture()`'s one-period deadline is the direct cause

`src/audio/main.c:228-315` already carried a comment marking exactly this area as
unverified: a `(Aaron, 2026-12-05)` note, explicitly flagged "a proposal for her
[Hazel's] review, not a unilateral change. Not yet verified on hardware" -- added to fix
a *different*, real bug (`resolved_issues.md`, "audiod exit 12 (stop-drain stall)": an
unbounded capture-ready spin could hang forever if `snd_pcm_avail_update()` ever stuck
below `n`). The fix replaced that unbounded spin with a hard one-period deadline
(`g_pace.period_ns` -- 0.5 ms at `period 48 @ 96000 Hz`), timing out into an ordinary
xrun/relock instead of a hang.

Tested the hypothesis that this 0.5 ms margin is itself too tight and is what's causing
every xrun in this section, by doing exactly what the comment said to do to revert it
(commented out the `wait_capture()` call, restored the original unbounded spin that was
already sitting there commented-out -- nothing deleted, `wait_capture()` itself kept
intact and just marked `__attribute__((unused))` to satisfy `-Werror`). Built, tested,
and `asan`'d clean before deploying:
```
cc ... -c src/audio/main.c -o build/native/obj/src/audio/main.o
(no warnings/errors)
EXIT:0   (make test)
EXIT:0   (make asan)
```
Deployed the diagnostic binary only (`make deploy`, then manually installed just
`audiod` -- stop, `cp`, start, since `make deploy` is copy-only by design and installing
the full first-boot sequence wasn't needed for a single-binary swap):
```
aaronpi@audioPiCS370:~ $ sudo systemctl stop audiod && sudo cp ~/dspunit-deploy/bin/audiod /usr/local/bin/audiod && sudo systemctl start audiod && sleep 3 && journalctl -u audiod -b 0 --no-pager | tail -15
Dec 09 01:29:23 audioPiCS370 audiod[1561]: audiod: xrun: 234873 total, relocked
Dec 09 01:29:23 audioPiCS370 audiod[1561]: audiod: RT thread exit 0 (clean stop)
Dec 09 01:29:23 audioPiCS370 audiod[1738]: audiod: shm ready, gen 6338930 (prev + 1)
Dec 09 01:29:23 audioPiCS370 audiod[1738]: audiod: capture: S32_LE, 96000 Hz, period 48, buffer 96
Dec 09 01:29:23 audioPiCS370 audiod[1738]: audiod: playback: S32_LE, 96000 Hz, period 48, buffer 96
Dec 09 01:29:23 audioPiCS370 audiod[1738]: audiod: mute state 1 (waiting on 0x0)
Dec 09 01:29:23 audioPiCS370 audiod[1738]: audiod: mute state 2 (waiting on 0x0)
```
Confirmed clean 20+ seconds later, straight from `audiod`'s own heartbeat:
```
Dec 09 01:29:53 audioPiCS370 audiod[1738]: audiod: heartbeat uptime=30s rss_kb=6460 fds=5 periods=59983 xruns=0 rej_param=0 rej_coeff=0 mute=2
```
`xruns=0` across 59,983 periods, where the previous binary (PID 1561, same hardware, same
port, same cable, same everything else) had been xrunning continuously just moments
before (`xrun: 234873 total` right up to the stop). And `analyzerd` immediately started
seeing real data again, unprompted:
```
aaronpi@audioPiCS370:~ $ systemctl status analyzerd --no-pager | grep Status; sudo python3 ~/storelog_dump.py --last 3 /var/lib/dspunit/levels.dlog
Status: "analysing: delay 4.88 ms, transfer: waiting for a trusted delay"
seq      37099  off    2967920  t     4180.2s  hops 11/11  src  -44.2 rms  -38.5 pk  sys  -86.2 rms  -71.2 pk  delay   20.61 ms  coh  nan  drop 0  resets 0  frames 90112
```
This is a direct, clean confirmation: `wait_capture()`'s one-period deadline is the
mechanism behind this section's entire xrun storm, not the USB hardware, cable, port,
IRQ affinity, or anything else ruled out above.

**This is not "fixed," though -- it's a tradeoff Hazel needs to make, not us.** The
diagnostic swap currently live on the Pi is the *original* unbounded spin, which is the
exact thing the 2026-12-05 note was written to replace, because it could hang forever
(`exit 12`) under the condition described there. Reverting outright trades one known bad
behavior (continuous xrun storm under whatever condition triggered it tonight) for the
other (a possible unbounded hang under the condition that motivated the fix in the
first place). The likely real fix is a **longer deadline** (several periods, not one),
keeping the hang protection while giving enough slack that normal timing jitter -- and
possibly the IRQ/scheduling pressure from `isolcpus=3` in section 6 -- doesn't get
misclassified as a hang. Not done tonight: picking the right margin needs Hazel's
judgment, and isn't a diagnostic `#define` swap like section 5's buffer test was.

**Not committed.** The diagnostic swap is live on the Pi's installed binary only, not in
the repo -- `src/audio/main.c`'s source still has both versions, clearly marked, exactly
like the comment it's built on top of already was. The repo's working tree at time of
writing has the diagnostic swap applied (not committed) so Hazel can see and run it
directly; whether to keep testing with it like this or revert the Pi's installed binary
is her call.

### What's left, not yet tested
- A genuinely different USB cable -- only one cable on hand tonight that can power the
  UMC202HD, so this specific variable couldn't be isolated from the rest. Moot now that
  the real cause is identified, but noted for completeness.
- Whether the UMC202HD's own gain knob being adjusted live (around the same window this
  broke, per the user's own account earlier in troubleshooting) is coincidence or
  related -- not established either way; noted only as a timing correlation, not a
  claimed cause. Plausible alternate explanation now: random timing jitter crossing the
  0.5 ms margin by chance at that point, unrelated to the gain knob at all.
- The right deadline value/approach for `wait_capture()` (and whether `wait_playback()`,
  same one-period deadline, has the same problem under load -- not tested separately
  tonight since the storm already fully explained `wait_capture()`'s role alone).

## 8. New finding (2026-12-09, later session): RCU stall recurred at t=28s with
## isolcpus=3 PRESENT, during AUDIOD_STALL_PERIODS hardware test -- unresolved,
## flagged for Hazel, NOT fixed

Testing `f94026d` (`AUDIOD_STALL_PERIODS=8`, section 7's candidate fix) on hardware for
the first time. Real crash observed (Pi hung, auto-rebooted, recrashed -- user had to
unplug the UMC202HD to break the loop). Journal persistence (now fixed, see
`os/VERIFY.md`) made this fully retrievable for the first time.

**Confirmed via `/proc/cmdline` at the time of the stall:**
```
... isolcpus=3 nohz_full=3 rcu_nocbs=3
```
`isolcpus=3` was present and active -- not the missing-isolation scenario from trial 1.

**Confirmed via `journalctl -b 0 -o short-monotonic`:**
```
[   28.652021] audioPiCS370 kernel: rcu: INFO: rcu_preempt self-detected stall on CPU
[   28.652184] audioPiCS370 kernel: CPU: 3 UID: 985 PID: 852 Comm: audiod ...
[   35.649871] audioPiCS370 audiod[759]: audiod: heartbeat uptime=30s ... xruns=0 ...
```
Stall hit at **t=28s**, far faster than trial 1 (no isolation at all, t=209s) and trial 3
(isolation present, 49+ min clean, section 6). The `xruns=0` heartbeat at t=35s suggests
the thing this commit targets (the section 7 xrun storm) is not obviously broken by
itself -- the regression looks like it's in the section 6 RCU-stall mechanism instead.

**Hypothesis only, not confirmed, not acted on -- Hazel's call:** `AUDIOD_STALL_PERIODS=8`
widens `wait_capture()`/`wait_playback()`'s busy-spin window from 1 period (~0.5ms) to 8
periods (~4ms) at `period 48 @ 96000 Hz`. That's up to 8x longer the RT thread can
continuously peg CPU 3 per call before timing out. Plausible that this eats into the
margin `isolcpus=3` was relying on to let `rcuc/3` run, reintroducing section 6's
starvation as a side effect of fixing section 7's storm. **Not verified against any
alternative explanation** (e.g. this run's specific load/timing, something separate) --
flagging the correlation and the specific numbers, not claiming the mechanism.

**Boots -9 through -2 (the actual crash-reboot-crash loop, ~13:15-13:25 MST) not yet
pulled in full** -- only the live t=28s stall (boot 0) and the register check were
captured before this session had to stop for a deadline. `power_reset` /
`usb_over_current_detected` register check also not yet completed (command given,
output not yet collected).

**Current hardware state, left safe:** UMC202HD physically unplugged, `audiod.service`
`inactive (dead)` (dependency failure on the missing device -- not crash-looping).
Safe to leave as-is.

### Status: NOT resolved, NOT reverted either -- `f94026d` is still the live code and
### still on `origin/main`. Next session needs: pull boots -9..-2 in full, the register
### check, and Hazel's judgment call on whether to revert the widening, try a smaller
### multiplier, or address the RCU-starvation mechanism directly instead of via the
### deadline value at all.

### Status: root cause found, fix is Hazel's call to make
Separate from, and only found while chasing, the RCU-stall work in section 6. Also worth
flagging: `tools/storelog_dump.py` was very useful for this and is not currently in
`make deploy`'s file set (only hand-copied to `~/storelog_dump.py` on the Pi) -- might be
worth adding, Hazel's call since it's in `tools/`.


---

<!-- ===== Part 6: verbatim copy of discrepancies/OvernightSession-2026-12-09.md (d2a58c9) ===== -->

# ARCHIVE.md/OvernightSession-2026-12-09.md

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


---

<!-- ===== Part 7: verbatim copy of discrepancies/ShortPlan.md (d2a58c9) ===== -->

# ARCHIVE.md/ShortPlan.md

# M3 Checkpoint: next steps

**Checkpoint:** (1) both sensors → real pipeline → real storage; (2) ≥1 menu mechanism.
Transcripts deferred to final submission. Finished items and their evidence live in
[resolved_issues.md](resolved_issues.md) ("Pi bring-up, 2026-12-03").

## Status (2026-12-06; Hazel/Aaron sections updated 2026-12-10)
- **Confirmed on the Pi:**
  - native build and tests;
  - audiod, analyzerd and ctld under systemd as `dspunit`, through the udev/`BindsTo=`
    chain;
  - RT thread on PSR 3, FIFO 80;
  - both sensors respond independently;
  - the storage log survives a torn tail and a power pull;
  - phantom power on, with input 1 isolated.
- **Lab box (working tree, 2026-12-06):**
  - `make`, `make test` and `make asan` pass (26 test binaries);
  - the ui tests pass (31);
  - ui ran end to end against a real ctld.
- **Not yet shown:** the closed EQ loop on the Pi; ui on the Pi.

## Aaron

### Blocks the checkpoint
- **Demo evidence under systemd.** Do a sustained audiod run, then send:
  - `storelog_dump.py --follow`;
  - STATUS lines showing EQ convergence with ctld publishing;
  - after convergence, `systemctl restart analyzerd`: the journal should show
    "EQ gains restored".
- **Hardware run of the audiod RT-loop fix (2026-12-10, Hazel).** It addresses your
  BringUpNeeds.md §7/§8 xrun storm and the RCU stall on CPU 3 (resolved_issues.md, "audiod
  xrun storm and RCU stall").
  - The steady-state deadline stays at 8 periods; the first wait after a lock gets 50 ms.
  - The RT loop now sleeps for about 300 µs of every period so `rcuc/3` can run.
  - Pull, `make deploy`, install audiod, restart. With a live signal for ≥30 min, send:
    - `journalctl -k -b 0 | grep rcu_preempt` (should be empty);
    - audiod heartbeat lines (`xruns=` should stay flat after startup);
    - `ps -eLo pid,tid,psr,rtprio,cls,comm | grep audiod` (`3 80 FF`).
  - If xruns rise, send them: `PACE_WAKE_NS` (100 µs, src/common/pace.h) is a proposed
    wake-latency allowance, not a measured one.
- **`coh: nan`: closed** with your §7 records (resolved_issues.md). Nothing more needed.
- **RT kernel + isolation.** The hang/stall half is covered by BringUpNeeds.md §6-8 and
  the fix above. Keep `isolcpus=3`. Dropping the dead `nohz_full=3 rcu_nocbs=3` is your
  call.
- **Intermittent full power loss (OvernightSession-2026-12-09.md item 7).** Still
  unexplained. `power_reset`/`usb_over_current_detected` read all zeros, and boots -9..-2
  from §8 haven't been pulled yet. Recheck after the fix above: some of the earlier
  "power-offs" may have been the RCU-stall reboot loop.

### Open
- **F11.** plan.md F11 asks for audiod to switch from `Wants=` to
  `Requires=rt-tune.service`, now that rt-tune.sh fails only on real tuning failures. That
  blocker is cleared. `audiod.service` still has `Wants=`. Switch it, or say in plan.md
  why not.
- **ctld.sock access (RESOLVED 2026-12-06).** `ctld.sock` is now 0660, `dspunit`-owned
  (`src/ctl/sock.c`); `RuntimeDirectory` is 0750 (`systemd/ctld.service`). ui runs as a
  new `dspui` user, added as a supplementary member of the `dspunit` group
  (`os/sysusers.d/dspunit.conf`), rather than as `dspunit` itself. `CtldOutline.md` §7
  has the writeup. `systemd/ui.service` (still to be created, ui-wiring task) should set
  `User=dspui`.
- **Bypass in METERS.** Unblocked: add `st->bypass` to `ctld_proto_fmt_meters` (the
  status block is now 88 B). Then on the Pi: `SET_BYPASS 1` should make analyzerd's
  STATUS show `EQ frozen (bypass)` and stop the publish count; `SET_BYPASS 0` should
  resume the solver after its ~5.5 s warm-up. Restart all three daemons together after
  the deploy: an old reader rejects the 88 B block.
- **`make soakcheck` target.** The current stub can't work: `tools/soakcheck.py` must run on
  the Pi, as root, against the installed units. Proposed:
  - Usage: `make soakcheck PI=pi@<host> [SOAK_S=3600] [SOAK_ARGS=...]`. Drop the `all`
    dependency and `--bin-dir`, which is now ignored.
  - Copy the tool: `ssh $(PI) mkdir -p ~/dspunit-deploy/tools ~/dspunit-deploy/soak`, then
    rsync `tools/soakcheck.py` into `tools/`.
  - Run: `ssh -t $(PI) "sudo systemd-run --unit=dspunit-soakcheck --collect --wait
    /usr/bin/python3 -u ~/dspunit-deploy/tools/soakcheck.py --duration $(SOAK_S)
    $(SOAK_ARGS) --out ~/dspunit-deploy/soak/<stamp>"`, then `sudo chown -R` the soak
    directory back to the ssh user.
    - A transient unit, so a dropped ssh session doesn't end a 48 h run (`SOAK_S=172800`).
    - `systemd-run --wait` passes soakcheck's exit status back.
  - Then rsync `soak/<stamp>` into `build/soak/`, print the `== verdicts` block of
    `report.txt`, and fail if it has any `FAIL` line.
  - `make soakfetch PI=... SOAK=<stamp>`: only the fetch and the verdicts, for after a
    dropped session.
  - CLAUDE.md's Commands line then needs `PI=`.
  - (2026-12-10) soakcheck now also writes `kernel.log` to the soak directory, and its
    verdicts include `kernel-rcu` and `xruns`. Rsyncing the whole directory already picks
    both up, so the target needs no change for them.
- **`make test`: add the Python suites** (Hazel's, both stdlib `unittest`, no
  hardware):
  - `python3 -m unittest discover -s ui/tests` (31 tests);
  - `python3 -m unittest discover -s tools/tests` (17 tests, new).
- **ctld heartbeat (Hazel edited your file, for logging only).** It was added for the 48 h
  soak log's hourly liveness/RSS/count requirement; ctld's behaviour is otherwise
  unchanged. `src/ctl/main.c` now logs
  `heartbeat uptime=<s>s rss_kb= fds= requests= published=`, 30 s after start and then
  every 10 min. It uses `procstat_fmt` (src/common/procstat.h). `requests` is a new
  counter in `handle_request`.
- **ctld drops bypass/ceiling on restart.**
  - Seen on the lab box (ui e2e run, 2026-12-06):
    - `SET_BYPASS 1` gave OK, and GET_PRESET showed `bypass 1`;
    - after `kill` and a ctld restart, it showed `default` with `bypass 0`.
  - Cause: `ctld_state_init` seeds "default" every start, and nothing is persisted
    (ctldstate.h; CtldOutline.md §6 is still a candidate).
  - Effect: a ctld crash under `Restart=on-failure` republishes `bypass 0`, so:
    - audiod leaves bypass;
    - analyzerd's solver resumes;
    - a user's ceiling is lost.
  - The daemons disagree: analyzerd restores its EQ gains after a restart ("EQ gains
    restored"); ctld doesn't keep its params.
  - Decide: persist ctld's current bypass/ceiling (as storelog/eqstore do), or state
    reset-to-default as intended in CtldOutline.md §6.
- **ui wiring (Hazel's ui/ is in).**
  - `os/nftables.conf`: `UI_PORT = 8080` (ui's default, `--port`).
  - `systemd/ui.service`:
    - `Type=notify`, `WatchdogSec=10`;
    - `After=`/`Wants=ctld.service`, `Restart=on-failure`, `RestartPreventExitStatus=2 3`;
    - `User=dspui` (ctld.sock decision, resolved above);
    - `ExecStart=/usr/bin/python3 -u <install>/ui/server.py`.

    ui sends READY=1, WATCHDOG=1 every 5 s, and the heartbeat line at 30 s, then every
    10 min. Exit codes: 0 stop, 1 internal, 2 args/page, 3 can't listen.
  - `make deploy`: rsync `ui/` (with `ui/static/`).
  - Optional: `make test` runs `python3 -m unittest discover -s ui/tests`.
- **Your docs, now stale:**
  - These still say `UI_PORT` is undecided; it's 8080:
    - OsOutline.md (the `LAN_SUBNET`/`UI_PORT` item, and the dependency note near the
      end);
    - os/VERIFY.md (the `UI_PORT` placeholder note);
    - setupGuide.md step 6.
  - CtldOutline.md §7 says ctld's socket I/O "is not yet written". It is (`sock.c`,
    `main.c`).
  - CtldOutline.md §3/§4 list "dynamics" params. Comp/gate is cut; the param block is
    bypass + ceiling.
- **C17.** Re-measure input 2's gain with the AT2020.
- **issues.md items:**
  - C13 unplug check (exit 10, then the restart is dropped);
  - H2 loopback latency;
  - F12 aarch64 sysroot (soft).
- **Before the final demo:** Hazel's Pi access (password auth now; key-only isn't
  deployed).
- **`make deploy`: ship `tools/storelog_dump.py`** (your BringUpNeeds §8 question). Yes,
  please; it's how the storm was found.
- **Your docs, also stale (2026-12-10):**
  - rework.md's B entry says blocking "buys nothing" on core 3. `rcuc/3` makes that
    wrong; see plan.md C1's 2026-12-10 amendment.
  - left-to-do.md lists `miccurve.c` as a stub. It was filled in at 73c7082.
  - left-to-do-plan.md step 4 gives ui wiring to Hazel. `systemd/`, `os/` and the
    Makefile are yours (CLAUDE.md), so it's the "ui wiring" item above.
- **Nits:**
  - commented-out line at the end of `sock_server_reply`;
  - `.vscode/c_cpp_properties.json` has WSL-only paths.

## Hazel

### Done 2026-12-10 (resolved_issues.md)
- audiod RT-loop fix for the BringUpNeeds §7/§8 storm and RCU stall. Lab box green; the
  Pi run is Aaron's.
- `coh: nan`: closed as designed.
- `images/dsp-architecture.svg` updated for the per-period sleep and the ignored
  `nohz_full`/`rcu_nocbs`; PNG re-exported (issues.md §7).

### Next (no hardware)
- **M5:** `REFLECTION.md` (own); `DESIGN.md` (joint, from ProposedStructure.md);
  `EVALUATION.md` (joint, after the soak).

### Blocked on Aaron
- **ui on the Pi** (ctld.sock decision resolved; `ui.service` itself still to be wired):
  `sudo -u dspui python3 -u ui/server.py`, over `ssh -L 8080:localhost:8080`. Bypass
  there should give `EQ frozen (bypass)`.
- **soakcheck on the Pi** (`make soakcheck` target).

## Notes
- **Card:** `hw:CARD=U192k`.
- **Hand-started daemons:** run them in `tmux`.
- **Storelog power tests:** they need real disk. `/tmp` on the Pi is tmpfs.
- **After root or lab-box runs:** `rm /dev/shm/dspunit-*`, or a `dspunit` audiod exits
  21.
- **Bring-up test of H(f):** split the desk feed to a powered speaker. The delay then
  leaves out audiod's latency, and the EQ loop can't close.
- **Design reference and known limits:** ProposedStructure.md §4 and plan.md.

---

<!-- ===== Part 8: verbatim copy of rework.md (d2a58c9) ===== -->

# ARCHIVE.md/rework.md

# Rework notes: Behringer UMC202HD vs. assignment requirements

## 1. Does the project have at least two of mechanisms A-F, given the UMC202HD?

**Yes, comfortably.**

**Mechanism count:** images/dsp-architecture.svg tags B, C, E, F (4 of 6, A and D dropped — see D below). images/Schematic.svg carries no mechanism tags — it's the hardware/wiring diagram, not the software one. None of the four mechanisms depend on which specific USB interface is plugged in — they're all Pi-side software:

- **B** (interrupt vs. polling) — audiod polls the ALSA hw pointer each period instead of blocking in `poll()`/`snd_pcm_wait()`. Core 3 is isolated for audiod alone, so blocking buys nothing (there's no other work to hand the freed CPU to), while polling skips the scheduler wakeup round-trip. On arm64 the hw-pointer check is a real `SNDRV_PCM_IOCTL_SYNC_PTR` ioctl, not an mmap-only read -- confirmed on hardware (issues.md F1); time-gating (plan.md F1) keeps it to a few calls per period rather than continuous. The xHCI completion IRQ runs on cores 0-1, not core 3 (plan.md C6 -- co-locating it would cost core 3 cycles for no benefit, since audiod never waits on it); it still fires on every USB completion, it just updates the hw pointer the spin loop reads. Solid.
- **C** (SCHED_FIFO RT path) — audiod on core 3. Solid.
- **E** (multi-process + supervisor) — audiod/analyzerd/ctld/systemd. Solid.
- **F** (writer-never-blocks SPSC ring, sequence-counted). The no-drop guarantee is on the audio path: audiod never waits on or drops anything. The ring itself isn't lossless — if analyzerd falls behind, it drops frames and counts them. Solid as a mechanism, just not "no-drop."
- **D** (storage layer with crash-consistency) — weaker than it looks: the "ring buffer" claimed for D is the *same* `/dev/shm` SPSC ring claimed for F, and D's rubric specifically wants "recovery after a mid-write power cut." `/dev/shm` is tmpfs — it's wiped on power loss, so there's no actual crash-consistency story here, just a restart-survival story (which is really just part of E). Treat D as unclaimed until something genuinely persists across a power cycle (even a tiny append-only log of session params/presets would do it). **Update 2026-12-01:** claimed by the on-disk storage log, `src/common/storelog.{h,c}` (plan.md "Mechanism D").

So even throwing out D as currently written, the project is still at B+C+E+F = 4, well past the "at least two" bar.

**The UMC202HD matches Components.md and images/Schematic.svg cleanly.** Those docs assume two combo XLR/TRS inputs and balanced outputs to the PA, and the UMC202HD delivers both:
- **Two** combo XLR/TRS inputs, each with a MIDAS preamp, gain, line/instrument selector, pad, and shared +48V phantom — matches "input 1 = line (desk monitor), input 2 = mic preamp" exactly.
- **Balanced 1/4" TRS outputs** (not XLR, but TRS carries the same balanced hot/cold/ground signal XLR does — a TRS→XLR adapter cable is a connector swap, not a noise-rejection compromise).
- **Sample rate up to 192 kHz**, comfortably covering the 96 kHz target already in images/dsp-architecture.svg. The *target rate* doesn't change, but the rate cascade feeding it does: the old I2S clock tree (24.576 MHz osc → 6.144 MHz BCK/LRCK → RP1 I2S DIN/DOUT) is gone. The chain is now UMC202HD internal clock (fixed, not Pi-configurable) → USB isochronous IN/OUT at 96 kHz → RP1 xHCI host → ALSA mmap buffer, 48-frame periods = 96000/48 = 2000 periods/s (target, decided in plan.md C2 — 48 frames divides evenly into the 12-frame USB microframe at 96 kHz, unlike the earlier 64-frame figure; 96 frames is the fallback if `snd-usb-audio`'s minimum period (`snd_pcm_hw_params_get_period_size_min`) rejects 48 — confirmed accepted on hardware, issues.md H1).

The one real risk carried into Components.md/the SVGs/ProposedStructure.md §1: a known Linux `snd-usb-audio` quirk on the UMC-series (a one-time "clock source N is not valid" dmesg line at probe, tied to implicit-feedback-mode support). It's fixed upstream for kernels around 5.19+. **CONFIRMED closed on real hardware (2026-10-29), not just inferred from kernel version:** forced a fresh USB probe (unplug/replug while watching `dmesg`) on `linux-image-rpi-v8-rt` 6.18.50+rpt-rpi-v8-rt -- the message never appears.

Sources: [B&H UMC202HD](https://www.bhphotovideo.com/c/product/1113600-REG/behringer_umc202hd_audiophile_2x2_24_bit_192_khz.html), [Crutchfield UMC202HD](https://www.crutchfield.com/S-NgTKKWGI3wW/p_937UMC202/Behringer-U-Phoria-UMC202HD.html), [ALSA UMC 204/404 HD workaround commit](https://android-kvm.googlesource.com/linux/+/ae8b1631561a3634cc09d0c62bbdd938eade05ec), [kernel bugzilla 215934](https://bugzilla.kernel.org/show_bug.cgi?id=215934)

## 2. Does the project meet the "two sensors that cooperate" requirement?

**Yes.**

The two sensors are physically distinct (mixing-desk line-out vs. a dynamic mic, no phantom power — different transducers, different physical cables, different signal chains). It's a dynamic mic by design, not a flat measurement mic: no phantom power to route (Components.md), and ProposedStructure.md §7.1 already compensates for its non-flat response (presence peak, low-frequency rolloff) with an inverse mic-response curve, a trusted correction band (100 Hz-8 kHz), and a coherence gate, and they don't just coexist: analyzerd's single output (the EQ coefficient set) is a function of *both* signals together — GCC-PHAT cross-correlation between them to estimate acoustic delay, then `H(f) = System/Source` to derive the correction. That's the "feeding a single shared pipeline whose behavior depends on both" branch of the rubric, explicitly. Two independent demos stapled together would be e.g. "mic meter on one screen, desk level on another" with no shared computation — that's not what this is; the whole output is a ratio/comparison of the two signals when both are present. Without the mic, audiod's output path is unaffected and only analyzerd freezes on its last-good coefficients (ProposedStructure.md §4's freeze gate), since it has nothing to correlate the Source signal against.

**One honest caveat:** the assignment's "systems content hides" sentence is about sensors wanting different sample rates/interfaces/latency budgets that have to be reconciled. In this design, Source and System are literally two channels of *one* stereo ADC inside the UMC202HD, so they share sample rate, interface, and clock domain by construction — there's no clock-domain reconciliation problem to solve, which is the specific flavor of difficulty that sentence is pointing at.

That's not fatal — the requirement is "cooperate," not "cooperate across mismatched clocks" — and there is still real reconciliation work: the mic needs ~50-60 dB more gain than the desk line-out (handled by the UMC202HD's MIDAS preamp on input 2), the two signals differ by 10-100 ms of acoustic propagation that analyzerd has to estimate and compensate, and they have different noise/coherence characteristics that drive the trust-gating logic. So the systems content is there, it just shows up as *temporal and level* reconciliation rather than *clock* reconciliation. If a grader applies the paragraph literally this is fine; if preempting the "didn't you just avoid the hard part by picking one 2-channel box" question is wanted, that's the one-sentence answer to have ready.


---

<!-- ===== Part 9: verbatim copy of Terminology.md (d2a58c9) ===== -->

# ARCHIVE.md/Terminology.md

Daemons (the trailing d)
A daemon is a long-running background process that systemd starts, watches and restarts. The d suffix is the Unix naming habit, as in sshd.

audiod: the real-time audio loop. It reads the ADC, applies EQ and dynamics, writes to the DAC, and feeds raw samples to the analyzer.
analyzerd: the graded part. It estimates delay, computes the transfer function and solves for the EQ.
ctld: the control daemon, not "controller". It is the control plane on a Unix socket, handling presets, limits, bypass and meters. Always a separate C17 daemon from the UI -- the UI is Python and never maps shm, and ctld is the sole producer of the shm param block.
ui: the LAN web interface (`ui/server.py`), Python and ungraded. It asks ctld for meters 20 times a second and pushes them to the browser over a WebSocket, a long-lived connection the server can send on at any time. It decides audiod is down when the METERS heartbeat stops moving (`ui/liveness.py`).
src/common/
shm ring: a ring buffer in shared memory (/dev/shm), meaning a fixed-size circular queue that two processes map at the same time. Your design specifies a lock-free SPSC ring (single-producer, single-consumer): audiod writes and analyzerd reads.
seqlock: a sequence lock. The writer bumps a counter before and after each update. A reader retries if the counter was odd or changed while it was reading. Writers never wait, but readers may have to retry. It protects the audiod → ctld meter/status block (`src/common/seqlock.h`, resolved_issues.md C10). Coefficients and params go through triple buffers, not a seqlock.
sd_notify wrapper: sd_notify() is how a daemon tells systemd "I'm ready" (READY=1) and "I'm still alive" (WATCHDOG=1). This is the "heartbeat within 60s" from CLAUDE.md. "Wrapper" means your own small function around it, so that every caller gets the error handling the rules require.
analysis/
delay est.: estimating how far the System signal lags behind Source, using cross-correlation or GCC-PHAT. In your design, Source is the clean input and System is what a measurement mic picks up from the room.
transfer fn: the transfer function H(f) = System / Source per frequency. It describes how the speakers and room change the sound. It is computed as Sxy/Sxx (the cross spectrum over the Source power, averaged over time), not as a raw ratio, so mic-side noise averages out. It is reported per EQ band (analysis/xfer.h).
EQ solver: turns H(f) into bounded correction filters.
tests/
biquads: second-order IIR filters, the standard building block for a parametric EQ. The name comes from the bi-quadratic transfer function.
os/
cmdline.txt / config.txt fragments: the Pi's boot files. cmdline.txt holds kernel arguments, such as isolcpus=3 to reserve core 3. config.txt holds firmware settings like dtoverlay=. "Fragments" means you add lines to the stock files rather than replacing them.
nftables.conf: firewall rules. This is how you enforce "LAN only, no outbound".
sshd_config.d/: drop-in files that harden SSH without editing the main config.
rt-tune.sh: the real-time tuning script. It sets IRQ affinity, the CPU governor and similar settings.
merge-boot-config.sh: applies the cmdline.txt/config.txt fragments above into the live /boot/firmware/ files on the Pi, idempotently (safe to re-run, won't duplicate entries). `make deploy` only copies files to the Pi -- this script is the manual step that actually changes the Pi's boot config.
kernel/ (fallback build notes only): no kernel source lives here. These are just notes on building a PREEMPT_RT kernel yourself in case the packaged one doesn't work. PREEMPT_RT is the Linux build option that makes the kernel preemptible enough for hard real-time scheduling.
systemd/
unit files: systemd's service definitions (.service).
oneshot: a unit type that runs once and exits instead of staying resident. rt-tune runs before audiod starts, then exits.
Makefile targets
asan: a build with AddressSanitizer, which catches memory errors at runtime.
memcheck: running under Valgrind's leak and invalid-access checker.
soakcheck: a one-hour version of the 48-hour "soak" endurance run. Soaking means running continuously to catch leaks, drift and fd exhaustion.
deploy: cross-builds, then copies binaries plus os/ and systemd/ to the Pi.
Things to clean up: none. The seqlock was the last unclear term and is now settled (resolved_issues.md C10). Everything else is standard terminology.

---

# Evidence after 2026-12-10

## 2026-12-11, `audioPiCS370` -- final hardware session before submission

- **RT-loop fix (2026-12-10, widened `AUDIOD_STALL_PERIODS`) confirmed on hardware,
  twice:** zero `rcu_preempt` stalls across a 1h+ continuous run, and again after a full
  `stop`/`enable --now` cycle of all five units with the UMC still plugged in. Both runs:
  `xruns=0` from the first heartbeat, RT thread `3 80 FF`. See EVALUATION §4/§6.
- **The 2026-12-09 "intermittent power loss" is very likely the same RCU-stall/watchdog
  mechanism, not a power or brownout issue, and is now very likely also fixed.** All 8
  boots (-9..-2) from that crash loop: 6 of 8 share an identical "heartbeat at uptime=30s,
  then total silence" fingerprint, and one of those 6 directly caught `rcu: INFO:
  rcu_preempt self-detected stall on CPU` right before the silence. Consistent with the
  stall starving systemd's own watchdog ping, so `bcm2835-wdt` (1-minute timeout)
  force-resets with no graceful shutdown -- indistinguishable from a power loss from the
  outside (`power_reset`/`usb_over_current_detected` clean every time) but isn't one. See
  EVALUATION §6.
- **`ui.service` installed, enabled and live:** `curl localhost:8080` returns 200; closes
  DESIGN §4's gap.
- **`bypass` added as `METERS`' 10th field (`ctldproto.c`), confirmed live** via a raw
  `GET_METERS` call.
- **`make soakcheck`/`make soakfetch` confirmed working end to end:** a 20-minute run
  (fault `kill` on audiod at t=400s) came back all `PASS` -- startup, heartbeats,
  fault-detect/degrade/recover, orderly-end, zero xrun growth, zero kernel RCU stalls.
  An earlier 5-minute dry run surfaced one expected `FAIL` (`fault-recover`, because
  analyzerd/ctld's 10-minute heartbeat cadence can't produce a second heartbeat in a
  5-minute window) -- explained, not a defect; resolved by using a longer duration.
- **C13 (unplug) confirmed:** `audiod` exits 10 on device loss; `BindsTo=
  dev-umc202hd.device` held the unit inactive for the full 26s the UMC stayed
  unplugged (no restart attempt logged); it started clean once replugged, with no
  `StartLimitBurst` message. See EVALUATION §4.
- **Heartbeat `rss_kb=`/`fds=` captured for all four units** (audiod/analyzerd/ctld from
  the soak run above; ui from its own hourly heartbeat over ~1h uptime). No fd growth in
  any of them. See EVALUATION §2.
- **ctld bypass/ceiling persistence (new `src/ctl/ctldstore.c`/`.h`) is code complete**:
  `make test`/`make asan` pass (new `tests/test_ctldstore.c`). Not confirmed on hardware
  before submission.
- **Demo evidence under systemd: partially confirmed.** `ctld` publishing is live and
  climbing (`systemctl status ctld`). EQ convergence and the "EQ gains restored" restart
  line remain blocked on "Both" item 1 (mic placement/gain) -- `storelog_dump.py
  --follow` showed `coh: nan` throughout, consistent with analyzerd's own "too few
  coherent bands".
- **Not done before submission, out of time:** C17 (input 1's gain, and re-measuring
  input 2), H2 (DAC->ADC loopback latency), nftables/key-only SSH, the full 48h soak, and
  the mic placement/gain fix for the EQ loop. See DESIGN §14 and EVALUATION §6.
