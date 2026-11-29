# Open issues (condensed 2026-10-28)

This file lists only the issues that still need addressing. Related files:
- [resolved_issues.md](resolved_issues.md): sections A, B and E, which are fixed, and the
  original text of C1-C7, which are decided.
- [plan.md](plan.md): the C1-C7 decisions, written as work items.

Legend:
- **Owner tags** follow CLAUDE.md's Ownership section:
  - **[Hazel]** owns audiod, analyzerd, ui and tools.
  - **[Aaron]** has the hardware, owns the Makefile, ctld, os/ and systemd/.
  - **[Hazel; HW: Aaron]**: Hazel owns the code or decision; Aaron does the check on the
    unit.
  - Doc owners (set 2026-10-28):
    - rework.md is Aaron's.
    - Terminology.md and images/dsp-architecture.svg/.png are Hazel's, though both have
      been edited jointly.
    - images/Schematic.svg is the hardware wiring diagram, so Aaron's.
    - Items in ProposedStructure.md are assigned by the component they describe.
- **[HW CHECK]:** the item is neither decided nor addressed, and settling it depends on a
  check on the real Pi 5 + UMC202HD. Paste the evidence (dmesg, /proc output, a capture)
  under the item, per CLAUDE.md.
- **HARD:** code can't be written correctly, or can't pass `make test`/`make asan`, until
  this is decided.
- **SOFT:** work can start, but this must be decided before the component is done.
- **PROPOSED:** a recommendation only. It isn't decided.

F8 was decided by C12 and is now in plan.md. C15, F2, F5, F6, F7 and D2 were settled
on 2026-10-29 and have left this file. Aaron's C8 ctld-side review closed 2026-11-28
and has also left this file. Hazel's sides of C13, C14, C16, F1, F9, F10 (audiod, analyzerd) and F11 were
decided the same day and are in plan.md. Aaron's hardware-check parts of C16, F1 and F11,
plus F4, F14, H1, H3 and H4, were resolved on hardware on 2026-10-29/30 and have also left
this file -- their evidence is in [resolved_issues.md](resolved_issues.md). Only the
remaining open parts are listed below.

IDs are kept from the earlier version (C8-C17, D1-D4, F1-F12; F3 became H1-H4) so
references elsewhere still work. `:NN` references are to ProposedStructure.md unless
another file is named. They were written against earlier versions of the files, so they
may have drifted.

---

## 1. The shared shm contract (HARD, blocks audiod, analyzerd and ctld)

Nothing defines the byte layout, magic/version or creator of any of the four segments
(ring, coeff block, param block, status block). CtldOutline.md §5 says this has to be
settled jointly. Each item below is owned by the side that writes or creates the segment;
the other side reviews.

- **[Aaron]** **C10. Review the seqlock for the status block.** It's decided and
  implemented (see [resolved_issues.md](resolved_issues.md) C10). From the ctld side:
  - Review `src/common/seqlock.h` and the shared `tests/test_seqlock.c`.
  - Confirm ctld can live with the reader contract:
    - on `-EAGAIN` from `seqlock_read`, skip that 20 Hz tick;
    - on `-ESTALE` (audiod restarted), reset any deltas and read again;
    - treat a persistent `-EAGAIN` or a stalled heartbeat as audiod down.
  - **New 2026-10-29: review the payload,** `struct status_block` in
    `src/common/status.h` and the shared `tests/test_status.c`. Confirm ctld can live
    with:
    - the field meanings, including that a zeroed block (heartbeat 0, `meter_window` 0)
      means nothing has been written yet;
    - linear units: peaks in full scale 1, `gain_min` in [0, 1]. ctld does the dB
      conversion;
    - meters that cover the last two 50 ms windows, with `meter_window` there to detect
      a skipped or repeated window;
    - separate `rejected_coeff` and `rejected_param` counts.
  - soakcheck reads status through ctld's socket, not shm, so ctld's "query current
    meters/status" request has to serve it. CtldOutline.md and the Makefile's soakcheck
    comment ("a status-block reader") should say so.
