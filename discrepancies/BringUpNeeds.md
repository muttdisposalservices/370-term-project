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
