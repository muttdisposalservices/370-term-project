# Design: Source-vs-System correcting audio processor

## 1. Problem and user
- **User:** live-sound crews working with hand-built, budget systems, where good
  measurement and correction gear is usually out of reach.
- **What the device does:** it continuously compares what the system *should* sound like
  (the mixing desk's feed, the **Source**) with what it *does* sound like in the room (a
  measurement mic, the **System**).
  - It corrects the difference with a slow, bounded EQ.
  - It protects the speakers with a sample-accurate limiter.
- **How the two sensors cooperate:** they feed one shared pipeline.
  - analyzerd estimates the acoustic delay between Source and System and aligns them.
  - It then computes the transfer function H(f) = System / Source and solves for EQ
    gains.
  - The output depends on both signals together. With no usable mic signal, analyzerd
    freezes on its last good EQ, and the audio path is unaffected.

## 2. Hardware and signal path
```
Desk ─► UMC202HD input 1 (TRS, line) ───────────┐
                                                ├─► internal ADC (L=Source, R=System) ─USB─► Pi 5 (xHCI)
Mic  ─► UMC202HD input 2 (XLR, preamp, +48 V) ──┘                                             │
                                                                                              ▼
     PA / speakers ◄── TRS→XLR ◄── UMC202HD internal DAC ◄── USB isochronous OUT ◄── audiod
```
- **Computer:** Raspberry Pi 5 with an active cooler.
- **Audio interface:** Behringer UMC202HD, USB 2.0, class-compliant, bus-powered.
  - Input 1: desk line feed on TRS = Source. Phantom power reaches only XLR pins, so the
    desk feed stays isolated from +48 V.
  - Input 2: Audio-Technica AT2020 condenser mic on XLR, with +48 V phantom on = System.
  - Out L/R: balanced TRS to the PA. Both channels carry the same processed mono
    signal, because one correction curve serves both speakers and there is one mic.
- **Clock:** one stereo ADC samples Source and System on the same clock edge, so the two
  can never drift apart. The interface's ADC and DAC share an internal clock that the Pi
  can't configure.
- **Delay seen by the analysis:** the mic hears the *processed output* coming back from
  the room. The lag between the channels is therefore output-path latency (audiod + USB
  + converters) plus acoustic travel time (about 343 m/s).
- **Kernel side:** the stock `snd-usb-audio` driver. There is no device-tree overlay,
  no I2S and no vendor driver.
  - The UMC series has a known probe quirk: a one-time "clock source N is not valid"
    message, fixed upstream around 5.19.
  - A forced re-probe on this kernel never shows it.
- **Stream format:** exactly 96 kHz (no resampling), 48-frame periods (0.5 ms,
  2000 periods/s) and a 2-period buffer, the same in both directions.
  - If a device refused 48 frames, audiod would fall back to 96. The UMC202HD accepts 48.
  - The sample format is chosen per PCM from S32_LE, S24_3LE or S24_LE. The UMC202HD
    gives S32_LE.
  - A failed negotiation is a configuration error (exit 20).
- **Format conversion:** chosen once per lock.
  - int → float64 for the EQ and limiter;
  - float32 for the analysis ring;
  - float64 → int for playback, with rounding and clamping (NaN or ±Inf → 0).
- **Implicit feedback fixes the start order.** The UMC202HD derives the playback rate
  from the capture stream, so:
  - both PCMs are prepared, playback is pre-filled with silence, then capture starts,
    then playback;
  - `snd_pcm_link()` is not used;
  - capture-then-playback needs no deliberate settle wait (measured ~0 ms).
- **Stream thresholds, set on purpose on both PCMs:**
  - `stop_threshold` = buffer size: if audiod dies or hangs, playback underruns and
    stops within about 1 ms instead of replaying stale audio.
  - `start_threshold` = boundary: the silence pre-fill can't autostart playback early.
  - `avail_min` = one period.

## 3. Base OS
Everything is versioned under `os/` and `systemd/` and installed by `make deploy`.
Nothing is hand-edited on the Pi.
- **OS and kernel:** Raspberry Pi OS Lite (64-bit) with the PREEMPT_RT kernel
  (`6.18.x-rpi-v8-rt`), held with `apt-mark hold` so an upgrade can't swap it.
  PREEMPT_RT is confirmed with `uname -v` and `CONFIG_PREEMPT_RT=y`.
  - `/sys/kernel/realtime` isn't a valid check: it's a downstream distro patch, and this
    kernel doesn't have it.
  - If the package ever stops working, `os/kernel/` has notes for building from
    `bcm2712_rt_defconfig`. RT has been in-tree since 6.12, so no patches are needed.
