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