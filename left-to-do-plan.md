# Left-to-do plan (as of 2026-12-06)

Ordered plan derived from `left-to-do.md`, sequenced by dependency rather than by
owner. Phases that have no dependency on each other are meant to run in parallel.

## Phase 0 -- Unblock everything (critical path)

1. **Resolve RT kernel/power instability** (Aaron, hardware). Try `os/rt-tune.sh`
   (untried so far). Test partial isolation configs. Capture real evidence (dmesg,
   power/thermal readings) for each failure mode (instant power-off, delayed
   power-off, gradual hang). Decide on the shipped config, or document a
   justified fallback. Nothing else on the critical path proceeds confidently
   until this is settled.

   (The ctld.sock permissions decision that used to sit here is resolved --
   `dspui` user, group-shared 0660 socket -- and documented in `CtldOutline.md`
   §7, not restated here.)

## Phase 1 -- Unblock Hazel + close daemon-state bugs

2. **Bypass persistence decision** (Aaron). Decide persist-like-storelog/eqstore
   vs. document reset-as-intended, then implement accordingly.
3. **Add `bypass` to the METERS status block** (Aaron). Unblocked, ready now.
   Verify `SET_BYPASS` behavior on the Pi.
4. **UI wiring** (Hazel, already unblocked -- the ctld.sock decision is
   resolved): `nftables.conf` port, `ui.service` unit (`User=dspui` per
   `CtldOutline.md` §7), `make deploy` rsync of `ui/`.
5. **F11**: flip `audiod.service` from `Wants=` to `Requires=rt-tune.service`, or
   document why not. Depends on step 1's outcome -- only makes sense once the
   rt-tune story is settled.

## Phase 2 -- Soak infrastructure (gates M4)

6. **Build `make soakcheck`/`soakfetch` targets** (Aaron). Currently a stub;
   required before the 48h soak can run or be verified.
7. Confirm soak log contents: timestamped startup, hourly heartbeats, an injected
   fault (unplug test -- already partially rehearsed) with visible
   detection/recovery, and an orderly end state.

## Phase 3 -- Remaining correctness/evidence items (parallel with Phases 1-2)

8. Demo evidence capture (Aaron): sustained audiod run, EQ convergence in
   STATUS, "EQ gains restored" after `systemctl restart analyzerd`, `coh: nan`
   raw log/record evidence.
9. Remaining `issues.md` items: C13 unplug/restart check, H2 loopback latency
   measurement, F12 aarch64 sysroot (soft -- lowest priority of the three).
10. Preamp gain re-measurement (C17): re-verify input 2 with the AT2020
    (46.76 dB currently falls short of the 50-60 dB spec); verify input 1
    (currently unverified).
11. Hazel: fill in `analysis/miccurve.c` with the AT2020's real published
    response curve (currently stubbed to all zeros).

## Phase 4 -- Cleanup (low risk, no blockers, do whenever convenient)

12. Stale docs: fix `OsOutline.md`, `os/VERIFY.md`, `setupGuide.md` (`UI_PORT`
    is 8080, not undecided); fix `CtldOutline.md` §7's "socket I/O itself...
    is not yet written" line (it has been since 2026-12; the ctld.sock
    permissions paragraph added under §7 is already current, this is just
    the older sentence above it) and §3/§4 (drop the comp/gate params that
    were cut).
13. Re-export `images/dsp-architecture.png` from the SVG (Hazel).
14. Minor nits: remove leftover commented-out line in `sock_server_reply`;
    remove WSL-only paths from `.vscode/c_cpp_properties.json`.
15. Set up Hazel's SSH access to the Pi with a real key (currently
    password-only) -- before demo day.

## Phase 5 -- Run the soak (M4)

16. Once Phases 0-2 are complete: run the 48-hour soak on the actual shipped
    config, collecting the log per step 7.

## Phase 6 -- M5 deliverables

17. Write `DESIGN.md` (finalize/rename from `ProposedStructure.md`).
18. Write `EVALUATION.md` -- depends on soak results from Phase 5.
19. Each partner writes their own `REFLECTION.md`.
20. `PROMPTLOG.md`/`CLAUDE.md` are already being maintained -- no action needed.

## Why this order

Phase 0's remaining item is the one true hardware blocker: the soak can't run
until the kernel/isolation config is settled. ctld.sock is no longer a second
blocker there -- that decision is made and lives in `CtldOutline.md` §7, so UI
wiring in Phase 1 is free to proceed now rather than waiting. Phase 3 is
independent evidence/measurement work that can fill time while Phase 0 is in
progress. Phase 4 is zero-risk and can be done opportunistically at any point.
Phase 5 (the soak) cannot structurally start until Phases 0-2 are done. Phase 6
is last because `EVALUATION.md` needs real soak data.