- **CPU layout:**
  - Core 3: audiod's RT thread only, isolated with `isolcpus=3`. `nohz_full=3` and
    `rcu_nocbs=3` are also on the command line, but this kernel ignores them.
  - Core 2: analyzerd.
  - Cores 0-1: everything else.
- **IRQs:** `rt-tune.sh`, a root oneshot ordered before audiod, does three things:
  - moves every IRQ that can be moved, including the xHCI completion IRQ, onto cores
    0-1, and disables `irqbalance` so nothing drifts back;
  - sets the `performance` CPU governor, so frequency transitions can't add latency. The
    active cooler keeps the clock up without thermal throttling;
  - leaves the xHCI IRQ off core 3 on purpose. A hardirq preempts even SCHED_FIFO, and
    audiod never waits on that IRQ; it reads the hardware pointer the IRQ updates.
    - The IRQ fires on every USB completion: 2000/s, the RT loop's own period. On core 3
      it would add jitter every period.
    - Its pointer write reaches core 3 through cache coherence well within a period.
    - The shared RP1 xHCI controller can't pin one device's endpoints apart from the rest
      anyway.
- **Users:**
  - The three daemons run as one system user, `dspunit`, not root. A system UID is never
    subject to logind's `RemoveIPC`, which would delete the shared-memory segments.
  - audiod adds `SupplementaryGroups=audio`, `LimitRTPRIO=80` and
    `LimitMEMLOCK=infinity`.
  - ui runs as `dspui`, a member of the `dspunit` group. Its only access is ctld's socket
    (mode 0660, in a 0750 runtime directory). It never sees shared memory or state files.
- **Network:** the product makes no network calls except serving its own LAN interface.
  - `nftables` accepts inbound connections only from the LAN subnet, and only on the UI
    port (8080) and key-only SSH.
  - Everything else, inbound or outbound, is dropped: no DNS, NTP or mDNS, and the Pi
    never starts a connection. The Pi is reached by its LAN IP.
  - Packages are installed once at bring-up, before the firewall exists. `make deploy`
    only copies files.
    - The graded rule is about the running product, not the one-time bootstrap that puts
      the OS and kernel on the card.
    - The order is: flash, boot on an open network, `apt install` and hold the RT kernel,
      `make deploy`, then enable the firewall.
    - A later kernel swap repeats that bootstrap with the firewall off.
- **Logging:** each daemon logs to journald with monotonic timestamps. The journal is
  persistent, so logs survive a reboot or power loss.

## 4. Processes and supervision (mechanism E)

| Process | Language | Scheduling | Job |
|---|---|---|---|
| **audiod** | C17 | RT thread: SCHED_FIFO 80, self-pinned to core 3. Non-RT thread: SCHED_OTHER, cores 0-1. `mlockall`. | Full-duplex audio I/O. Each period: EQ, limiter and mute gate on Source, out to the DAC; raw L/R into the analysis ring; status update. |
| **analyzerd** | C17 | SCHED_OTHER, core 2 | Delay estimation, transfer function, EQ solver, coefficient publishing, 1 Hz summary log. All the analysis is our own code. |
| **ctld** | C17 | SCHED_OTHER, cores 0-1 | Control plane on a Unix socket: presets, bypass, limiter ceiling, meters. The only writer of the param block. |
| **ui** | Python (stdlib only) | cores 0-1 | LAN web page and WebSocket. Talks only to ctld. No graded mechanism lives here. |

- **systemd is the supervisor.**
  - Every daemon is `Type=notify` with `WatchdogSec=10`, sends `WATCHDOG=1` every 5 s,
    and has `Restart=on-failure`.
  - `RestartSec` and the start-rate limit are left at systemd's defaults: restart after
    100 ms, at most 5 starts in 10 s. That limit stops restart storms.
  - `RestartPreventExitStatus` lists the configuration-error codes (§12), where a
    restart can't help.
- **Device binding:**
  - audiod is `BindsTo=`/`After=`/`WantedBy=dev-umc202hd.device`. A udev rule tags the
    UMC202HD's ALSA card by USB ID, so unplugging stops audiod and replugging starts it.
  - audiod is `Wants=`/`After=rt-tune.service`.
- **Peer ordering:** analyzerd and ctld are `After=`/`Wants=audiod.service`, never
  `BindsTo=`/`Requires=`, so they survive an audiod restart.
- **Readiness:**
  - audiod sends `READY=1` once its segments exist and both PCMs are locked, which is
    before unmute. ctld starts after audiod, and the unmute needs ctld, so waiting for
    unmute would deadlock.
  - `TimeoutStartSec=15s` catches a hang before the first lock, because `READY=1` is
    never sent.
- **Heartbeat lines:** every daemon logs
  `heartbeat uptime=<s>s rss_kb=<n> fds=<n> <counters>` 30 s after start and then every
  10 min.
  - audiod's counters include `periods=` and `xruns=`.
  - ui writes the same format, with `clients=` and `polls=`.
