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
and has also left this file. Aaron's C10 ctld-side review closed 2026-11-28 and has
also left this file. Aaron's C11 ctld-side review closed 2026-11-28 and has also left
this file. Aaron's C12 ctld-side review closed 2026-11-28 and has also left this file.
Hazel's sides of C13, C14, C16, F1, F9, F10 (audiod, analyzerd) and F11 were
decided the same day and are in plan.md. Aaron's hardware-check parts of C16, F1 and F11,
plus F4, F14, H1, H3 and H4, were resolved on hardware on 2026-10-29/30 and have also left
this file -- their evidence is in [resolved_issues.md](resolved_issues.md). F13 was
resolved 2026-12-02 (`-O2` added to `CFLAGS`, `make test`/`asan`/`memcheck` reconfirmed
green) and has also left this file. F9's user-creation half was resolved the same day
(`os/sysusers.d/dspunit.conf`); its `[HW CHECK]` half stays open below. D1, D3 and
Aaron's stale-text items (old §6/§7) were rechecked 2026-12-02 against the current files
and found already fixed by earlier edits that never got reflected here -- removed below,
no new edit needed. Only the remaining open parts are listed below.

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
- **[Aaron]** **[HW CHECK] H2. What is the real output-path latency?** Left over from
  decision C3 (plan.md). Do the DAC→ADC loopback impulse measurement to replace the
  ≈6-8 ms planning range.

## 4. systemd units

- **[Aaron]** **F9. The `dspunit` service user. SOFT.** Decided (plan.md F9): all
  three daemons run as one system user, `dspunit`, not root. The units add the groups and
  limits.
  - **User creation: RESOLVED (2026-12-02).** `os/sysusers.d/dspunit.conf` creates it as a
    *system* user (`systemd-sysusers --dry-run` confirmed UID/GID 986, under 1000), no
    login shell (`/usr/sbin/nologin`), so logind's `RemoveIPC` never deletes the segments.
    `Makefile`'s `deploy` target now prints the install step
    (`cp .../sysusers.d/*.conf /etc/sysusers.d/` + `systemd-sysusers`) before
    `daemon-reload`/`enable --now`, so the user exists before any unit referencing
    `User=dspunit` starts.
  - **[HW CHECK] Still outstanding.** Once audiod runs: if it exits 22 because
    `pthread_setschedparam` fails with `EPERM` despite `LimitRTPRIO=80`, paste the kernel
    config's `CONFIG_RT_GROUP_SCHED` line.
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

## 7. Stale text that will mislead whoever implements this

- **[Hazel]** `images/dsp-architecture.png` needs re-exporting from `images/dsp-architecture.svg`
  -- three lines of its "clock source N is not valid" quirk note were updated 2026-10-29
  (now CONFIRMED on real hardware instead of inferred from kernel version; see
  Components.md/ProposedStructure.md §1/os/VERIFY.md). No SVG-rendering tool was available
  to do the re-export in that session.

## 8. By owner

- **Aaron:**
  - the unplug check in C13 (udev rule resolved 2026-10-30), C17 and F12;
  - H2;
  - the EPERM check (F9) and the ctld codes in F10.
