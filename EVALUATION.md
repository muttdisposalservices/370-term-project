# Evaluation

The full 48-hour soak was not run before submission (see §6), but `make soakcheck`/
`make soakfetch` (a 1-hour-miniature harness around the same checks) is confirmed working
end to end on hardware as of 2026-12-11. Every figure below comes from a dated hardware
run on the Pi (`audioPiCS370`) or from a test in this repo.

## 1. Latency/timing distributions, idle vs. loaded CPU
- **RT scheduling jitter:** `os/rt-busycheck.c` ran at SCHED_FIFO 80 on core 3 for 180 s
  per run and logged any gap over 100 µs between consecutive clock reads.
  - Idle: **0 gaps > 100 µs** across about 4.69 billion reads.
  - Loaded (cores 0-2 saturated by busy loops): **0 gaps > 100 µs** across about 4.50
    billion reads.
- **Period rate on hardware:** audiod's heartbeat read `periods=59983 xruns=0` at
  `uptime=30s`, which is about 2000 periods/s. That matches the target of 48 frames at
  96 kHz, or 0.5 ms per period.
- **Pacing accuracy (simulated hardware pointer, 200 000 periods per case, i.e. 100 s
  at 48 frames)**:
  - cases: ±200 ppm clock drift, 12-frame pointer steps, and up to 30 µs of IRQ jitter;
  - the poll window never opens late;
  - it opens at most margin + jitter + 2 µs early.
- **Start-up settle:** capture-then-playback with a 0-1 s delay between them gave 0
  underruns in 6 runs.
- **Output-path latency (DAC→ADC loopback):** not measured. The planning range is
  6-8 ms.

## 2. CPU and RSS per process
- **audiod CPU (busy-poll build, before 2026-12-10):** 87.9 s of CPU over an 88.6 s
  lifetime, about 99% of one core. This is by design: core 3 is reserved for its RT
  thread.
- **audiod RSS:** 6460 kB and 5 fds at 30 s.
- **analyzerd, ctld, ui:** each logs `rss_kb=`/`fds=` in its heartbeat (30 s after
  start, then every 10 min).
- **Throughout a 20-minute `make soakcheck` run (2026-12-11, `audioPiCS370`, with an
  audiod kill/restart fault injected at t=400s), observer samples every 10 s:**
  - **audiod:** rss_kb flat at 6460, fds flat at 5, for the whole run (both the original
    and the post-fault instance).
  - **analyzerd:** rss_kb 3940 -> 7072 in the first ~30 s (one-time warm-up), flat for
    ~18 min, then one step to 8432 around t=1115s and flat there -- a step, not a climb;
    fds flat at 5 throughout.
  - **ctld:** rss_kb flat at ~2172, fds flat at 6, for the whole run.
  - No fd growth in any of the three over 20 minutes; `tools/soakcheck.py`'s own
    `xruns`/`kernel-rcu`/fault-recovery verdicts all `PASS` (final_plan.md).
- **ui, from its own heartbeat (2026-12-11, same boot, ~1 h of uptime, `journalctl -u
  ui.service`):** rss_kb 24340 -> 24364 (a ~24 kB drift over an hour, not a leak), fds
  flat at 8, `clients=0` throughout (no browser open), `polls` climbing steadily (~1/s,
  its ctld poll rate).
- **audiod after the 2026-12-10 per-period sleep:** CPU use should drop below 100%
  (replacing the busy-poll figure above). Not measured -- the soak run above captured
  RSS/fds, not a CPU-time sample.

## 3. Domain-specific metric: acoustic delay estimation (GCC-PHAT) and coherence
- **Synthetic signals**:
  - integer delays from 0 to 500 frames, plus the maximum lag, recovered within ±0.1
    frame (about 1 µs at 96 kHz), with peak > 0.8;
  - half-frame delays recovered within ±0.05 frame;
  - at −10 dB SNR, recovered within ±0.5 frame with peak > 0.3;
  - uncorrelated signals give peak < 0.3, so they are rejected.