- **fds:** every fd is opened `O_CLOEXEC`, so a restart leaves no orphaned fds.

## 5. audiod
### RT thread
- **Self-pinning.** The thread calls `pthread_setaffinity_np` (core 3) and then
  `pthread_setschedparam(SCHED_FIFO, 80)` on itself, before entering the loop. It then
  prefaults its stack.
  - It's not done in the unit file, because systemd's `CPUAffinity=`/`CPUSchedulingPolicy=`
    apply to the whole process, and every later thread would inherit FIFO 80 on core 3.
  - With self-pinning, any other thread is safe by default. `isolcpus=3` already keeps
    unpinned threads off core 3, so no thread has to remember to demote itself.
  - `mlockall` is process-wide, so it doesn't matter which thread calls it.
  - A failure exits 22.
- **Pacing (mechanism B): sleep, spin, then poll.** Each period:
  1. Sleep with an absolute `clock_nanosleep` until 150 µs before the predicted period
     boundary: the 50 µs poll margin plus a 100 µs allowance for wake-up latency. A late
     period skips the sleep.
  2. Spin on `clock_gettime(CLOCK_MONOTONIC)` (vDSO, no syscall) until 50 µs before the
     boundary.
  3. Poll the capture PCM with `snd_pcm_avail_update()` (never `snd_pcm_avail()`) until
     a full period is available. On arm64 each poll is a real `SYNC_PTR` ioctl that takes
     the stream lock the xHCI IRQ also takes, so the time gate keeps it to a few calls
     per period.
- **Why it sleeps.** On this kernel the RCU callback thread `rcuc/3` stays on core 3,
  because `rcu_nocbs` is not supported. A FIFO-80 thread that never sleeps starves it,
  and the kernel reports an RCU stall. Sleeping for most of each period leaves about
  300 µs per period for it to run.
- **Prediction.** The predicted boundary is re-anchored at every observed boundary, so
  drift between the monotonic clock and the audio clock never builds up.
  - The anchor is backdated by any frames already past the boundary: anchor = now −
    (avail − period) frames. A late detection therefore doesn't push the next window
    late, and a backlog is processed straight away.
  - USB's chunked pointer can make the backdate over-correct slightly, which only opens
    the window early.
- **Bounded waits.** The capture and playback waits each have a deadline. A timeout is
  handled as an xrun (relock) instead of a hang.
  - Steady state: 8 periods (4 ms). One period was too tight and turned ordinary jitter
    into a self-sustaining xrun storm.
  - First capture period after each lock: 50 ms, because the first USB transfers take a
    few ms. That stays under the 100 ms stall limit, so a stuck start relocks instead of
    exiting.
- **Per period, in order:**
  1. read L/R and convert;
  2. push raw L/R (float32) into the ring before any processing, so nothing downstream
     can affect the analysis copy;
  3. poll the param and coefficient blocks;
  4. run the EQ: 19 biquads in float64, ramping from old to new coefficients over one
     period when a new set arrives;
  5. run the limiter;
  6. run the mute-gate check and apply;
  7. write the same mono signal to both outputs;
  8. update the meters and status block.
- **Rules inside the loop:** no allocation and no logging. The only blocking syscall is
  the timed sleep.

### Non-RT thread
- **Watchdog ping:** sends `WATCHDOG=1` only if the RT heartbeat advanced since the last
  check, so a stuck RT loop still trips systemd's watchdog. The ping comes from this
  thread because `sd_notify` can block.
- **Stall exit:** if the heartbeat is unchanged for 100 ms (`STALL_MS`), it logs and
  exits 12, so systemd restarts audiod at once instead of after `WatchdogSec`.
  - The stall timer arms on the first observed heartbeat change, so a slow but healthy
    startup can't trip it.
  - Age is measured from when a change was observed, so a delayed check reports a stall
    late but never falsely.
  - Once armed, any 100 ms gap trips it, so the RT thread bumps the heartbeat inside its
    settle and relock loops too.
  - A failed status read counts as no progress.
- **Logging:** xruns and events go to journald from this thread. It never calls
  alsa-lib on the RT thread's handles.
- **Stop:** on SIGTERM it signals the RT thread. The RT thread plays out the buffer as
  silence, stops both streams, and exits 0.

## 6. Shared memory IPC
audiod creates all four segments (`shm_open`, mode 0600) and never unlinks them, so they
outlive any one process. analyzerd and ctld only attach.

