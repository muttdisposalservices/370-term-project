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