- **[Aaron]** **C11. Review the startup mute gate from the ctld side.** It's decided (see
  [resolved_issues.md](resolved_issues.md) C11 and plan.md C11). audiod stays muted until
  ctld has published one valid param block since audiod started. Confirm ctld can live
  with:
  - republishing its full param state after every `-ESTALE` reattach, not only on change,
    since that is what unmutes a restarted audiod;
  - the output staying muted while ctld is down;
  - serving `mute_state`/`mute_reason` from the status block in its meters/status reply.

  CtldOutline.md should say all three.
  - **Param-block layout: DECIDED and implemented (2026-10-29).** C11's shared tests
    require that a zeroed block is rejected. A zeroed coeff block fails audiod's
    validation because of its all-zero numerators (`src/common/biquad.c`); a zeroed
    **param** block had nothing like that (0 dBFS is a valid, full-scale ceiling, and
    bypass 0 is a valid state), so the layout needed a field that a zeroed slot can't
    satisfy.
    - `struct param_block` (`src/common/param.{h,c}`, tested in `tests/test_param.c`):
      `magic`, `version`, `bypass` (0/1), an explicit `_reserved` pad (keeps
      `ceiling_dbfs` 8-byte aligned with no compiler-inserted padding), `ceiling_dbfs`.
      24 B, size-asserted, no implicit padding -- same style as `struct status_block`.
    - `param_valid()` checks `magic == PARAM_MAGIC && version == PARAM_VERSION`
      *before* the field-level checks (bypass in {0,1}, `limiter_ceiling_valid`), so a
      zeroed `tbuf` slot (`magic == 0`) is rejected regardless of what the other fields
      happen to contain.
    - Only carries `bypass` + `ceiling_dbfs`, not a preset id: presets are ctld's own
      concept and resolve to these concrete values before publishing, so audiod never
      needs to know which preset was active.
    - `param_default()` gives audiod's compiled-in default (bypass off, -6 dBFS), same
      role as `eq_flat()` for the coeff block.
    - Calling `param_valid()` on receipt is audiod's job (plan.md C11); ctld's own
      publisher just needs to fill every field, including magic/version, on every
      publish -- starting from `param_default()` and overwriting `bypass`/
      `ceiling_dbfs` gives that for free.
- **[Aaron]** **C12. Review the segment lifecycle from the ctld side.** It's decided and
  implemented (see [resolved_issues.md](resolved_issues.md) C12). audiod is the only
  creator; ctld and analyzerd only attach. Review `src/common/shm.h` and the shared
  `tests/test_shm.c`, and confirm ctld can live with:
  - attaching with `shm_seg_attach` (read-only for status, RW for the param block), and
    never creating a segment;
  - never exiting over shm state: send `READY=1`, then retry attach every 100 ms while
    sending `WATCHDOG=1` (`-ENOENT`, `-EPROTO` and `-EAGAIN` mean audiod hasn't made the
    segment yet);
  - after `SHM_STALL_MS` (proposed 1 s) of a stalled heartbeat or persistent `-EAGAIN`,
    calling `shm_seg_replaced` at most once a second, and attaching by name again if it
    returns 1.

  CtldOutline.md §9 still lists "corrupt shm" as an unrecoverable exit and should say the
  above instead.

## 2. audiod

- **[Aaron]** **C13. The udev rule for the UMC202HD.** The systemd half is decided
  (plan.md C13): audiod.service is `BindsTo=`, `After=` and `WantedBy=dev-umc202hd.device`.
  - **Udev rule: RESOLVED (2026-10-30).** `lsusb`: `1397:0507 BEHRINGER International
    GmbH UMC202HD 192k`. Rule at `os/udev/rules.d/99-umc202hd.rules`:
    `SUBSYSTEM=="sound", KERNEL=="card*", ATTRS{idVendor}=="1397", ATTRS{idProduct}=="0507",
    TAG+="systemd", ENV{SYSTEMD_ALIAS}="/dev/umc202hd"`. `Makefile` `deploy` installs it
    and reloads/triggers udev.
  - **[HW CHECK] Still outstanding, blocked on `systemd/audiod.service` (doesn't exist
    yet).** Once audiod runs, unplug the UMC202HD and paste the journal. It should show
    whether a restart after exit 10 is dropped (the bound device is inactive), and that
    the restart doesn't count toward `StartLimitBurst`.
- **[Aaron]** **[HW CHECK] C14. Does the UMC202HD pop when its OUT stream stops?** The
  code side is decided (plan.md C14):
  - `stop_threshold` = buffer size, set explicitly;
  - `start_threshold` = boundary;
  - a watchdog-thread stall exit.

  Record the analog output (scope, or a recording on another device) while an
  `aplay -D hw:<card>` of silence is stopped, once with Ctrl-C and once with `kill -9`.
  If it pops, Hazel switches playback to free-running silence fill (plan.md C14).
- **[Aaron]** **[HW CHECK] H2. What is the real output-path latency?** Left over from
  decision C3 (plan.md). Do the DAC→ADC loopback impulse measurement to replace the
  ≈6-8 ms planning range.
- **[Aaron]** **F13. Every build is unoptimised (`-O0`). SOFT.** (Makefile; it affects
  audiod's RT loop, which is Hazel's.)
  - `CFLAGS` (Makefile:31) has `-g` but no `-O` level, so native, cross and asan builds
    all compile at GCC's default, `-O0`.
  - audiod's RT loop runs every 0.5 ms on core 3: 19 float64 biquads, the limiter, a ring
    push and the status seqlock write. At `-O0` nothing is inlined or vectorised, and
    locals are spilled to the stack. That spends period budget the design doesn't account
    for, and it can cause soak xruns that come from the build, not the design.
  - Some `-Werror` warnings (e.g. `-Wmaybe-uninitialized`) only fire with optimisation
    on. Code that passes now may stop building once `-O` is added, so it's cheaper to
    switch early.
  - **PROPOSED:** add `-O2` to `CFLAGS` (keep `-g`), so tests run the same code generation
    the Pi does. No `-ffast-math`, because the biquads and limiter depend on IEEE
    behaviour. After the change, Hazel re-runs `make test`, `make asan` and
    `make memcheck`.