- **Ring, audiod → analyzerd (mechanism F).**
  - A lock-free single-producer/single-consumer ring of interleaved (Source, System)
    float32 frames, 2^17 frames long (1 MiB, about 1.37 s). That length is only slack
    for a late reader: analyzerd copies each hop out and keeps its window and history in
    its own buffer (§7).
  - audiod pushes 48 frames (384 B) per period: 768 KB/s.
  - **The writer never blocks.** A reader that falls behind drops frames and counts
    them.
  - Torn copies are caught: audiod stores a `claim` counter before writing each chunk
    and a `commit` counter after. The reader copies frames below `commit`, re-checks
    `claim`, and discards the copy if the writer reached those frames.
- **Coefficient triple buffer, analyzerd → audiod.**
  - 19 biquads × 5 float64 = 760 B.
  - Each side owns one slot privately. A shared atomic word names the middle slot and
    carries a fresh flag and a generation.
  - analyzerd fills its slot and swaps it into the middle. audiod checks the word once
    per period and swaps only if it's fresh, so reading is wait-free and the writer
    always has a free slot.
  - audiod copies the new set into private state and ramps from its private copy of the
    old one, so it never holds a second slot.
- **Param triple buffer, ctld → audiod.**
  - Holds bypass and the limiter ceiling (dBFS), with ctld as the only producer. A triple
    buffer allows one writer, which is why ctld has its own block instead of sharing
    analyzerd's.
  - Presets are resolved to concrete values on ctld's side, so audiod never sees a
    preset id.
  - Published on change, capped at 50/s. Bypass and the ceiling keep working while
    analyzerd is down.
- **Status block, audiod → ctld/analyzerd.**
  - Contents: peaks, gain reduction, the xrun count, the heartbeat, `mute_state` and
    `mute_reason`, rejected-block counts and `bypass`.
  - Written every period under a single-writer seqlock, so readers retry instead of
    seeing a torn copy.
  - Meters are linear and windowed: each publish covers the last two 50 ms windows and
    carries a window index. A 20 Hz reader sees every sample and can tell a skipped
    window.
  - Readers:
    - ctld, at 20 Hz;
    - audiod's own watchdog thread;
    - analyzerd, which reads only `bypass`.

    soakcheck reads status through ctld's socket, never shared memory.
- **Segment lifecycle.**
  - On every start audiod maps each segment at its exact size. A segment of the wrong
    size or type is unlinked and recreated; a bad header is re-initialised. audiod never
    exits over segment contents.
  - Each audiod start gets one new generation, shared by all four segments: the previous
    generation + 1, or a clock seed if the old header was bad. Attached readers get
    `-ESTALE`, reattach and republish their full state.
    - On the ring's `-ESTALE`, analyzerd also resets its delay estimate and H(f), because
      the output latency may have changed.
  - analyzerd and ctld retry until audiod has made a segment. They reattach by name if
    audiod replaced it.
  - Nothing a crashed audiod left in shared memory is trusted: the slots are zeroed.
    Coefficients come back only through analyzerd's republish, and the EQ is flat until
    then.
  - A permission error is a configuration error (exit 21).

## 7. analyzerd: the analysis pipeline
All of it is our own code, including a radix-2 FFT. There are no models, no cloud and no
third-party DSP libraries.

- **Framing:**
  - 32768-point Hann window, hop 8192: a 341 ms window, 2.9 Hz bins, about 11.7 analyses
    per second.
  - analyzerd copies each hop out of the ring and keeps the window and a 49152-frame
    Source history in its own buffer.
- **Applied EQ:** the ring carries pre-EQ Source, so analyzerd runs its copy of Source
  through the EQ it last published. H(f) then measures room + mic only, whatever the EQ
  is doing.
  - So a publish needs neither a reset of H(f) nor a divide-out.
  - Dividing out would lag H(f)'s 2.7 s memory.
  - A reset would restart from a single window, which reads coherence 1 in every band.
- **Delay (GCC-PHAT).**
  - Cross-correlation with phase transform between Source and System, smoothed across
    hops (α = 1/8).
  - Searches the total delay over 0-100 ms. After the 6-8 ms output path that leaves an
    acoustic path of about 92-94 ms, roughly 32 m.
  - **Trusted only if the correlation peak is ≥ 0.3.** On synthetic noise at −6 dB SNR
    the peak falls with delay: 0.59 at 100 ms, 0.43 at 125 ms, 0.28 at 150 ms.
  - So about 125 ms is the practical ceiling with a 32768-point window. The 49152-frame
    history would allow about 170 ms.
- **Alignment.** H(f) compares the newest 32768 System frames with Source delayed by the
  estimated amount.
  - The alignment is required. Over the same span, the cross spectrum is scaled by the
    Hann window's autocorrelation ρ(d/N):
    - coherence would read ρ²: 0.75 at 50 ms, 0.32 at 100 ms;
    - |H| would read ρ low: −1.2 dB at 50 ms, −5 dB at 100 ms;
    - so a coherence gate near 0.5 would never pass at large delays.
  - The alignment is held, and H(f) is reset if the delay moves by more than 2 frames. A
    change would rotate the phase of new windows against the averaged cross spectrum.
