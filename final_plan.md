# Final plan: remaining work (2026-12-10)

This is the single tracker for work still open. **DESIGN.md** and **EVALUATION.md** are
the sources of truth. **ARCHIVE.md** holds the design history, the decision record and the
hardware evidence; new dated evidence goes in its last section. Every item below was checked
against the code on 2026-12-10. Together they replace the open bullets of the old trackers
(ShortPlan, issues, left-to-do, left-to-do-plan, BringUpNeeds §8, OvernightSession).

**Milestones** (from the course schedule, as left-to-do.md recorded it):
- Week 14: feature freeze and the start of the 48 h soak (M4).
- Week 15: final submission (M5): DESIGN.md, EVALUATION.md, each partner's REFLECTION.md,
  PROMPTLOG.md and CLAUDE.md. Commits: 87, which clears the ≥40 requirement.
- Weeks 15-16: demo day (M6).

## Aaron

1. **Hardware run of the 2026-12-10 RT-loop fix.** Pull, `make deploy`, install audiod and
   restart it. Run for ≥30 min with a live signal, then send:
   - `journalctl -k -b 0 | grep rcu_preempt`, which should be empty;
   - audiod heartbeat lines, where `xruns=` should stay flat after startup;
   - `ps -eLo pid,tid,psr,rtprio,cls,comm | grep audiod`, which should show `3 80 FF`.

   If xruns rise, send them. `PACE_WAKE_NS` (100 µs, src/common/pace.h) is a proposed
   value, not a measured one. This run unblocks EVALUATION §2/§4/§6.
2. **Demo evidence under systemd:**
   - `storelog_dump.py --follow`;
   - STATUS lines showing EQ convergence with ctld publishing;
   - after convergence, `systemctl restart analyzerd`, which should log "EQ gains restored".
3. **Intermittent power loss.** Pull boots -9..-2 from the 2026-12-09 crash loop in full
   (BringUpNeeds §8). Recheck after item 1: some earlier "power-offs" may have been the
   RCU-stall reboot loop. `power_reset` and `usb_over_current_detected` read all zeros so
   far.
4. **F11.** `systemd/audiod.service:5` still has `Wants=rt-tune.service`. Switch it to
   `Requires=` (the blocker is cleared: rt-tune.sh now fails only on real tuning
   failures), or say why not.
5. **Bypass in METERS.** `ctld_proto_fmt_meters` (src/ctl/ctldproto.c:171) doesn't emit
   `st->bypass` yet.
   - Add it, then restart all three daemons together after the deploy, because an old
     reader rejects the 88 B block.
   - On the Pi, `SET_BYPASS 1` should show `EQ frozen (bypass)` in analyzerd's STATUS and
     stop the publish count.
   - `SET_BYPASS 0` should resume the solver after its ~5.5 s warm-up.
6. **`make soakcheck` / `make soakfetch`.** The Makefile:199 stub runs locally with
   `--bin-dir`, but soakcheck has to run on the Pi as root against the installed units.
   - Usage: `make soakcheck PI=pi@<host> [SOAK_S=3600] [SOAK_ARGS=...]`. Drop the `all`
     dependency and `--bin-dir`.
   - Copy the tool:
     - `ssh $(PI) mkdir -p ~/dspunit-deploy/tools ~/dspunit-deploy/soak`;
     - rsync `tools/soakcheck.py` into `tools/`.
   - Run it in a transient unit, so a dropped ssh doesn't end a 48 h run:
     ```
     ssh -t $(PI) "sudo systemd-run --unit=dspunit-soakcheck --collect --wait \
       /usr/bin/python3 -u ~/dspunit-deploy/tools/soakcheck.py --duration $(SOAK_S) \
       $(SOAK_ARGS) --out ~/dspunit-deploy/soak/<stamp>"
     ```
     Then `sudo chown -R` the soak dir back to the ssh user.
   - rsync `soak/<stamp>` into `build/soak/`. Print the `== verdicts` block of
     `report.txt`, and fail on any `FAIL` line. This already picks up `kernel.log` and the
     `kernel-rcu`/`xruns` verdicts.
   - `make soakfetch PI=... SOAK=<stamp>` runs only the fetch and the verdicts.
   - Update CLAUDE.md's Commands line to show `PI=`.
7. **`make test` runs the Python suites:**
   - `python3 -m unittest discover -s ui/tests` (31 tests);
   - `python3 -m unittest discover -s tools/tests` (17 tests).
8. **ui wiring:**
   - `os/nftables.conf`: set `UI_PORT = 8080` (currently `0`), and drop the stale
     "ui/ is still empty" comment.
   - New `systemd/ui.service`:
     - `Type=notify`, `WatchdogSec=10`;
     - `After=`/`Wants=ctld.service`, `Restart=on-failure`,
       `RestartPreventExitStatus=2 3`;
     - `User=dspui`;
     - `ExecStart=/usr/bin/python3 -u <install>/ui/server.py`.

     ui already sends READY=1, sends WATCHDOG=1 every 5 s, and logs a heartbeat at 30 s
     and then every 10 min. Its exit codes: 0 stop, 1 internal, 2 args/page, 3 can't
     listen.
   - `make deploy`: rsync `ui/` (with `ui/static/`) and `tools/storelog_dump.py`. Deploy
     currently ships only bin/, os/ and systemd/.
