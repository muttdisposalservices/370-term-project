# Evaluation

The 48-hour soak was not run before submission (see §6). Every figure below comes from a
dated hardware run on the Pi (`audioPiCS370`) or from a test in this repo.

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
  start, then every 10 min), but no hardware figures were captured for this report.
- **Throughout a soak:** not available, because the soak was not run.
  `tools/soakcheck.py` records per-unit RSS and fd samples and the heartbeat RSS trend
  when it runs.
- **audiod after the 2026-12-10 per-period sleep:** CPU use should drop below 100%.
  Not measured.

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
- **USB device loss and return.** audiod exits on the lost device, and systemd restarts
  it once the card re-enumerates (`BindsTo=`):
  ```
  Dec 09 00:21:29 audiod[772]: audiod: close playback: No such device
  Dec 09 00:21:29 audiod[772]: audiod: close capture: No such device
  Dec 09 00:25:27 audiod[1243]: audiod: capture: S32_LE, 96000 Hz, period 48, buffer 96
  ```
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
  It was addressed in code on 2026-12-10 with a per-period sleep. Not yet verified on
  hardware.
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
- **No 48-hour soak was run**, so there is no soak RSS/CPU trend and no hourly heartbeat
  log. `tools/soakcheck.py` is ready for it; it now also fails on kernel RCU stalls and
  on xrun growth.
- **The 2026-12-10 RT-loop fix is unverified on the Pi.** It covers the per-period sleep
  and the deadlines, and passes the lab-box `make test` and `make asan`.
- **Not measured:** output-path latency, and CPU/RSS for analyzerd, ctld and ui on
  hardware.
- **Closed EQ loop not demonstrated on hardware.** The mic didn't hear the output, so
  coherence stayed NaN (§3).
- **Timing results are threshold counts, not full histograms.** They're gaps over
  100 µs across 180 s windows. Hardware runs lasted between 30 s and 49 min. Blocking was
  not benchmarked against polling.
- **The mic preamp measured 46.76 dB**, below the 50-60 dB spec. Input 1 was never
  measured.
- **The Pi lost power intermittently, cause unknown.** No register or log evidence was
  found.