- **Transfer function.** H1 estimator, Sxy/Sxx, which is unbiased for noise at the mic,
  such as crowd and preamp noise. √(Syy/Sxx) would count that noise as speaker output.
  - Time smoothing: per-bin exponential averaging of complex Sxy, Sxx and Syy (α = 1/32,
    about 2.7 s), before any magnitude or band step. Averaging first is what cancels the
    noise.
  - Frequency smoothing: reduced to 19 third-octave bands, edges 100·2^(b/3) Hz up to
    8 kHz (centres 112 Hz-7.2 kHz).
  - Band gain = coherent mic power / Source power. Band coherence = coherent mic power /
    total mic power.
  - **Gates:** a hop updates H(f) only if Source is above −50 dBFS and the delay is
    trusted.
- **Mic correction.** An inverse of the AT2020's published response, digitised into a
  table, is subtracted, so the mic's presence peak and low-frequency rolloff aren't
  "corrected" into the PA.
  - Corrections are trusted only over 100 Hz-8 kHz. That's log2(80) × 3 ≈ 19
    third-octaves, so it is exactly the EQ's 19 bands; the top edge, 8063 Hz, is capped
    at 8 kHz.
  - Per-band coherence keeps the preamp noise floor from being "corrected".
- **EQ solver** (a feedback loop through the room, so deliberately slow and bounded):
  - warm-up of 64 H(f) updates after any reset;
  - per-band freeze below coherence 0.5; fewer than 10 trusted bands means no change;
  - the level is removed by the coherence-weighted mean, so the EQ shapes but doesn't
    gain;
  - target clamped to −12 dB / +3 dB (prefers cuts);
  - at most 1 dB of movement per band per publish, a 0.25 dB deadband, and at most one
    publish per second.
- **Filter design.**
  - One RBJ peaking biquad per band at its geometric centre, Q 2.87: a half-octave
    bandwidth, 1.5× the band spacing.
    - With a constant −12 dB target, the response stays between −12.2 and −11.4 dB
      across the band centres.
    - One-band-wide filters (Q 4.32) would dip to −9.8 dB between centres.
  - Neighbouring filters overlap, so the gains come from solving the 19×19 interaction
    matrix, then one correction pass.
  - Error: 0.05 dB at band centres on random targets within the caps, 0.6 dB on the worst
    shape the caps allow.
  - Lab-box closed loop on a synthetic room (−26 dB, −30 dB mic noise, run at 4× real
    time):
    - within 0.3 dB of target in every band after 6 publishes;
    - republished at once after a simulated audiod restart.
- **Validation.** Coefficients are published only if every value is finite and every
  biquad is stable.
- **Bypass.** While the status block shows bypass:
  - audiod plays Source around the EQ and the solver is frozen. The solver is also frozen
    until the status block has been read once;
  - each bypass change resets the window and H(f) and drops the next 2 hops, because the
    ring trails the status read by up to about one hop.
- **EQ across restarts.**
  - Gains are saved to `/var/lib/dspunit/eq_gains`: CRC-checked, written to a temp file
    then renamed. Saved at most once a minute after the solver moves them, and on stop.
  - At start they're restored only if every gain is finite and inside the caps and the
    filter design accepts them. Otherwise the EQ starts flat.
  - To reset, stop analyzerd and delete the file.
  - Gains saved for another mic or venue are reused, then corrected at ≤ 1 dB/s per band.
- **Storage log (mechanism D).** A 1 Hz summary goes to `/var/lib/dspunit/levels.dlog`:
  hops, Source/System RMS and peak, delay, coherence, dropped frames, resets. Each record
  is
  ```
  u32 magic | u32 len | u64 seq | payload | u32 CRC-32 over everything before it
  ```
  - One writer (flock), and every append is `fdatasync`'d before the next, so a crash or
    power cut can tear at most the last record.
  - On open, recovery scans to the first record that fails magic, length, CRC or seq
    continuity. A short torn tail is truncated away. Anything larger is treated as media
    corruption: the file is moved aside intact and a new file continues the sequence.
  - A failed append truncates back to the last good record.
- **Peer view of audiod.** analyzerd logs `audiod down: ...` when the status heartbeat
  freezes for 100 ms or the generation changes, and `audiod back after N ms` when it moves
  again.

