# CS-370 Term Project Components and Connections List
## Core Component
Raspberry Pi 5 4GB
- 2.5 GHz quad-core processor with per-core 512KB L2 caches and a shared 2MB L3 cache
- LPDDR4X-4627 SDRAM
- 27W power, active cooled, 32GB microSD card

## Audio Interface
Behringer U-Phoria UMC202HD, USB 2.0, class-compliant. Decided over the earlier generic
"UMC202HD or equivalent" placeholder -- now the specific model, specs confirmed below.
- 2x combo XLR/TRS inputs, each with a MIDAS preamp, gain, line/instrument selector and
  pad, shared switchable +48V phantom: input 1 = line level (desk monitor out) = Source,
  input 2 = mic preamp (AT2020 condenser mic) = System. **+48V: ON** -- the AT2020 is a
  condenser and needs it. The phantom supply is shared across both inputs, but input 1's
  TRS tip/ring-to-sleeve measured ~0V with +48V on (confirmed 2026-12-03, ShortPlan.md), so
  the desk feed stays isolated as long as it enters on TRS, not XLR (phantom reaches only
  the XLR pins on this interface).
- 2x balanced 1/4" **TRS** line outputs (processed mono signal, duplicated to both) + a
  1/4" headphone jack. Not XLR connectors, but TRS carries the same balanced
  (tip/ring/sleeve = hot/cold/ground) signal XLR does -- a TRS->XLR adapter cable keeps
  the connection balanced, it's a connector swap, not a noise-rejection compromise.
- Sample rate 44.1-192 kHz, including the 96 kHz target in images/dsp-architecture.svg -- no
  rate-cascade numbers change from what's already in that diagram.
- Enumerates under Linux's stock snd-usb-audio driver -- no vendor driver, no
  device-tree overlay. Known quirk: a one-time "clock source N is not valid" dmesg
  message at USB probe, fixed upstream via an implicit-feedback-mode quirk (merged for
  the UMC 202/204/404 HD series around kernel 5.19+). **CONFIRMED on real hardware
  (2026-10-29):** forced a fresh USB probe (unplug/replug while watching `dmesg`) on
  `linux-image-rpi-v8-rt` 6.18.50+rpt-rpi-v8-rt -- the message does not appear at all,
  not just absent from a stale buffer. No longer an inference from kernel version alone.
- Bus-powered over USB; +48V phantom for the AT2020 draws extra current on top of that
  (see VERIFY current draw, below).

## Connections
- Desk monitor out -> interface input 1, **TRS, not XLR** (line level; TRS keeps it
  isolated from +48V phantom, confirmed 2026-12-03).
- AT2020 condenser mic -> interface input 2 (XLR, +48V phantom ON, preamp gain set on the
  interface's own front-panel knob).
- Interface USB port -> Pi 5 USB port.
- Interface balanced TRS outputs L/R -> TRS->XLR adapter cables -> PA / speakers.

## Power
- Pi 5 USB-C PSU, official 27W/5.1V, integrated (non-detachable) cable, plugged into a
  wall outlet.
- **CONFIRMED (2026-12-04): the interface's USB bus draw doesn't fit the Pi's power
  budget under full system load.** With `audiod`, `analyzerd` and `ctld` all running
  together under systemd for the first time (more sustained CPU load, and so more active
  cooling, than any earlier single-daemon testing), the Pi repeatedly browned out and
  rebooted (fan spin-up, LED behavior consistent with undervoltage) whenever the UMC202HD
  was attached. Isolated step by step: turning +48V phantom off made it less frequent but
  did not fix it; unplugging the UMC202HD entirely made the Pi fully stable with nothing
  else attached. Earlier, lighter-load sessions with the UMC202HD attached never showed
  this -- the budget was only ever marginal, and today's heavier combined load is what
  finally exceeded it.
  - **Next step (not yet done):** move the UMC202HD onto a powered USB hub instead of the
    Pi's own USB bus, exactly the fallback this section already anticipated. Needed
    before the full closed-loop demo can run reliably.

## Removed from the custom-board design
THAT1512SO8-U, THAT1246SO8-U, PCM1808PW, PCM5102APW, DRV134PA x2, Abracon ACHL-24.576MHZ-EK, Traco TMR 0522, MCP1700-3.3 -- all folded into the off-the-shelf interface above.