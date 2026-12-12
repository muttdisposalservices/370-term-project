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

**Submitted 2026-12-11 with items below still open, out of time.** Each is now also a
DESIGN §14 limitation line and/or an EVALUATION §6 limitation: C17 (input 1's gain, and
re-measuring input 2), H2 (loopback latency), firewall/key-only SSH, the full 48h soak,
ctld's bypass/ceiling persistence (code complete, not hardware-verified), and "Both"
item 1 (mic placement/gain, blocking the closed-EQ-loop demo). See
ARCHIVE.md's "Evidence after 2026-12-10" for the full dated writeup.

## Aaron

**2026-12-11, confirmed on hardware (`audioPiCS370`), both across a 1h+ continuous run and
a fresh `stop`/`enable --now` cycle of all five units with the UMC still plugged in:**
`journalctl -k -b 0 | grep rcu_preempt` stayed empty, audiod's heartbeat held `xruns=0`
from its first heartbeat, and `ps` showed the RT thread as `3 80 FF` -- the 2026-12-10
RT-loop fix (widened `AUDIOD_STALL_PERIODS`) holds under a live signal. This closes the
item that was blocking EVALUATION §2/§4/§6 (Hazel item 2) and DESIGN §4's `ui.service`
gap (ui.service is now installed, enabled, and answering `200` on port 8080). Also
confirmed live: `GET_METERS` now returns the 10th `bypass` field.

1. **Demo evidence under systemd -- partially confirmed 2026-12-11, blocked on "Both" item 1:**
   - **ctld publishing: confirmed.** `systemctl status ctld` shows `status live, param live,
     preset default, bypass 0, ceiling -6.0 dBFS, 450 published` and climbing.
   - **EQ convergence: not yet possible.** `storelog_dump.py --follow` and analyzerd's own
     STATUS (`too few coherent bands`) agree: `coh` is `nan` on every record, `sys` sits
     ~40-60 dB below `src`, and `delay` is unanchored noise (0.04-8.29 ms with no real
     correlation). This is "Both" item 1's mic placement/gain issue, not a new bug --
     convergence can't be demoed until that's fixed.
   - **`systemctl restart analyzerd` -> "EQ gains restored": can't trigger yet, and that's
     expected, not broken.** `eq_save()` only runs once `eqs_step()` returns `EQS_MOVED`
     (analysis/main.c:451-452); with zero coherent bands the solver never moves, so nothing
     is ever marked dirty or saved. Confirmed restart instead logged `no saved EQ gains in
     /var/lib/dspunit: starting flat` -- correct given the input, and the rest of the
     restart path (clean shutdown, shm reattach, storelog recovery: 68506 records, 0
     torn-tail bytes) looked solid. Re-test the "EQ gains restored" line once "Both" item 1
     lands.
2. **Firewall and SSH, before the demo:**
   - narrow `LAN_SUBNET` to the demo network;
   - enable nftables and tick the four unchecked os/VERIFY.md items (ruleset, LAN,
     off-LAN, outbound);
   - deploy key-only SSH with Hazel's key added (password auth is still on today).
3. **Measurements:**
   - **C17:** re-measure input 2's gain with the AT2020 (46.76 dB so far, against a
     50-60 dB spec), and measure input 1.
   - **H2:** DAC→ADC loopback latency, to replace the 6-8 ms planning range.
4. **Optional:**
   - drop the dead `nohz_full=3 rcu_nocbs=3` from `os/cmdline.txt`; this kernel ignores
     both, and `isolcpus=3` stays;
   - **persist ctld's bypass/ceiling across a ctld restart -- code complete 2026-12-11,
     not yet hardware-verified.** New `src/ctl/ctldstore.c`/`.h` (same atomic-save shape
     as `analysis/eqstore.c`); `main.c` loads at startup and saves on every successful
     `SET_BYPASS`/`SET_CEILING`/`SET_PRESET`; `ctld.service` gets `StateDirectory=ctld`.
     `make test`/`make asan` pass (new `tests/test_ctldstore.c`). Still needs: deploy,
     `SET_BYPASS 1`, kill/restart ctld, confirm `GET_PRESET` still reads `bypass 1`.

## Hazel

1. Write `Hazel/REFLECTION.md`.
2. Now that the RT-loop fix is confirmed on hardware (above), update EVALUATION:
   - §2: audiod CPU with the per-period sleep;
   - §4: RCU fix verified;
   - §6.
3. `ui.service` is now installed and running on the Pi. Bypass from the page should give
   `EQ frozen (bypass)`.

## Both

1. **Closed EQ loop on hardware.**
   - So far the mic heard the output ~40 dB below Source, the delay was never trusted, and
     coherence stayed NaN (EVALUATION §3).
   - Fix the mic placement or gain, rerun, and capture convergence.
2. **48 h soak (M4).** `make soakcheck`/`make soakfetch` confirmed working end to end
   2026-12-11 (a 20-minute run, clean all-`PASS`); run the real 48 h soak on the shipped
   config. Then fill EVALUATION §2/§6's soak gaps: RSS/CPU trend and hourly heartbeats.
3. **DESIGN vs. the deployed system.** Each of these must either land or get a DESIGN §14
   limitation line before submission:
   - §3 says nftables serves UI port 8080 and key-only SSH. The `UI_PORT` config value is
     now 8080, but nftables itself and key-only SSH still aren't enabled (Aaron item 2).
   - §4 lists ui among the supervised processes -- `ui.service` now exists and is running
     (confirmed above).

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
| discrepancies/issues.md | → ARCHIVE part 3 | its open items are Aaron items 3-4; keeps the C17 partial measurements and the legend |
| discrepancies/resolved_issues.md | → ARCHIVE part 4 | dated evidence per closed item, cited ~17× in code |
| discrepancies/BringUpNeeds.md | → ARCHIVE part 5 | raw hardware logs behind EVALUATION §4/§5 (RCU stall, xrun storm) |
| discrepancies/OvernightSession-2026-12-09.md | → ARCHIVE part 6 | confidence ratings and commit list; power-loss item resolved 2026-12-11 (same RCU-stall/watchdog mechanism as the RT-loop fix) |
| discrepancies/ShortPlan.md | → ARCHIVE part 7 | its open items, specs and notes are all above; archived because older entries cite it |
| rework.md | → ARCHIVE part 8 | spec sources and links; its B entry is stale (rcuc/3), see DESIGN §9/§13 |
| Terminology.md | → ARCHIVE part 9 | glossary |
| left-to-do.md, left-to-do-plan.md | deleted | stale (miccurve listed as a stub; ui wiring listed as Hazel's); every item is in ShortPlan or above |
| CtldOutline.md | deleted 2026-12-11 | content was in DESIGN §8/§12; its 16 real citations (src/ctl, tests) retargeted to DESIGN.md §8/§14/§6 first |
| OsOutline.md | deleted 2026-12-11 | content was in DESIGN §3; no real citations found anywhere in the codebase |
| Components.md | deleted 2026-12-11 | content was in DESIGN §2; its 3 real citations (os/VERIFY.md, os/config.txt, images/Schematic.svg) retargeted to DESIGN.md §2 first |
| os/VERIFY.md | kept | operator checklist with pasted hardware evidence; UI_PORT note fixed (now 8080, DESIGN §8) |
| setupGuide.md | kept | SD reflash runbook; step 6 fixed (UI_PORT is 8080) |
| os/kernel/RT-KERNEL-FALLBACK.md | Aaron's call, recommend keep | short fallback build notes |