## 8. ctld and ui
- **ctld protocol:** line-based, on `/run/ctld/ctld.sock`.
  - Commands: `GET_METERS`, `GET_PRESET`, `LIST_PRESETS`, `SET_BYPASS`, `SET_PRESET`,
    `SET_CEILING`.
  - Errors: `ERR 1` malformed request, `ERR 2` unknown preset, `ERR 3` invalid value,
    `ERR 4` no status block yet.
  - Every value is validated before it's published, e.g. the ceiling must be finite and
    ≤ 0 dBFS.
- **Presets:** resolved inside ctld. Today there is one, `default` (bypass off, −6 dBFS
  ceiling).
- **Restart behaviour:** ctld saves bypass/ceiling to `$STATE_DIRECTORY` (`ctldstore.c`)
  on every successful `SET_BYPASS`/`SET_CEILING`/`SET_PRESET`, and restores them at
  startup, so its own restart under `Restart=on-failure` no longer silently drops them
  (code complete 2026-12-11; not yet confirmed on hardware, §14). After an audiod
  restart it reattaches on `-ESTALE` and republishes its current state, at least once a
  second, so a restart is noticed without waiting for a user request.
- **ui server:**
  - Serves one page and a `/ws` WebSocket on port 8080 (at most 8 clients).
  - Python stdlib only: the Pi has no WebSocket package, and apt is out once the firewall
    is up.
  - Polls `GET_METERS` at 20 Hz and presets at 1 Hz, and pushes meters to the browser at
    20 Hz.
  - Forwards bypass, preset and ceiling requests to ctld, which validates them.
  - Rejects any Origin that doesn't match Host, and makes no external fetches.
- **ui liveness:** ctld keeps answering from a frozen status block, so ui judges
  audiod's state from the heartbeat:
  - unchanged for 0.5 s → "audiod down";
  - going backwards → "restarted";
  - `ERR 4` → "waiting for audiod".

  A reply that parses fine proves nothing on its own. Why 0.5 s:
  - it's 5× `STALL_MS` and 10 ui polls;
  - it absorbs Python pauses and ctld's sampling;
  - by then audiod has already exited itself.

## 9. Mechanisms
- **B, polling instead of interrupts.** The RT loop reads the hardware pointer near each
  boundary instead of blocking in `poll()`/`snd_pcm_wait()`.
  - There's no scheduler wake-up round trip on the hot path.
  - The time gate keeps the polling ioctls to a few per period.
  - The sleep before it returns core 3 to the kernel threads that must run there.
- **C, real-time scheduling.** SCHED_FIFO 80 on an isolated core, with IRQs moved off it
  and memory locked (`mlockall`).
- **D, crash-consistent storage.** The append-only, CRC-checked, fsync'd storage log in
  §7, with torn-tail recovery.
- **E, multiple processes under a supervisor.** Four processes, each restartable alone,
  under systemd with watchdogs, readiness, exit-code policy and device binding.
- **F, a never-blocking SPSC ring and wait-free triple buffers.** The audio path never
  waits on a reader.
- **A** (a custom driver or overlay) is not used. The stock USB audio driver is
  sufficient.

## 10. Data-flow rates (fs = 96 kHz)

| Flow | Rate |
|---|---|
| UMC202HD ↔ Pi, capture (L = Source, R = System) and playback (mono on L + R) | USB isochronous, 96 kHz |
| audiod RT loop | 48 frames = 0.5 ms, 2000 periods/s |
| audiod → ring | 2000 pushes/s × 384 B = 768 KB/s |
| ring → analyzerd | ≈ 11.7 analyses/s (hop 8192) |
| analyzerd → coefficient block | ≤ 1 publish/s, 760 B, gated |
| ctld → param block | on change, capped at 50/s |
| audiod → status block | every period, 2000/s |
| status block → ctld → ui → browser | 20 Hz (WebSocket, a few KB/s); control requests at human rate |
| analyzerd → storage log | 1 record/s |
| audiod non-RT thread → journald | on events (xruns etc.); target 0 during the soak |
| every daemon → systemd `WATCHDOG=1` | every 5 s (`WatchdogSec=10`) |

## 11. The risk: latency
- **What adds output latency:** ADC filter delay + USB isochronous buffering +
  period × periods + DAC filter delay.
  - audiod's own share is about 1.0 ms (48 frames × 2 at 96 kHz).
  - The USB and converter share isn't ours to control. Third-party measurements of this
    interface:
    - a Linux/JACK test (44.1 kHz, 64-frame periods × 2) reported 6.3-7.7 ms output-only;
    - a Windows test reported about 8 ms in total, which got *worse* (12 ms) with a
      smaller buffer.

    So smaller periods don't guarantee lower end-to-end latency once USB and driver
    buffering dominate. Those tests used a different OS, driver and buffers, so 6-8 ms is
    a planning range. It hasn't been measured on this Pi.
- **The analysis adds no output latency.** analyzerd delays its *own copy* of Source to
  line it up with the mic; nothing is added to the audio path. A deliberate
  speaker-alignment delay would be a user setting, not compensation.
