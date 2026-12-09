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
- Trial 2 (stock kernel, all three isolation params) not yet run.
- Trial 1 ran ~2.5 min, well short of the 100+ min the stock soak ran — it failed fast
  enough that this likely didn't matter here, but it means we don't have a "ran the
  full comparable duration and stayed up" result for this config, only a fast-failure
  result.
- Why the busy-spin RT thread starting correlates, within ~1-2 seconds, with the xHCI
  endpoint on a *different* USB controller (`xhci-hcd.1`, bus 3) overrunning is not
  explained yet — worth checking `/proc/interrupts` and RT thread CPU affinity /
  `sched_rt_runtime_us` next, not guessing at a fix from this alone.
