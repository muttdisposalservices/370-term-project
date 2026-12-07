# Left to do (as of 2026-12-06)

Cross-referenced against PROBLEM.md, ProposedStructure.md, discrepancies/issues.md,
discrepancies/ShortPlan.md, and the CS370 term project assignment. Target dates: Week 14
feature freeze + 48h soak start, Week 15 final submission (M5), Weeks 15-16 demo day (M6).

## Critical blocker

**RT kernel + full CPU isolation is unstable on hardware.** With the full `isolcpus=3
nohz_full=3 rcu_nocbs=3` set plus the UMC202HD attached, the Pi fails three different ways
(instant power-off, delayed power-off, gradual hang) non-deterministically. Stock kernel +
UMC202HD is rock solid; partial isolation configs are either untested long enough or
themselves cause a different hang. Leading theory is a power/thermal budget issue,
unconfirmed. `os/rt-tune.sh` hasn't been tried yet.

This has to be resolved (or a fallback config chosen and justified) before the 48-hour soak
can run, since the soak needs to run on the real deployed config.

## Aaron (hardware / ctld / systemd side)

- Demo evidence under systemd: sustained audiod run, EQ convergence in STATUS, and "EQ gains
  restored" after `systemctl restart analyzerd`.
- `coh: nan` evidence (raw log/record).
- F11: flip `audiod.service` from `Wants=` to `Requires=rt-tune.service`, or document why
  not.
- Add `bypass` to the METERS status block (unblocked, ready to implement) and verify
  `SET_BYPASS` behavior on the Pi.
- **`ctld` doesn't persist bypass/ceiling across restart** -- a real bug: `Restart=on-failure`
  silently resets user state while analyzerd does persist its EQ gains. Needs a decision:
  persist like storelog/eqstore, or document reset-to-default as intended.
- Build the `make soakcheck`/`soakfetch` targets -- currently just a stub, and the 48h soak
  can't be automated/verified without it.
- ui wiring: `nftables.conf` port, `ui.service` unit, `make deploy` rsync of `ui/`.
- Stale docs to fix: `OsOutline.md`, `os/VERIFY.md`, `setupGuide.md` still say `UI_PORT` is
  undecided (it's 8080); `CtldOutline.md` §7 wrongly says socket I/O isn't written; §3/§4
  still describe comp/gate params that were cut.
- Re-measure preamp gain (C17) on input 2 with the AT2020 -- current measurement (46.76 dB)
  falls short of the 50-60 dB spec; input 1 still unverified.
- Remaining issues.md items: C13 unplug/restart check, H2 loopback latency measurement, F12
  aarch64 sysroot (soft).
- Before demo day: get Hazel SSH access to the Pi set up with a real key (currently
  password-only).
- Minor nits: leftover commented-out line in `sock_server_reply`, WSL-only paths in
  `.vscode/c_cpp_properties.json`.

## Hazel (audiod / analyzerd / ui side)

- `analysis/miccurve.c` is still a stub (all zeros) -- needs the AT2020's real published
  response curve.
- Re-export `images/dsp-architecture.png` from the SVG (no SVG tool was available last
  time).
- Blocked on Aaron's ui wiring (`ui.service` unit) -- the ctld.sock permissions
  decision itself is resolved (`dspui` user, 0660 socket); see `CtldOutline.md` §7.
- Blocked on Aaron's soakcheck tooling: can't run the soak on the Pi.

## Milestone-level (what the course actually grades)

- **M3 checkpoint** is essentially done (both sensors through the real pipeline/storage on
  hardware, RT thread confirmed), but ui on the Pi is still outstanding.
- **M4 (feature freeze + 48h soak, Week 14)** can't start until: the RT-instability question
  is resolved, ui is wired up, bypass persistence is decided, and `make soakcheck`
  exists.
- **M5 deliverables not yet created**: `DESIGN.md` (ProposedStructure.md may need to be
  renamed/finalized into this), `EVALUATION.md`, and each partner's `REFLECTION.md`.
  `PROMPTLOG.md` and `CLAUDE.md` exist and are being maintained. Commit count (69) already
  clears the >=40 requirement.
- The soak log will need: timestamped startup, hourly heartbeats (liveness/RSS/counts -- the
  heartbeat code is in), an injected fault with visible detection/recovery (unplug test is
  the natural one, already partially rehearsed), and an orderly end state.

## Highest leverage next step

Resolve the RT/power instability first -- everything else (soak, ui, final demo config)
depends on knowing what kernel/isolation config is actually being shipped.