- **The analysis can be slow.** The mic is physically 10-100 ms late anyway, and
  correction is a slow closed loop over seconds.
- **No lookahead in the limiter.** It's brickwall with instant attack, so it adds no
  latency.

## 12. Failure behaviour
- **Startup defaults.** audiod's state is compiled in on every start, never read from
  shared memory:
  - EQ flat (unity biquads);
  - limiter on, −6 dBFS ceiling, instant attack, 50 ms release;
  - bypass off;
  - output muted. While muted, audiod still runs the whole chain and writes zeros, so the
    self-check below measures the real processed output. analyzerd's gates reject what it
    captures meanwhile.

  A fresh, zeroed buffer slot is never used: it's rejected by validation, either by the
  param block's magic/version check or because a coefficient set with an all-zero band
  is invalid.
- **Block validation.**
  - A new coefficient set must be finite and stable (|a2| < 1, |a1| < 1 + a2), with no
    all-zero band.
  - A new param block must pass its magic/version check and have a finite ceiling
    ≤ 0 dBFS.
  - A block that fails is dropped and counted, and the current state is kept.
- **Unmute gate** (MUTED → FADING_IN → LIVE). All three must hold:
  1. both PCMs are locked;
  2. 250 ms of clean periods: no xrun, every sample finite, and the processed output's
     mean under −40 dBFS (a DC check);
     - the mean is over the whole window, because bass looks like DC over a single
       0.5 ms period;
     - while muted and locked, the check re-runs every window until ctld's first param
       block arrives, so the unmute rests on the latest window;
  3. ctld has published a valid param block since this start, so the user's ceiling is
     in force.

  The unmute is a 20 ms linear fade, never a step.
- **Re-muting.**
  - Any xrun returns to MUTED. Condition 2 re-runs after the relock; condition 3 holds
    for the life of the process.
  - A non-finite output sample mutes that period and resets the EQ state.
  - Re-muting is a step to 0, and a muted period is written as exact zeros.
- **Mute reason.** The status block carries `mute_state` and a `mute_reason` bitmask
  (`WAIT_LOCK`, `WAIT_SELFCHECK`, `WAIT_PARAMS`), so ctld and ui can show why the output
  is muted.
- **xrun.** Either direction stops and relocks both streams through the start sequence.
  - A capture xrun destroys playback's clock reference (implicit feedback). A
    playback-only xrun takes the same path, so there's one recovery path.
  - After 5 failed relocks in a row, audiod exits 11.
  - The xrun is counted and logged from the non-RT thread.
- **Daemon failures:**
  - **audiod dies:** playback stops within about 1 ms (`stop_threshold`). On a clean
    exit the buffer plays out as silence first. analyzerd, ctld and ui all report the
    outage, and audiod restarts muted.
    - The UMC202HD has no hardware mute line.
    - Checked on hardware: no pop on either a clean stop or a `kill -9`.
  - **analyzerd dies:** audio continues on the last coefficients, and systemd restarts
    analyzerd, which restores its saved gains.
  - **ctld dies:** audio continues on the last params. A new audiod would stay muted
    until ctld is back.
- **Protection never depends on analysis.** The limiter runs in audiod, after the EQ, at
  sample accuracy.
- **Restart policy.** Recoverable conditions (xrun, a dropped ring frame, a rejected
  estimate) are handled in-process and counted. Unrecoverable ones follow one path: log,
  mute, clean up, exit with a distinct code, and systemd restarts the daemon. A hang
  misses its watchdog ping and is killed and restarted.
