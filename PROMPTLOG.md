# CS-370 Promptlog/Devlog
## 10/16 [Hazel]
- Pointed Claude to component list, problem file, and CLAUDE rules. Asked for a walkthrough of the OS structure to be implemented.
- Asked about process naming convention clarifications, context on when proposed analyzer process switches buffers, full-system delay to compensate for latency, and audio/analyzer process restarts on failure. Clarified gaps regarding power supplies and dynamic vs. condenser requirement.
- Decided to use duplicate-mono stereo out due to single-ADC setup; adding a second input would allow for stereo in/out in a later model.
- Logged proposed structure in ProposedStructure.md.

## 10/23 [Hazel]
- Pointed Claude to proposed structure and asked for a walkthrough of the OS configuration. Discovered that the Pi doesn't have a native real-time kernel, so I pointed it to a copy-paste of a blog post and let it Google stuff. Took the usage hit for the sake of understanding how to implement PREEMPT_RT, since the forum website are godawful on the eyes and the information was nested multiple references deep. Decided to install an experimental RT build which people have had neutral-to-positive experiences with. For low-latency GPIO, the experimental risk is worth it.
- Update the firewall to accept LAN key-only SSH for deploy and port inputs only with no outbound traffic. Fumbled the first iteration because I misunderstood the header.
- Also directed away from PROMPTLOG. None of its business.
- Proposed structure updates now include data regarding expected latency with respect to sample rate and frame periods. Additionally, RBP OS stuff was included in the proposed repo to prevent updating RBP stuff on the Pi itself.
- Included tests specifically to ensure real-time kernel usage, plus proper watchdog monitoring.
- Updated repo.

## 10/26 [Hazel]
- Pointed Claude to proposed structure and asked for help making an architecture diagram. Clarified specific rates, buffer quantities, and EQ specifications. Clarified diagram type (also to exclude the section 3.2 bit from the sample diagram lol) and pushed to include a legend. Moving to failure-mode table.
- Updated ownership in CLAUDE.md.

## 10/26 [Aaron]
- Pointed Claude at Components.md, ProposedStructure.md, and PROBLEM.md and asked for a proposed wiring schematic. Had it draft Schematic.svg as an ASCII-block-diagram-turned-SVG, then asked for an image with an accompanying explanation.

## 10/27 [Aaron]
- Came back to Schematic.svg and asked how it should change to match dsp-architecture.svg. Had Claude add numeric I2S values (BCK/LRCK/slot width), fix a self-contradiction on THAT1512's supply rail, add a teal "agreed/resolved" convention with a legend, and drop a dangling reference to a nonexistent Schematic.md.
- Walked through the analog front end in detail: got a concrete pad/clamp network between THAT1246 and PCM1808 (values for C1/R1/R2/R3/C2/D1/D2), then PCM1808-to-Pi I2S pinout, before realizing most of that complexity was avoidable.
- Asked straight out whether there's a simpler structure for the whole front end. Claude's answer: swap the entire custom analog/converter board for an off-the-shelf USB audio interface — one box replaces THAT1246, THAT1512, both PCM converters, the oscillator, and the Traco/MCP1700 power rails, with everything downstream (ring buffer, triple buffers, analyzerd, ctld, systemd) untouched. Took that option and had Schematic.svg, Components.md, and dsp-architecture.svg rewritten around it (USB audio interface box, xHCI IRQ instead of I2S DMA, software mute instead of GPIO XSMT).
- Picked the Behringer UM2 as the actual part, but a mechanism-count/sensor-cooperation sanity check against the assignment rubric surfaced real gaps: UM2 has only one combo input (not two) and unbalanced RCA outs with no XLR, undercutting the project's own noise-rejection pitch. Logged both Q&A rounds into rework.md.
- Weighed RCA->XLR adapter cables vs. a passive DI box (~$35-65) for the output leg, then pivoted to the Behringer UMC202HD instead once Claude flagged it as a near-exact match for the original two-XLR-input, balanced-TRS-output design at the same ~96kHz target. Declined a GPIO mute relay add-on (~$7-18) in favor of keeping mute software-only. Had Components.md, both SVGs, ProposedStructure.md, and rework.md all brought in line with the UMC202HD.

