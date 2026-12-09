# M3 Checkpoint: next steps

**Checkpoint:** (1) both sensors → real pipeline → real storage; (2) ≥1 menu mechanism.
Transcripts deferred to final submission. Finished items and their evidence live in
[resolved_issues.md](resolved_issues.md) ("Pi bring-up, 2026-12-03").

## Status (2026-12-06)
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
- **`coh: nan` evidence.** Send:
  - the raw log file, or the dump output for the record's seq and its neighbours
    (seq−1, seq+1);
  - analyzerd's journal around that time (`journalctl -u analyzerd`), especially any
    `attached to ring`, `bypass`, `delay moved` or `non-finite transfer state` lines.
- **RT kernel + full CPU isolation: real instability, unresolved.** With `isolcpus=3
  nohz_full=3 rcu_nocbs=3` (the intended full set) and the UMC202HD attached -- which
  auto-starts the already-enabled daemons via `BindsTo=dev-umc202hd.device` -- the Pi
  fails three different ways across separate trials: instant power-off ~30s after
  plug-in; instant power-off few min after umc attached; a gradual system-wide
  slowdown into a full hang. Timing is non-deterministic.
  - Ruled out: phantom power (identical crash on/off); `cmdline.txt`/`config.txt`
    corruption (both confirmed byte-for-byte clean on the live Pi); a wrong/mismatched
    kernel image (`uname -r`/`-v` confirm `6.18.65+rpt-rpi-v8-rt`/`PREEMPT_RT` is really
    what's running); the default `xhci-hcd` IRQ landing on the isolated core
    (`/proc/interrupts` shows it on CPU0, even untuned).
  - Confirmed stable: stock kernel (`...-rpi-2712`) + UMC202HD, any attach timing
    (cold-boot or hot-plug), 100+ min soak, clean dmesg. `isolcpus=3` alone, and
    `isolcpus=3 nohz_full=3` without `rcu_nocbs=3`, each ran a short watched window with
    no crash -- but that pairing is itself a known-bad Linux config (`nohz_full` needs
    `rcu_nocbs` on the same core) and separately caused the gradual hang above once the
    daemons kept that core busy long enough.
  - Not yet tried: `os/rt-tune.sh` (moves every IRQ off cores 2-3, disables `irqbalance`,
    and forces the `performance` governor on *all* cores -- that last part raises
    sustained power draw everywhere, which could make a power-budget problem worse, not
    better).
  - Leading hypothesis, unconfirmed: a marginal power/thermal budget tripped by audiod's
    real `SCHED_FIFO` 80 thread pegged on a truly isolated, tickless core (only reachable
    with all three params correct together) plus the UMC202HD's own draw. No direct
    voltage/current reading has been caught at the actual moment of failure despite
    several live-capture attempts (`dmesg -wT`, a `vcgencmd pmic_read_adc` loop) --
    nothing unusual showed on screen before any of the three failures.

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
- **Nits:**
  - commented-out line at the end of `sock_server_reply`;
  - `.vscode/c_cpp_properties.json` has WSL-only paths.

## Hazel

### Checkpoint
- **`coh: nan` with a valid delay** (needs Aaron's record and journal). Likely by design
  (summary.h): delay is logged for every GCC-PHAT estimate; coherence only when
  `transfer()` (analysis/main.c) reaches an aligned H(f). NaN means every hop with a
  delay that second returned early, by one of:
  - peak < `AZ_PEAK_MIN` (not in the record). Signature: `resets 0`, `valid_hops`
    ≈ 8-11. Most likely.
  - window warm-up after a refill (ring attach, bypass change): `fill < AZ_N + h_delay`
    skips the first one or two GCC hops. Signature: `resets ≥ 1` here or at seq−1, low
    `valid_hops`, an `attached to ring`/`bypass` journal line.
  - xfer `-ERANGE`. Signature: `resets ≥ 1` plus `non-finite transfer state` in the
    journal.
  - Not causes: delay beyond history (`AZ_MAX_LAG` 100 ms < 170 ms history,
    static-asserted); a realign reset (it carries on to `xfer_update` the same hop).

### Next (no hardware)
- **Docs:** re-export `images/dsp-architecture.png` from the SVG (issues.md §7).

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