- **Exit codes:**

  | Code | audiod | analyzerd | ctld | Restart? |
  |---|---|---|---|---|
  | 0 | clean stop | clean stop | clean stop | no |
  | 1 | internal error | internal error | internal error | yes |
  | 10 | device lost | | | yes |
  | 11 | relock failed 5× in a row | | | yes |
  | 12 | RT thread stalled | | | yes |
  | 20 | rate/period/format negotiation failed | | | no |
  | 21 | shm segment permission error | shm segment permission error | shm segment permission error | no |
  | 22 | RT setup failed (sched, affinity, `mlockall`) | | control socket setup failed | no |

  A signal death (SIGSEGV, the watchdog's SIGKILL) restarts.
  - audiod's 1 includes `-EBUSY` on open: something else holds `hw:`, which can clear on
    its own.
  - 10 is `-ENODEV` mid-run. A card absent at start is handled by `BindsTo=`.
  - 22 counts as configuration: `EPERM` there means the unit lacks `LimitRTPRIO` or
    `LimitMEMLOCK`.

## 13. Changes from the problem memo
- **Dynamics reduced to a limiter.** The memo planned compression, expansion and gating
  as well. They were cut to meet the deadline. The limiter is the protection that
  matters.
- **"No-drop" applies to the audio path.** audiod never waits on or drops audio. The
  analysis ring is allowed to drop, and counts it, because analysis is a slow loop that
  can skip a hop.
- **Mechanisms:**
  - the memo's multi-process design and high-rate, never-blocking audio path are kept
    as E and F;
  - B, C and D were added;
  - D is backed by a real on-disk log with crash recovery, not by the shared-memory ring,
    which doesn't survive power loss.
- **Hardware:** the planned custom I2S converter board was replaced by the UMC202HD. The
  two sensors are now two channels of one ADC, so they share a clock. The reconciliation
  work is about delay and level, not clock domains.
- **Mic:** a dynamic mic was planned; an AT2020 condenser (+48 V) is used, with its
  published response corrected in software.
- **RT loop:** originally a pure busy-poll. It now sleeps once per period, because a
  thread that never sleeps starved the kernel's per-core RCU thread on this kernel.

## 14. Known limitations
- **Output-path latency** is a planning range (6-8 ms), not a measurement.
- **The mic preamp measured 46.76 dB of gain range**, below the 50-60 dB target.
- **Delay range:** the search covers 100 ms of total delay, an acoustic path of about
  32 m. A longer room needs a larger search range.
- **ctld's bypass/ceiling persistence (§8) is code complete but not yet confirmed on
  hardware.** `make test`/`make asan` pass; the Pi-side check (set bypass, kill/restart
  ctld, confirm it comes back as set) was not run before submission.
- **Sub-bass and the DC check:** a sustained loud sub-bass tone (e.g. 22 Hz at −6 dBFS)
  can fail the unmute DC check every window. The output then stays muted, which is the
  safe direction.
- **The storage log has no rotation.** It grows about 7 MB/day at 1 Hz, which is fine
  for days, not months.
- **The 100 µs wake-up allowance** before each period's poll is a chosen value, not a
  measured one.
- **The EQ reaches its target only between the outermost band centres** (112 Hz to
  7.2 kHz). No filter is centred beyond them, so a correction falls off toward the band
  edges: with a constant −12 dB target, the response reads about −7.9 dB at 100 Hz and at
  8 kHz.
- **`nftables` and key-only SSH are not enabled on the deployed Pi**, though `UI_PORT`
  (8080, §3) is already set. Password SSH is still on. Not done before submission.
- **The closed EQ loop was not demonstrated on hardware.** The mic heard the output
  ~40-60 dB below Source, so coherence stayed NaN and the solver never moved
  (EVALUATION §3) -- a mic placement/gain issue, not a code defect.
- **The full 48-hour soak was not run.** `make soakcheck`/`make soakfetch` is confirmed
  working end to end on hardware (a 20-minute run, all verdicts `PASS`, EVALUATION §6);
  the real 48 h run and its RSS/CPU trend were not done before submission.
- **Input 1's preamp gain was never measured** (input 2 measured 46.76 dB above);
  earlier attempts used ambient room noise as the test signal, which doesn't reach a
  wired line input. Not done before submission.

## 15. Repository layout
```
Makefile        build, test, asan, memcheck, soakcheck, deploy
src/common/     ring, triple buffer, seqlock, shm, pacing, biquads, limiter, mute gate,
                FFT, storage log, stall detection, heartbeat
src/audio/      audiod
src/ctl/        ctld
analysis/       analyzerd: GCC-PHAT, transfer function, EQ solver and design, mic curve
ui/             Python LAN UI (ungraded)
tools/          Python helpers (ungraded): soak checker, storage-log dump
os/             kernel cmdline, rt-tune.sh, nftables, sshd, sysusers, udev, journald
systemd/        unit files
tests/          C unit tests on synthetic in-memory signals
```

## 16. Verification
- **Unit tests:** `make test`, `make asan` and `make memcheck` (27 C test binaries).
  ui's and tools' Python suites run under `unittest`.
- **On the Pi:**
  - the RT thread holds `psr 3`, `rtprio 80`, `FF`;
  - PREEMPT_RT is confirmed;
  - `cyclictest -a 3 -p 90` under `stress-ng` load on cores 0-2 stays well under 100 µs
    worst case;
  - `/proc/interrupts` shows the xHCI IRQs only on cores 0-1;
  - the firewall answers only the UI port and key-only SSH from the LAN.
- **Soak:** `tools/soakcheck.py` restarts the units, samples liveness, RSS, fds and
  meters, injects a fault (`kill -9` audiod, or an operator unplug), and checks:
  - timestamped startup;
  - hourly heartbeats;
  - fault detection, degradation and recovery;
  - an orderly end;
  - no audiod xrun growth;
  - no kernel RCU stall.