## 10/28 [Hazel]
- Came back to figure out what changed after Aaron redirected the project to using an external audio interface. Pointed Claude at the repo to analyze for discrepancies between multiple design documents. Put discovered problems in discrepancies/issues.md.

## 10/28 [Aaron]
- Had Claude draft a Makefile plan against Problem.md and an old HW2 reference Makefile, talked through four decisions in depth (copy-only deploy, a dependency-free custom test runner over Check/cmocka, scaffolding the empty src/ tree now, dropping dts/ since the UMC202HD needs no device-tree overlay), then had it implement the Makefile, test.h, .gitignore, and skeleton directories and smoke-test all targets through WSL. Committed as the skeleton/Makefile pass.
- Checked whether the Makefile still needed "nesting" per CLAUDE.md — it already was, from the prior commit.
- Had Claude draft CtldOutline.md: ctld's module breakdown, its shared src/common/ contracts with Hazel's side, a persistence note tying to the unclaimed mechanism-D gap, a socket protocol sketch, and supervision behavior.
- Resolved several of Hazel's lettered discrepancy-tracker issues (A, B, E, part of C, then C5-C7) and partially fixed `make deploy`, mostly as direct edits rather than long Claude dialogue in these transcripts.

## 10/28-29 [Hazel]
- Pushed Claude to look through the current version of issues.md for anything preventing work on audiod/analyzerd/systemd. Updated issues.md to reflect Aaron's recent resolutions. Created new resolved_issues.md and plan.md files to track problem fixes, current problems, and active decisions. Added tags to each task for myself and Aaron's sakes.
- Started working on shm contract. Began with the triple-buffer release protocol for audiod/analyzerd. Opted for triple-buffer for audiod/analyzerd; each owns one slot with one guaranteed free slot. Added common/tbuf.c, ".h and tests/test_tbuf.c. make build, test, deploy, asan pass, but there's a C++ library issue. tests for:
--bad arguments and a bad header;
--publish and poll, including a newer publish replacing an unread one;
--10,000 random interleavings, checking each side always holds a different slot and that a restarted producer recovers its slot;
--attach returning -EAGAIN when it catches audiod mid-swap, and -ESTALE after audiod re-initialises;
--a two-process test with 20,000 publishes over a shared mapping that checks no read is ever half-written.
Pushing to repo.
- Moved on to SPSC ring implementation to manage partial production/reading issues. Updated docs after other tests + ring stability test pass. Pushing to repo.
- Pointed Claude to stale text entry of issues.md to prevent miscomm. Just edited ring details to let Aaron handle his own data.

