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
- **`coh: nan` evidence.** Send the raw log file, or the dump output plus the record's
  seq.

### Open
- **F11.** plan.md F11 asks for audiod to switch from `Wants=` to
  `Requires=rt-tune.service`, now that rt-tune.sh fails only on real tuning failures. That
  blocker is cleared. `audiod.service` still has `Wants=`. Switch it, or say in plan.md
  why not.
- **ctld.sock access.** It's 0600 and owned by `dspunit`. Decide ui's user, or a group
  with 0660. This blocks ui.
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
    - `User=` per the ctld.sock decision;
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
- **`coh: nan` with a valid delay** (needs the record): check `analysis/xfer.c` and
  `summary.c`.

### Next (no hardware)
- **Mic curve:** fill `analysis/miccurve.c` (currently zeros) from the AT2020's published
  response.
- **`ui/`:** done on the lab box (resolved_issues.md "ui"). Left: the Pi run, after the
  ctld.sock decision: `sudo -u dspunit python3 -u ui/server.py`, browsed over
  `ssh -L 8080:localhost:8080`. Toggling bypass there should give analyzerd's
  `EQ frozen (bypass)`.
- **soakcheck:** `tools/soakcheck.py` soaks the installed units and checks the journal.
  `--check-log` does the checks offline.
  - All three daemons log heartbeat lines (`procstat.c`).
  - analyzerd logs `audiod down:` and `audiod back after` (`peerwatch.c`). Both new modules
    have tests.
  - Exercised on the lab box with a fake audiod: a `kill -9` with a slow restart, and one
    with a fast restart.
  - Still to do: the run on the Pi, once Aaron's `make soakcheck` target is in.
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