- **Hardware**:
  - Source (desk) measured −44 to −45 dBFS RMS; System (mic) −83 to −86 dBFS RMS.
  - The estimated delay wandered between 4 and 21 ms across records. It was never
    trusted (peak below `AZ_PEAK_MIN` = 0.3), so coherence stayed NaN.
  - Reading: the mic barely heard the output, about 40 dB below Source. The trust gate
    correctly refused the estimate, but this means the closed EQ loop was not
    demonstrated on hardware.
- **Mic preamp gain range:** input 2 measured **46.76 dB** (−80.60 to −33.84 dBFS),
  short of the 50-60 dB spec. Input 1 is unverified.

## 4. Fault-injection results with log excerpts
- **Stop-drain stall → watchdog exit 12 (2026-12-05).** The heartbeat froze during stop,
  the watchdog fired about 100 ms later, and systemd recorded it:
  ```
  [287.388777] audiod: Terminated: stopping
  [287.479653] audiod: RT thread stalled: heartbeat 175477 unchanged for 101 ms
  [287.481114] systemd: Main process exited, code=exited, status=12/n/a
  ```
  Fix: the capture wait is now bounded, so a stuck wait becomes a relock instead.
- **Storage torn write and power pull (2026-12-03, real disk).**
  - A scripted torn write (`truncate -s -7`) was detected and recovered as a 73-byte torn
    tail.
  - A real power pull left the data intact, with a clean record boundary and no gap in
    the sequence.
- **USB device loss and return (C13), confirmed 2026-12-11.** audiod exits 10 on the
  lost device; `BindsTo=dev-umc202hd.device` holds the unit inactive the whole time the
  device is gone (no restart attempt is logged), and it starts cleanly again once the
  card re-enumerates, without tripping `StartLimitBurst`:
  ```
  Dec 09 00:21:29 audiod[772]: audiod: close playback: No such device
  Dec 09 00:21:29 audiod[772]: audiod: close capture: No such device
  Dec 09 00:25:27 audiod[1243]: audiod: capture: S32_LE, 96000 Hz, period 48, buffer 96
  ```
  Reconfirmed 2026-12-11 on `audioPiCS370`, including the "dropped while inactive" half
  that the 2026-12-09 excerpt above doesn't show directly:
  ```
  19:46:33 audiod[18619]: audiod: RT thread exit 10 (device lost): No such device
  19:46:33 systemd[1]: Stopped audiod.service - audiod: UMC202HD I/O daemon.
  [no restart attempt logged for 26s, while the device stayed unplugged]
  19:46:59 systemd[1]: Starting audiod.service - audiod: UMC202HD I/O daemon...
  19:47:00 systemd[1]: Started audiod.service - audiod: UMC202HD I/O daemon.
  ```
  `systemctl status` afterward read `active (running)`, not `failed`, and no excerpt
  shows systemd's "start request repeated too quickly" `StartLimitBurst` message.
- **Unplanned fault found on hardware: an xrun storm.** A one-period capture deadline
  turned every relock into another xrun:
  ```
  Dec 09 00:44:25 audiod[1243]: audiod: xrun: 142217 total, relocked
  ```
  With the deadline widened, the heartbeat read `xruns=0` over 59983 periods.
- **Unplanned fault found on hardware: an RCU stall on core 3.** audiod's RT thread
  starved the kernel's `rcuc/3` thread:
  ```
  [28.652021] kernel: rcu: INFO: rcu_preempt self-detected stall on CPU
  [28.652184] kernel: CPU: 3 UID: 985 PID: 852 Comm: audiod ...
  ```
  Fixed on 2026-12-10 (widened `AUDIOD_STALL_PERIODS`, a per-period sleep) and confirmed
  on hardware 2026-12-11: `journalctl -k | grep rcu_preempt` empty across a 1 h+
  continuous run and again after a full stop/restart cycle of all five units.
- **ui liveness on `kill -9` of audiod (lab box, scratch audiod).** The outage was
  detected about 0.6 s after the kill:
  ```
  audiod down: status heartbeat 1530 unchanged for 500 ms
  audiod restarted: heartbeat 1530 -> 73
  audiod back after 1000 ms
  ```