## 10/29 [Hazel]
- Asked for walkthrough and draft of src/common seqlock for audiod>ctld status block. Gave soakcheck access to status block through ctld socket, so soakcheck isn't a seqlock reader. Did not update the status block payload struct. Seqlock used for single writer/many reader config. Implemented with tests, and stress test confirms the seqlock prevents torn reads (removed seqlock + retest > fail after with seqlock > pass). If writer dies, readers get -EAGAIN and watchdog notifies systemd. Updated docs.
- Claude pointed out a potential race condition where the reader's memcpy outruns the writer's update, but the seqlock prevents torn reads, so that fence should be sufficient, since readers will often outpace the writer without issue by design.
- Claude did point out that Makefile has a flag which would cause audiod's RT to not be very RT (unoptimized because of a missing -O); flagged in issues.md for Aaron. Committed.
- Moved into startup defaults with the following preferences: flat EQ, default limiter, muted output until safe settings measured and applied to prevent pops. In my experience as an audio engineer, this is the best way to go, since people LOVE turning speakers on after processors, so this could maybe prevent a DC pop? audiod will self-check its audio and unmute when ctld wakes and responds. Compiled-in limiter setting is -6 dBfs to prevent loud output without being way too heavy. Just implementing docs now until EQ biquads and limiting is programmed. Status blocks will include mute status and reason so ctld/ui can understand why mutes happen. On audiod restart, re-init, producers get -ESTALE, audiod reattaches shm, and republishes current state. To handle audiod hanging, added a separate watchdog thread and threshold. Tests pass, committing.
- Moved onto shm crash loop issue. Decided audiod restarts flat instead of on last good coeffs because of tbuf_init zeroing the buffer. For invalid existing segments, audiod detaches/recreates as the only shm manager. Added tests, verified, updated docs, committed.
- Moved on to audiod. daemons run as one user, audiod's watchdog logs and exits w/code 12 on audiod RT stall. RT loop spins then polls. Decided that rt-tune service Wants instead of Requires analysis for the time being until Aaron handles rt-tune.sh fails. Updated documentation to reflect these changes before moving on to code implementations. Update docs and commit.
- Asked if using an existing FFT library would violate "graded intelligence" in the spirit of no LLMs, not no math. Decided on a custom iterative radix-2 FFT. Drafted implementation and tests. Tests with a flipped "twiddle" sign (FFT jargon D:) show fails while correct signage passes and asan/valgrind pass, so this is good to commit with doc updates.
- Updated scheduling to SCHED_OTHER on core 2, and it tries a niceness level before RT classes.
- Asked for help determining analyzerd's exit codes: 0 on clean stop, 1 on internal error, 21 on shared memory permission error. Updated docs.
- Pushed ProposedStructure against dsp-architecture to get a revised diagram. Also update the single-threaded daemons in Proposed Structure to be SCHED_OTHER. This was my last listed issue possible before Aaron handles F14, so I can move to more verification and implementation. Committing.
- Pointed to plan.md to see what I can start on now before Aaron's checks finish. Started on src/common functions and tests (conversions, biquads and limiter, block validation and mute gate, stall check, F1 boundary prediction). Decided to reject zero-numerator coefficient blocks to prevent fresh coeffs from being validated, mapped +- inf to 0, set a fixed 50ms release until ctld is able to handle it as a parameter, and a 250ms self-check to avoid low frequencies from looking like DC to a short window.
- Walked through the pcmfmt. Implemented PCM format with tests. Tests checked with invalid constructions, and the correct tests work while broken ones are caught. test, asan, memcheck pass, so committing.
- Implemented EQ biquad with tests. from and to parameters included at start/end respectively for exactness. Tests work and fail for broken copies. test, asan, memcheck pass; committing.
- Asked for a walkthrough of the limiter, and implemented it with tests. It will not be able to be switched off by ctld, but its status block should contain more details due to ctld's 20 Hz reading. Found a rounding issue with x*(c/x) being rounded to be > c in ~13/10000000 inputs, so the limiter file was edited. Tests now have good coverage, pass normally, and fail on broken limiters. Committing. Moving to mute gate.
- Asked for a walkthrough for the mute gate. If audiod is self-checking and ctld isn't awake, then audiod rechecks itself every window. Also kept the low-frequency window rule. Implemented tests pass under test, asan, and memcheck and fail on mutation. Updated plan.
- For the stall check, decided to arm on first change instead of first call. That way, unsettled core functions don't trip the stall monitor leading to a mute. Implemented tests pass normally and fail on mutations. Updated plan, moving on to pacing for the time-gated poll.
- Walked through the pacing. Because arm64 may have ioctl, the pacer loops for a bit before polling to estimate that lock time. This component allows for time reanchoring between monotonic and audio clocks, late detection, catchup, packet-size hardware pointer movement, and management of interrupt request jitter. Implemented with tests. make test, asan, memcheck pass normally and fail after mutation. Updated docs, committing.
- Moved into parameter-block struct to unblock Aaron. Decided on a window + counter to give ctld transient references and two counters for EQ coeffs and ctld params to accept/reject independently. Tests, asan, memcheck pass. Updated docs, committing.

## 10/29 [Aaron]
- Merged in Hazel's upstream changes after the repo "got weird" on pull, resolving conflicts across two merge commits to land her PCM-formatting and biquad work alongside the skeleton/Makefile work from 10/28.