## 4. systemd units

- **[Aaron]** **F9. Create the `dspunit` service user. SOFT.** Decided (plan.md F9): all
  three daemons run as one system user, `dspunit`, not root. The units add the groups and
  limits.
  - Create it in os/ as a *system* user (UID below 1000, no login shell), so logind's
    `RemoveIPC` never deletes the segments. A `sysusers.d` fragment would keep it
    versioned.
  - **[HW CHECK]** Once audiod runs: if it exits 22 because `pthread_setschedparam` fails
    with `EPERM` despite `LimitRTPRIO=80`, paste the kernel config's
    `CONFIG_RT_GROUP_SCHED` line.
- **[Aaron]** **F10. Exit codes for ctld. SOFT.** audiod's and analyzerd's tables are
  decided (plan.md F10, ProposedStructure.md §5). The scheme is 1 internal, 10-19
  restart, 20-29 config errors listed in `RestartPreventExitStatus`, and a code shared
  between daemons means the same thing. Still needed, in the same scheme: ctld's codes.
  - analyzerd exits 21 on `-EACCES`/`-EPERM` from `shm_seg_attach`: a permission error
    is config, not shm state. ctld probably wants the same, which narrows the "never
    exiting over shm state" bullet in C12 above.
- **[Aaron]** **F12. `make deploy` can't ship the daemons yet. SOFT.**
  - There's no aarch64 sysroot for `-lasound`/`-lsystemd` (Makefile:27).
  - Makefile:247 enables `ctld` and `rt-tune.service`, neither of which exists yet.
  - Until the sysroot exists, build natively on the Pi.

## 5. Hardware

- **[Aaron]** **[HW CHECK] C17. The preamp gain range is unconfirmed.** §7.1 and dsp:219
  need 50-60 dB of gain. Behringer doesn't publish a knob-range spec for the UMC202HD.
  - **Partial measurement, Input 2 only (2026-10-30):** XLR mic, +48V, ambient room noise
    as the test signal, knob full CCW vs full CW, 3s captures: -80.60 dBFS RMS at min,
    -33.84 dBFS RMS at max. Range: 46.76 dB -- short of the 50-60 dB needed.
  - Input 1 could not be verified -- repeated attempts gave no measurable change between
    min and max gain even after confirming the knob affects the live meter, unresolved.
  - Still open: Input 1 unverified, and 46.76 dB on Input 2 doesn't meet the spec as
    measured.

## 6. Minor (doc fixes, re-checked 2026-10-28: all still present)

- **[Aaron]** **D1. Text overlap in the schematic.** (Schematic.svg is the hardware wiring
  diagram.) Schematic.svg:81 places the "TRS->XLR adapter cables" text at y=460, which is
  the bottom edge of both output boxes (400+60). The text overlaps the box borders.
- **[Aaron]** **D3. The audio path works without the mic.**
  rework.md:30 says "nothing here works if either sensor is missing data". Without the
  mic, only the analyzer freezes (§4 gate).

## 7. Stale text that will mislead whoever implements this

- **[Hazel]** `images/dsp-architecture.png` needs re-exporting from `images/dsp-architecture.svg`
  -- three lines of its "clock source N is not valid" quirk note were updated 2026-10-29
  (now CONFIRMED on real hardware instead of inferred from kernel version; see
  Components.md/ProposedStructure.md §1/os/VERIFY.md). No SVG-rendering tool was available
  to do the re-export in that session.
- **[Aaron]** CtldOutline.md §2 still lists "fold ctld into the UI" as open. That was
  settled by B12 (resolved_issues.md).
- **[Aaron]** ProposedStructure.md:67 says "~0.67 ms period", which should now be 0.5 ms.
  It's in the §2 RT-kernel/cyclictest bullet, which is os/ work.
- **[Aaron]** rework.md §1 (:20) still names `nrpacks` as the period constraint, but C3
  says it was removed in Linux 3.13. The real limit is snd-usb-audio's minimum period
  (`snd_pcm_hw_params_get_period_size_min`).
- Several files cite "issues.md C2/C6/C7". Those entries now live in plan.md:
  - **[Aaron]** Makefile:257 (C7);
  - **[Aaron]** os/VERIFY.md:30, 33 (C6, C7);
  - **[Aaron]** os/rt-tune.sh:8, 31 (C6);
  - **[Aaron]** rework.md:9, 20 (C6, C2).

## 8. By owner

- **Aaron:**
  - the unplug check in C13 (udev rule resolved 2026-10-30), C17, F12 and F13;
  - H2;
  - the hardware check for C14;
  - creating the service user and the EPERM check (F9), and the ctld codes in F10;
  - D1 and D3;
  - the stale text in CtldOutline.md, ProposedStructure.md:67, rework.md (`nrpacks`
    wording and its C2/C6 references), the Makefile and os/;
  - review of C10, C11 and C12 from the ctld side.
