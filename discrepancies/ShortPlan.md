# M3 Checkpoint: next steps

**Checkpoint:** (1) both sensors → real pipeline → real storage; (2) ≥1 menu mechanism.
Transcripts deferred to final submission. Finished items and their evidence live in
[resolved_issues.md](resolved_issues.md) ("Pi bring-up, 2026-12-03").

## Status (2026-12-05)
- **Confirmed on the Pi:**
  - native build and tests;
  - audiod, analyzerd and ctld under systemd as `dspunit`, through the udev/`BindsTo=`
    chain;
  - RT thread on PSR 3, FIFO 80;
  - both sensors respond independently;
  - the storage log survives a torn tail and a power pull;
  - phantom power on, with input 1 isolated.
- **Lab box at 35a02ae:** `make`, `make test` and `make asan` pass (23 test binaries).
- **Not yet shown:** the closed EQ loop on the Pi; ui.

## Aaron

### Blocks the checkpoint
- **"Supply load exceeded" evidence.** This blocks all mid- and long-term runs. By the
  numbers it shouldn't happen: worst case is about 10 W for the board plus 2.5 W for the
  UMC202HD, out of 27 W. More likely causes: the supply didn't negotiate 5 A (USB is then
  capped at 600 mA total), undervoltage from the cable, or a USB port over-current. Send
  the output of:
  ```sh
  vcgencmd get_throttled
  cat /proc/device-tree/chosen/power/max_current   # want 5000
  dmesg | grep -iE 'undervolt|over-current|power supply|5A'
  vcgencmd pmic_read_adc    # twice: daemons stopped, then running
  ```
  Stop the daemons with `sudo systemctl stop audiod analyzerd ctld`.
  - **If it's a real over-current:** dmesg shows `over-current condition`, then
    `USB disconnect`, and audiod stops through `BindsTo=`. `get_throttled` can still read
    `0x0`. Run `dmesg -wT` while you plug the mic in, then turn +48 V on. If the line comes
    only at those moments, it's inrush. Use an inline USB meter for the interface's current:
    `pmic_read_adc` doesn't measure the USB ports.
- **Demo evidence under systemd.** Do a sustained audiod run, then send:
  - `storelog_dump.py --follow`;
  - the `ps -eLo pid,tid,psr,rtprio,cls,comm` line, which also closes F9's EPERM check;
  - STATUS lines showing EQ convergence with ctld publishing;
  - after convergence, `systemctl restart analyzerd`: the journal should show
    "EQ gains restored".
- **audiod exit 12 evidence.** Send `journalctl -u audiod -o short-monotonic` for both
  `BindsTo=` stop cycles, plus `dmesg` from the same window.
- **`coh: nan` evidence.** Send the raw log file, or the dump output plus the record's
  seq.

### Open
- **Deploy `mkdir -p` fix.** Commit it. It's described as done, but the `deploy` recipe at
  HEAD still has no `mkdir -p /etc/sysusers.d`.
- **F11.** `audiod.service` has `Wants=rt-tune.service`; plan.md F11 says `Requires=`.
  Make them match.
- **ctld.sock access.** It's 0600 and owned by `dspunit`. Decide ui's user, or a group
  with 0660. This blocks ui.
- **Bypass in METERS.** Unblocked: add `st->bypass` to `ctld_proto_fmt_meters` (the
  status block is now 88 B). Then on the Pi: `SET_BYPASS 1` should make analyzerd's
  STATUS show `EQ frozen (bypass)` and stop the publish count; `SET_BYPASS 0` should
  resume the solver after its ~5.5 s warm-up. Restart all three daemons together after
  the deploy: an old reader rejects the 88 B block.
- **C17.** Re-measure input 2's gain with the AT2020.
- **issues.md items:**
  - C13 unplug check (exit 10, then the restart is dropped);
  - H2 loopback latency;
  - F12 aarch64 sysroot (soft).
- **Before the final demo:** Hazel's Pi access (password auth now; key-only isn't
  deployed).
- **Nits:**
  - commented-out line at the end of `sock_server_reply`;
  - `.vscode/c_cpp_properties.json` has WSL-only paths.

## Hazel

### Checkpoint
- **audiod exit 12** (needs the journal). Two candidate causes:
  - `run_period`'s capture-ready spin has no deadline, so it could hang in the stop
    drain;
  - a slow first lock.

  The heartbeat value in the stall line, and whether "stopping" is logged first, say
  which.
- **`coh: nan` with a valid delay** (needs the record): check `analysis/xfer.c` and
  `summary.c`.

### Next (no hardware)
- **Mic curve:** fill `analysis/miccurve.c` (currently zeros) from the AT2020's published
  response.
- **`ui/`:** treat an unchanged METERS `heartbeat` as "audiod down", since the segments
  outlive audiod. Blocked on the ctld.sock decision.
- **soakcheck:** `tools/soakcheck.py` is missing. `make soakcheck` runs it with
  `--duration 3600 --bin-dir`, and it reads status through ctld's `GET_METERS`
  (ProposedStructure.md §3).
- **Docs:** re-export `images/dsp-architecture.png` from the SVG (issues.md §7).
- **Optional:** move the scratch ring writer into `tools/`.

## Notes
- **Card:** `hw:CARD=U192k`.
- **Hand-started daemons:** run them in `tmux`.
- **Storelog power tests:** they need real disk. `/tmp` on the Pi is tmpfs.
- **After root or lab-box runs:** `rm /dev/shm/dspunit-*`, or a `dspunit` audiod exits
  21.
- **Bring-up test of H(f):** split the desk feed to a powered speaker. The delay then
  leaves out audiod's latency, and the EQ loop can't close.
- **Design reference and known limits:** ProposedStructure.md §4 and plan.md.