## 5. Comparisons the chosen mechanisms require
- **B, polling vs. interrupt/blocking.**
  - On arm64, each hardware-pointer poll is a real ioctl. `strace` counted 356 ioctl
    calls over a 5 s `arecord -M` capture, and a named trace showed they were repeated
    `SNDRV_PCM_IOCTL_SYNC_PTR` calls. That's why the poll is time-gated: a few checks
    per period, not continuous.
  - A pure busy-poll starved `rcuc/3`, giving an RCU stall at 209 s without isolation
    and at 28 s with it. The design is now sleep, then spin, then poll.
  - A blocking `snd_pcm_wait()` loop was not benchmarked against polling (see §6).
- **Wait-deadline variants (same hardware, port and cable)**:

  | Capture wait deadline | Result |
  |---|---|
  | 1 period (0.5 ms) | continuous storm, 234873 xruns |
  | Unbounded | 0 xruns over 59983 periods, but can hang (exit 12) |
  | 8 periods | 0 xruns at 30 s |
- **C, RT priority vs. throttling:** see §1. 0 gaps > 100 µs at FIFO 80, idle and
  loaded.
- **C, CPU isolation:**
  - no isolation: RCU stall at 209 s;
  - `isolcpus=3`: ran 49+ min with no stall. Partway through, analyzerd stopped
    getting estimates, which is consistent with the xrun storm found later in the same
    session. That would mean audiod was relocking, and therefore sleeping, during that
    run. It's a plausible reading, not a confirmed one;
  - `nohz_full=` and `rcu_nocbs=` are ignored by this kernel ("Unknown kernel command
    line parameters").
- **D, crash-consistent storage vs. a plain append:** the torn-tail and power-pull
  results in §4.
- **E, supervised multi-process vs. a single process:**
  - the audiod faults in §4 (stall exit, device loss, xrun storm) stayed inside audiod;
    analyzerd kept running through the storm, reporting "no estimate yet" instead of
    failing, and ui reported the `kill -9` outage and recovery;
  - the kernel RCU stall affected the whole Pi, so process separation can't contain
    it.
- **F, never-blocking ring:** every analyzerd summary record inspected on hardware
  showed `drop 0`. A reader that falls behind drops and counts frames rather than ever
  blocking audiod.

## 6. Evaluation limitations
- **No full 48-hour soak was run**, so there is no multi-day RSS/CPU trend. The harness
  itself (`tools/soakcheck.py` via `make soakcheck`/`make soakfetch`) is confirmed working
  end to end on hardware (2026-12-11, a 20-minute run, all verdicts `PASS` including a
  live audiod kill/restart fault, zero xrun growth and zero kernel RCU stalls) -- running
  it for the real 48 h is what's left.
- **The 2026-12-10 RT-loop fix is confirmed on the Pi (2026-12-11):** zero
  `rcu_preempt` stalls across a 1 h+ continuous run and again after a full stop/restart
  cycle of all five units, with the UMC still plugged in and live (§4).
- **Not measured:** output-path latency (H2), input 1's preamp gain (C17), and CPU-time
  (as opposed to RSS/fds, which are now measured, §2) for analyzerd, ctld and ui on
  hardware.
- **Closed EQ loop not demonstrated on hardware.** The mic didn't hear the output, so
  coherence stayed NaN (§3).
- **Timing results are threshold counts, not full histograms.** They're gaps over
  100 µs across 180 s windows. Hardware runs lasted between 30 s and over an hour. Blocking
  was not benchmarked against polling.
- **The mic preamp measured 46.76 dB**, below the 50-60 dB spec. Input 1 was never
  measured.
- **An intermittent reboot pattern seen 2026-12-09, initially read as power loss, is
  very likely the same RCU-stall/watchdog mechanism as the RT-loop bug above, not a
  power or brownout issue.** All 8 boots from that crash loop were pulled on 2026-12-11:
  6 of 8 share an identical "clean heartbeat at uptime=30s, then total silence"
  fingerprint, and one of those 6 directly caught `rcu: INFO: rcu_preempt
  self-detected stall on CPU` right before the silence -- consistent with the stall
  starving systemd's own watchdog ping, so the hardware watchdog (`bcm2835-wdt`, 1-minute
  timeout) force-resets with no graceful shutdown, which looks identical to a power loss
  from outside (`power_reset`/`usb_over_current_detected` clean every time) but isn't
  one. Given the RT-loop fix above now holds clean, this is very likely already fixed.