## 11/28 [Aaron]
- Quick housekeeping session: asked Claude for the loopback-test cable spec, then had it audit issues.md against its own "open issues only" header — found nine items still listed as open despite being marked RESOLVED with evidence (C16, F1, H1, H3, H4, F14, F4, F11, and a stale-text entry). Moved all nine into resolved_issues.md and trimmed issues.md down to genuinely open work. Asked for a filtered view of what's left under my name excluding hardware-only checks (F9's user creation, F10's exit codes, F12's deploy blocker, F13's -O2, plus several stale doc references) and started on the stale-text fixes.

# 11/29 [Hazel]
- Pushed Claude to help me set up my SSH to work with the repo again. Can finally push/pull. Could not at all previously.

# 12/1 [Hazel]
- Pushed Claude against M3 to establish an immediate plan. Decided sensor data disk storage routes to analyzerd log. Wrote plan to HazelTempPlan.md.
- Asked for audiod main.c structure given constraints listed elsewhere. Most of the actual logic is already written and tested, so I can move to connecting it. Decided to keep the DSP processing chain in audiod main.c for smaller diff and unit test focus. Added shm ring shapes and audiod exit header. Added main.c, which was a big write, but most of the logic existed and was tested elsewhere: config, RT thread (publish, lock, error handling, parameter fetching), main startup (shm setup + coordination, PCM/DSP startup), watchdog loop, main. Currently, make, test, and valgrind pass given current repo state. Segment continuity between fails works. Updated temp plan and moved to write tests.
- Added tests for shm ring shape expected/actuals, shm restart, and audiod exit. New tests, asan, valgrind pass. Committing.
- Asked for walkthrough of storage/logging. Decided to direct storage to src/common, quarantine full-max-size record corruptions and truncate smaller tears, and 1Hz logging vs. 11.7 logs/second.
-- storelog header
-- storelog implementation: get/puts, scan for fail, open/write to/close storelog, quarantine corruption, recovery
-- tests
-- storelog_dump for demo/debug
- make fails predictably, test/asan/memcheck pass; updating docs and committing.
- Asked for a walkthrough of GCC-PHAT and analyzerd main.c. Decided on smoothed-spectra hop delay estimation for better real-world noise performance and coherence. Also defined exit behavior when --log-dir and $STATE_DIRECTORY both not set, although this will be set for demo + soakcheck.
- Added:
-- analyzerd_exit header which mimics audiod exit header
-- gccphat header and code to estimate, initialize, free (when safely initialized), reset, and update
-- analysis summary header and code for logging payload
-- analysis main.c mimicking audiod main
-- tests (had to refine and add a test to catch fractional hop sign flips)
- Updated storelog dump
- Test, asan, memcheck + dummy audiod pipeline check pass. Committing.
- Pushed against full repo to find any responsibilities I should handle now. Checkpoint code is done, but added a little live-view --follow helper for storage log printing for the demo. Next steps are hardware verification and D4. Also added a note about our SSH key being publicly committed to the repo. build/test/asan/memcheck pass, committing before condensing docs and images.
- Pushed against plan documents to start condensing info and shrinking overall repo size. Will also push against images to make sure they're up to date.

# 12/2 [Hazel]
- Asked for walkthrough of transfer function smoothing and how this would impact high-delay coherence management. Decided H(f) biquad layout to be 100-8kHz and waited on updating logging payload until after EQ solving for smaller diff + project chunk. Wrote transfer function xfer header and implementation + tests. Updated analysis main.c. Updated docs. Make, tests, asan, memcheck pass. Committed.
- Moved on to the EQ solver. Rerouted audiod EQ processing, provided mic model, and noted a status block struct update for Aaron. Wrote EQ design and solution implementation + tests, added an inverse mic curve file, and updated analysis main. Updated docs and committed.
- Updated ShortPlan.md to have a more concise set of next steps.