9. **Firewall and SSH, before the demo:**
   - narrow `LAN_SUBNET` to the demo network;
   - enable nftables and tick the four unchecked os/VERIFY.md items (ruleset, LAN,
     off-LAN, outbound);
   - deploy key-only SSH with Hazel's key added (password auth is still on today).
10. **Measurements:**
    - **C17:** re-measure input 2's gain with the AT2020 (46.76 dB so far, against a
      50-60 dB spec), and measure input 1.
    - **H2:** DAC→ADC loopback latency, to replace the 6-8 ms planning range.
    - **C13 unplug:** confirm the restart after exit 10 is dropped while the device is
      inactive, and that it doesn't count toward `StartLimitBurst`.
    - Heartbeat `rss_kb=`/`fds=` for analyzerd, ctld and ui on the Pi (EVALUATION §2).
11. **Optional:**
    - F12, the aarch64 sysroot;
    - drop the dead `nohz_full=3 rcu_nocbs=3` from `os/cmdline.txt`; this kernel ignores
      both, and `isolcpus=3` stays;
    - persist ctld's bypass/ceiling across a ctld restart. This is now documented as a
      limitation (DESIGN §14), so do it only if wanted.
      - Seen on the lab box on 2026-12-06: after `SET_BYPASS 1` and a ctld kill and
        restart, GET_PRESET read `default`, `bypass 0`.
      - Cause: `ctld_state_init` seeds "default" on every start.
      - Effect: under `Restart=on-failure`, a ctld crash drops bypass, resumes the solver
        and loses the user's ceiling.
12. **Nits:**
    - `src/ctl/sock.c:249` has a commented-out `//if(r>0) return 0;`;
    - `.vscode/c_cpp_properties.json` has WSL-only include paths.
    - **ctld heartbeat (FYI).** Hazel added a logging-only heartbeat to your
      `src/ctl/main.c` for the soak's hourly liveness requirement:
      - format: `heartbeat uptime=<s>s rss_kb= fds= requests= published=`;
      - logged 30 s after start, then every 10 min, via `procstat_fmt`;
      - `requests` is a new counter in `handle_request`.

      ctld's behaviour is otherwise unchanged.
13. **Retarget doc citations in your files.** The old docs now live in ARCHIVE.md (see
    its header). Hazel's code is already done.
    - The same one-liner works on your files:
      ```
      perl -pi -e 's{(?:discrepancies/)?\b(ProposedStructure|plan|issues|resolved_issues|BringUpNeeds|rework|Terminology|OvernightSession-2026-12-09|ShortPlan)\.md}{ARCHIVE.md/$1.md}g' <files>
      ```
    - Files, with citation counts:
      - `src/ctl/main.c` (6), `src/ctl/ctld_exit.h` (2);
      - `Makefile` (2);
      - `systemd/rt-tune.service`, `systemd/analyzerd.service`;
      - `os/rt-tune.sh` (3), `os/merge-boot-config.sh`, `os/config.txt`,
        `os/udev/rules.d/99-umc202hd.rules`, `os/journald.conf.d/99-persistent.conf`,
        `os/sshd_config.d/10-dspunit-key-only.conf`;
      - `os/VERIFY.md` (6), `os/kernel/RT-KERNEL-FALLBACK.md`;
      - if you keep them: `CtldOutline.md` (9), `OsOutline.md` (6), `Components.md` (1).
    - Then run `make && make test && make asan`. Nothing breaks meanwhile: an old citation
      still resolves through the archive header.
14. **Your docs (keep or delete; see the table):**
    - CtldOutline, OsOutline, Components (recommend delete);
    - os/VERIFY, setupGuide, RT-KERNEL-FALLBACK (recommend keep). If kept, fix the stale
      text:
      - `UI_PORT` is 8080, not undecided (OsOutline, os/VERIFY.md, setupGuide step 6);
      - CtldOutline §7 says socket I/O "is not yet written", but it is;
      - CtldOutline §3/§4 still list "dynamics" params, which were cut;
      - Components.md:45's "CONFIRMED" brownout claim is contradicted by BringUpNeeds §5
        (`power_reset` = 0).

## Hazel

1. Write `Hazel/REFLECTION.md`.
2. After Aaron's item 1, update EVALUATION:
   - §2: audiod CPU with the per-period sleep;
   - §4: RCU fix verified, or not;
   - §6.
3. Run ui on the Pi once `ui.service` exists. Bypass from the page should give
   `EQ frozen (bypass)`.

## Both

1. **Closed EQ loop on hardware.**
   - So far the mic heard the output ~40 dB below Source, the delay was never trusted, and
     coherence stayed NaN (EVALUATION §3).
   - Fix the mic placement or gain, rerun, and capture convergence.