## 12/02 [Aaron]
- Ran the C14 hardware check (pop test on stream stop, Ctrl-C vs. kill -9, watching dmesg -w) on the real Pi — confirmed no transient in either case, closed C14, and confirmed Hazel's free-running silence-fill fallback is unnecessary.
- Forgot the Pi's login password mid-session. Tried the no-reboot WSL raw-disk-mount recovery path first, but wsl --mount kept failing with "Failed to attach disk" errors, so gave up and reflashed the SD card outright — which kicked off a round of Wi-Fi/.local hostname-resolution failures getting back on the network.
- Once back online, redid the full project setup pass from scratch (RT kernel, SSH key-only hardening, UMC202HD udev alias) to match where things stood pre-reflash.
- Chased a udev/systemd mismatch: /dev/umc202hd isn't a real file (it's a SYSTEMD_ALIAS tag, not a SYMLINK), so ls on it was always going to fail. udevadm trigger didn't initially produce the dev-umc202hd.device unit; udevadm test confirmed the rule matched correctly, and a second real --action=add trigger brought the unit up active/plugged.
- Found and fixed a CRLF line-ending bug in the tracked os/rt-tune.sh (previously only patched ad hoc on the Pi itself); re-copied and re-ran it to confirm a clean run with no more manual sed patch needed.

## 12/03 [Aaron]
- Found and fixed two real Makefile bugs by actually running mingw32-make rather than trusting the notes: bare make was silently defaulting to building a stray .o instead of all (fixed with .DEFAULT_GOAL), and make all would've tried and failed to link ctld before main.c existed (fixed by gating the link on main.c's presence specifically). Added -O2 to CFLAGS (F13) and a dspunit sysusers.d fragment (F9), then cleaned up issues.md to drop everything already resolved.
- Did the first-ever deploy of the repo onto the Pi via git, then ran the mic phantom-power check with a multimeter: input 1 confirmed isolated at ~0V, input 2's XLR mic confirmed responsive via live level-meter output.
- Hit repeated SSH session timeouts killing audiod/analyzerd mid-test — fixed by moving both into detached tmux sessions. Separately discovered /tmp is tmpfs on the Pi, so moved the storelog to /var/tmp (real ext4) before trusting any crash-consistency result.
- Ran the power-pull test: first attempt was muddied by an intervening clean shutdown, so redid it cleanly — hard power cut, storelog came back with no corruption, clean record boundary.
- Found a private SSH key (raspberrypi_key) committed and live in the public repo tree. Checked whether it was actually trusted on the Pi — it wasn't — so just removed it from the tree, added .gitignore coverage, and decided (with sign-off) to skip a history purge since the key was never a live credential. Settled on password auth for Hazel's access given department-machine constraints. Closed the night by scoping ctld main.c.

# 12/5 [Hazel]
- Asked for a summary of Aaron's changes since I handed off Pi bringup and monitoring. Apparently the Pi's 27W power can't supply the interface, so the RBP keeps crashing. I asked Claude about this a few times, so I want to make sure there isn't just a missing flag somewhere to increase the Pi's per-port output. Checking Aaron's updates against make/test/asan/memcheck pass, but there seem to be updates potentially stuck on his local machine/not pushed. Shortened docs for a quicker gameplan.
- Checked Aaron's claim that the UMC202 and daemon count exceeds the Pi's supply. Claude estimates the issue to actually be either 5A negotiation failure, undervoltage from a bad cable, or over-current on one port. Over-current could only happen if turning on the phantom power causes a spike, but that would also require the interface power to be at 600 mA with a failed 5A negotiation. Added ShortPlan.md updates for Aaron to check when available.
- Set up a plan for a status block bypass field, cross-restart EQ persistence, and a note on soakcheck implementation. Updated status implementation audiod main; passed battery. Added EQ persistence via eqstore.c/h + tests; battery passes. Updating docs and committing.
- Moved to soakcheck. Decided daemons log their own data and system running as sudo for daemon startup. 

## 12/05 [Aaron]
- Implemented ctld's main.c and sock.c (socket framing, shm attach/reattach, signalfd+poll loop), pivoting to proper unit tests (test_sock.c) after being told to stop smoke-testing only. Found and fixed four real bugs along the way: a status-replace idle-detector that never fired, sock_server_reply silently clobbering a pending reply, flush_out using write() instead of send(MSG_NOSIGNAL) (a disconnected UI client would SIGPIPE-kill the daemon), and a NULL-pointer write in sock_server_poll_fds. Build/test/asan/memcheck all green.
- Wrote systemd/ units for all four daemons and closed out the rest of ShortPlan.md's software-side items.
- Spent hours chasing the Pi randomly losing power/rebooting once all three daemons plus the UMC202HD were running together. Isolated via physical HDMI console: progressively unplugging peripherals showed the UMC202HD alone (even with nothing in its jacks) was enough to destabilize the board once the full system was under load — diagnosed as the interface's USB current draw plus fan-driven current spikes exceeding the stock 27W supply's margin. Fix identified: a self-powered USB hub for the interface. Also found and fixed a real ctld bug (no periodic republish after an audiod restart, so audiod could stay muted indefinitely) and ruled out two red herrings (an ENXIO that was just the interface being unplugged, and a stale-tmux theory).

# 12/6 [Hazel]
- Checked with Aaron regarding RBP shutdowns. No math suggests an overcurrent or reason to exceed the 27W supply, so asked him for direct dump logs via text.
- Implemented soakcheck plan from last night. make/test/asan pass, so moving into per-daemon logging and audiod death logging. Also noted Makefile changes for Aaron. Added procstat.c/h and peerwatch.c/h for logging between daemons; if one goes down, another can catch and log it. Updated daemon logging + added tests.
- Drafted basic ui implementation and decided on stdlib websocket transport. Added status monitor (liveness.py), ctld client, websocket (ws.py), LAN webserver (server.py), HTML file, and tests for the first three. Noted a ctld bypass inconsistency for Aaron. Battery passed, so updating all docs and committing.
- Scratched compressor and gate plans for deadline, since EQ/lim is all people really need in practice (for something this low-caliber).

## 12/06 [Aaron]
- Retested 12/05's "supply exceeded" theory under controlled conditions — it didn't reproduce (nominal voltages, no undervolt/over-current). Instead nailed down the real cause of audiod's exit-12 crashes from the journal: run_period()'s capture-ready wait has no deadline and hangs specifically during the stop sequence, not at startup — confirming Hazel's own hypothesis. Wrote it up and trimmed the corresponding ShortPlan.md blockers.
- Went deep on "what actually causes the Pi to shut off," methodically ruling out phantom power, a cmdline.txt corruption red herring (just an unescaped prompt, not a real typo), and the wrong-kernel-file theory. Landed on the real trigger: the full isolcpus=3 nohz_full=3 rcu_nocbs=3 RT-isolation set plus the UMC202HD attached — stock kernel or RT-kernel-with-hot-plug-after-boot were both stable for 100+ minutes; only the fully isolated config crashed, three different ways (instant cutoff, a textbook nohz_full-without-rcu_nocbs hang, and one fully random power-off). Ended the night with it narrowed to a likely power/thermal margin issue under sustained 100%-core-3 load, not yet root-caused with real instrumentation.
- Applied the run_period() fix to src/audio/main.c as a clearly-commented suggested patch for Hazel's review (not a unilateral change), got it through make/make test/make asan, then started setting up the gcc-aarch64-linux-gnu cross-compile toolchain to finally get F12's make deploy working.

- Asked for a review of Aaron's evidence in his push wrt. the Pi's bringup failure. Added notes on what logs are necessary.

# 12/7 [Hazel]
- Gave Claude the AT2020's response curve (published by Audio Technica in their spec sheet) for populating miccurve.c. Claude digitized the curve for more precise values along the sampling range within +-0.3dB with an additional +-1db from the abuse I've put that mic through. punk shows rock or wtv. Also resolved the saved dspunit eq gains with said curve.
- Asked for the logic behind the NaN coherence issue. (likely cause) If cross-correlation is weak, GCC-PHAT returns a delay that transfer() won't use, so if every hop in a second is as such, the delay is untrusted. Fixing this requires an analyzerd journal + record from Aaron when this happens, so I updated the plan doc to notify him and my bullet for when it comes back.