2. **48 h soak (M4).** Run it via `make soakcheck` (Aaron item 6) on the shipped config.
   Then fill EVALUATION §2/§6's soak gaps: RSS/CPU trend and hourly heartbeats.
3. **DESIGN vs. the deployed system.** Each of these must either land or get a DESIGN §14
   limitation line before submission:
   - §3 says nftables serves UI port 8080 and key-only SSH. Neither is deployed (Aaron
     items 8-9).
   - §4 lists ui among the supervised processes, but there's no `ui.service` (Aaron
     item 8).
4. **Doc cleanup:** done 2026-12-10 for Hazel's and the shared side. Aaron's remaining
   steps are his items 13-14.

## Notes
- **Card:** `hw:CARD=U192k`.
- **Hand-started daemons:** run them in `tmux`, because a dropped SSH session kills a
  foreground daemon.
- **Storelog power tests** need real disk (e.g. `/var/tmp`). `/tmp` on the Pi is tmpfs.
- **After root or lab-box runs:** `rm /dev/shm/dspunit-*`, or a `dspunit` audiod exits 21.
- **Bring-up test of H(f):** split the desk feed to a powered speaker. The delay then
  leaves out audiod's latency, and the EQ loop can't close.
- **Resetting the saved EQ:** stop analyzerd and delete `/var/lib/dspunit/eq_gains`.

## Doc disposition (carried out 2026-12-10)

End state: the required docs, plus **final_plan.md** and **ARCHIVE.md**, plus whatever
Aaron keeps of his own docs.

Where the approved plan said "delete", a file whose content isn't fully in DESIGN or
EVALUATION was moved **verbatim** into ARCHIVE.md instead. This applies to
ProposedStructure.md, issues.md, OvernightSession, ShortPlan.md, rework.md and
Terminology.md. Each was checked byte for byte before its original was removed. Only
left-to-do.md and left-to-do-plan.md were deleted outright: every item in them is in
ShortPlan (now in the archive) or above, and their milestones are at the top of this file.
Everything removed is still at commit d2a58c9.

| File | Action | Why / current use |
|---|---|---|
| CLAUDE.md | keep | team rules; required |
| PROBLEM.md | keep | M1 problem memo; DESIGN §13 is the diff against it |
| DESIGN.md, EVALUATION.md | keep | sources of truth |
| Hazel/, Aaron/ PROMPTLOG.md (+ REFLECTION.md) | keep | required per-partner deliverables |
| final_plan.md | keep | this tracker |
| ARCHIVE.md | **new** | verbatim parts listed below; cited from code as `ARCHIVE.md/<old file> <section>` |
| ProposedStructure.md | → ARCHIVE part 1 | DESIGN.md was built from it; its remaining rationale and derivations were folded into DESIGN.md (2026-12-10) |
| discrepancies/plan.md | → ARCHIVE part 2 | decision record behind the C1-F11 IDs, cited ~36× in code |
| discrepancies/issues.md | → ARCHIVE part 3 | its open items are Aaron items 10-11; keeps the C17 partial measurements and the legend |
| discrepancies/resolved_issues.md | → ARCHIVE part 4 | dated evidence per closed item, cited ~17× in code |
| discrepancies/BringUpNeeds.md | → ARCHIVE part 5 | raw hardware logs behind EVALUATION §4/§5 (RCU stall, xrun storm) |
| discrepancies/OvernightSession-2026-12-09.md | → ARCHIVE part 6 | confidence ratings and commit list; power-loss item is Aaron item 3 |
| discrepancies/ShortPlan.md | → ARCHIVE part 7 | its open items, specs and notes are all above; archived because older entries cite it |
| rework.md | → ARCHIVE part 8 | spec sources and links; its B entry is stale (rcuc/3), see DESIGN §9/§13 |
| Terminology.md | → ARCHIVE part 9 | glossary |
| left-to-do.md, left-to-do-plan.md | deleted | stale (miccurve listed as a stub; ui wiring listed as Hazel's); every item is in ShortPlan or above |
| CtldOutline.md | Aaron's call, recommend delete | → DESIGN §8/§12; §6 (persistence) and §7 ("socket I/O not yet written") are stale; ~20 citations in src/ctl |
| OsOutline.md | Aaron's call, recommend delete | → DESIGN §3; still says UI_PORT is undecided |
| Components.md | Aaron's call, recommend delete | → DESIGN §2; its "CONFIRMED (2026-12-04)" brownout claim (:45) is contradicted by BringUpNeeds §5 |
| os/VERIFY.md | Aaron's call, recommend keep | operator checklist with pasted hardware evidence; fix its UI_PORT note |
| setupGuide.md | Aaron's call, recommend keep | SD reflash runbook; fix step 6 (UI_PORT is 8080) |
| os/kernel/RT-KERNEL-FALLBACK.md | Aaron's call, recommend keep | short fallback build notes |