## 12/8-9 [Aaron]
- Ran the overnight Pi bring-up trials from BringUpNeeds.md. Trial 1 (RT kernel, no isolcpus) reproduced the crash: an 8-line xHCI buffer-overrun transient at every audiod start (harmless, recovers in ~1.3s, happens in every config) and, separately, rcu_preempt self-detected stalls naming CPU 3 and audiod directly, repeating every ~63s until reboot.
- Checked whether rcu_nocbs=3/nohz_full=3 actually do anything on this kernel — they don't. dmesg lists them as unknown params passed to userspace, and rcuc/3 still exists as its own kthread when offloading would've killed it. isolcpus=3 is the one param with confirmed real effect; kept it, could drop the other two as dead weight.
- Trial 3 (isolation restored) ran 49 clean minutes, then 22 more after an accidental power-off, zero rcu_preempt stalls either time. Never got a single unbroken 100+ min run before moving on.
- Found a second, unrelated bug chasing a "no estimate yet" analyzerd status: audiod was storming on ALSA xruns continuously. Ruled out stale binary, plain restart, full device power-cycle, USB port change, cable sag/flex, IRQ affinity — none of it. Root-caused it to wait_capture()'s one-period deadline (my own 2026-12-05 hang fix) being too tight; a diagnostic revert to the old unbounded spin ran xruns=0 for 30s against a build that'd been storming for over an hour. Proposed AUDIOD_STALL_PERIODS=8 (widen instead of remove, keeps the exit-12 hang protection) as the real candidate fix — built/test/asan clean, but never got to confirm it running clean on hardware before the night got eaten by unrelated power-loss events.
- Separately chased the still-unexplained intermittent full power loss. No register/log evidence of brownout or over-current, any time it was checked. Several specific theories floated and discarded over the night without evidence — ended it explicitly flagged as cause unknown, not to be re-guessed without something concrete next time.

## 12/9 [Aaron]
- Root-caused the journal-persistence gap that made the overnight session's crash evidence half-unusable: Storage=persistent alone doesn't survive if /var/log/journal doesn't exist with the right ownership first — a bare mkdir doesn't set that, systemd-tmpfiles --create --prefix /var/log/journal does. Added os/journald.conf.d/99-persistent.conf (tracked, not hand-applied like before) and the install steps to the Makefile's deploy target. Confirmed on audioPiCS370 across a real reboot: journalctl --list-boots showed the pre-reboot boot still fully retrievable, file path under /var/log/journal/ not /run/log/journal/. Updated os/VERIFY.md and BringUpNeeds.md with the evidence.
- Found and fixed a serious repo problem: FinalProject (one level above this repo) had its own separate, stale .git, and a "bug thing" commit from there had already been pushed to origin/main — deleting real src/common/*.c and their tests, trimming os/cmdline.txt and the sshd drop-in, and committing junk (two huge raw audio captures, a PDF, and what looked like Claude session-log files) straight into the shared history. De-gitted the outer folder, confirmed this repo's own history already had everything good plus 8 real commits the bad one lacked, and force-pushed origin/main back to the correct state.
- First real hardware test of AUDIOD_STALL_PERIODS=8 (f94026d): audiod crashed/recrashed under real load, had to unplug the UMC202HD to break the loop. New persistence fix made the whole crash sequence retrievable for the first time. Found something that needs Hazel's eyes: isolcpus=3 was confirmed present in /proc/cmdline, yet the RT thread still hit the same rcu_preempt stall mechanism from the 12/8-9 session, this time at just t=28s — faster than the no-isolation trial 1 ever did. xruns=0 on audiod's own heartbeat at the same time, so the thing this commit actually targets looks fine; flagged the hypothesis (not confirmed) that widening the busy-spin deadline to 8 periods may be eating into the margin isolation was relying on. Documented in BringUpNeeds.md section 8 as unresolved, not reverted, Hazel's call. Left hardware safe (UMC unplugged, audiod inactive) before stopping for a deadline.
- Also hit recurring Wi-Fi dormancy on the Pi itself (wlan0 stuck in DORMANT state, not DOWN) four separate times this session — systemctl restart NetworkManager recovered it each time it was tried. Not root-caused, noted only as a pattern in case it recurs.