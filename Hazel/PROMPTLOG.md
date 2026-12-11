# CS-370 Promptlog/Devlog
## 10/16 
- Pointed Claude to component list, problem file, and CLAUDE rules. Asked for a walkthrough of the OS structure to be implemented.
- Asked about process naming convention clarifications, context on when proposed analyzer process switches buffers, full-system delay to compensate for latency, and audio/analyzer process restarts on failure. Clarified gaps regarding power supplies and dynamic vs. condenser requirement.
- Decided to use duplicate-mono stereo out due to single-ADC setup; adding a second input would allow for stereo in/out in a later model.
- Logged proposed structure in ProposedStructure.md.

## 10/23 
- Pointed Claude to proposed structure and asked for a walkthrough of the OS configuration. Discovered that the Pi doesn't have a native real-time kernel, so I pointed it to a copy-paste of a blog post and let it Google stuff. Took the usage hit for the sake of understanding how to implement PREEMPT_RT, since the forum website are godawful on the eyes and the information was nested multiple references deep. Decided to install an experimental RT build which people have had neutral-to-positive experiences with. For low-latency GPIO, the experimental risk is worth it.
- Update the firewall to accept LAN key-only SSH for deploy and port inputs only with no outbound traffic. Fumbled the first iteration because I misunderstood the header.
- Also directed away from PROMPTLOG. None of its business.
- Proposed structure updates now include data regarding expected latency with respect to sample rate and frame periods. Additionally, RBP OS stuff was included in the proposed repo to prevent updating RBP stuff on the Pi itself.
- Included tests specifically to ensure real-time kernel usage, plus proper watchdog monitoring.
- Updated repo.

## 10/26 
- Pointed Claude to proposed structure and asked for help making an architecture diagram. Clarified specific rates, buffer quantities, and EQ specifications. Clarified diagram type (also to exclude the section 3.2 bit from the sample diagram lol) and pushed to include a legend. Moving to failure-mode table.
- Updated ownership in CLAUDE.md.

## 10/28 
- Came back to figure out what changed after Aaron redirected the project to using an external audio interface. Pointed Claude at the repo to analyze for discrepancies between multiple design documents. Put discovered problems in discrepancies/issues.md.

## 10/28-29 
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

## 10/29 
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

# 11/29 
- Pushed Claude to help me set up my SSH to work with the repo again. Can finally push/pull. Could not at all previously.

# 12/1 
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

# 12/2 
- Asked for walkthrough of transfer function smoothing and how this would impact high-delay coherence management. Decided H(f) biquad layout to be 100-8kHz and waited on updating logging payload until after EQ solving for smaller diff + project chunk. Wrote transfer function xfer header and implementation + tests. Updated analysis main.c. Updated docs. Make, tests, asan, memcheck pass. Committed.
- Moved on to the EQ solver. Rerouted audiod EQ processing, provided mic model, and noted a status block struct update for Aaron. Wrote EQ design and solution implementation + tests, added an inverse mic curve file, and updated analysis main. Updated docs and committed.
- Updated ShortPlan.md to have a more concise set of next steps.

# 12/5 
- Asked for a summary of Aaron's changes since I handed off Pi bringup and monitoring. Apparently the Pi's 27W power can't supply the interface, so the RBP keeps crashing. I asked Claude about this a few times, so I want to make sure there isn't just a missing flag somewhere to increase the Pi's per-port output. Checking Aaron's updates against make/test/asan/memcheck pass, but there seem to be updates potentially stuck on his local machine/not pushed. Shortened docs for a quicker gameplan.
- Checked Aaron's claim that the UMC202 and daemon count exceeds the Pi's supply. Claude estimates the issue to actually be either 5A negotiation failure, undervoltage from a bad cable, or over-current on one port. Over-current could only happen if turning on the phantom power causes a spike, but that would also require the interface power to be at 600 mA with a failed 5A negotiation. Added ShortPlan.md updates for Aaron to check when available.
- Set up a plan for a status block bypass field, cross-restart EQ persistence, and a note on soakcheck implementation. Updated status implementation audiod main; passed battery. Added EQ persistence via eqstore.c/h + tests; battery passes. Updating docs and committing.
- Moved to soakcheck. Decided daemons log their own data and system running as sudo for daemon startup. 

# 12/6 
- Checked with Aaron regarding RBP shutdowns. No math suggests an overcurrent or reason to exceed the 27W supply, so asked him for direct dump logs via text.
- Implemented soakcheck plan from last night. make/test/asan pass, so moving into per-daemon logging and audiod death logging. Also noted Makefile changes for Aaron. Added procstat.c/h and peerwatch.c/h for logging between daemons; if one goes down, another can catch and log it. Updated daemon logging + added tests.
- Drafted basic ui implementation and decided on stdlib websocket transport. Added status monitor (liveness.py), ctld client, websocket (ws.py), LAN webserver (server.py), HTML file, and tests for the first three. Noted a ctld bypass inconsistency for Aaron. Battery passed, so updating all docs and committing.
- Scratched compressor and gate plans for deadline, since EQ/lim is all people really need in practice (for something this low-caliber).
- Asked for a review of Aaron's evidence in his push wrt. the Pi's bringup failure. Added notes on what logs are necessary.

# 12/7 
- Gave Claude the AT2020's response curve (published by Audio Technica in their spec sheet) for populating miccurve.c. Claude digitized the curve for more precise values along the sampling range within +-0.3dB with an additional +-1db from the abuse I've put that mic through. punk shows rock or wtv. Also resolved the saved dspunit eq gains with said curve.
- Asked for the logic behind the NaN coherence issue. (likely cause) If cross-correlation is weak, GCC-PHAT returns a delay that transfer() won't use, so if every hop in a second is as such, the delay is untrusted. Fixing this requires an analyzerd journal + record from Aaron when this happens, so I updated the plan doc to notify him and my bullet for when it comes back.

# 12/10 
- Asked for a review of Aaron's recent commits wrt. what I'm responsible for. Temporarily bypassed the proof-over-description requirement to get this done.
- Updated audiod RT loop and pacing to prevent xruns locking the Pi from running any analysis or dying. Updated tests, passed battery, updated docs. Also updated architecture SVG.
- Updated soakcheck to also log kernel behavior in a separate file alongside audiod's xrun count + new soakcheck tests for said checks. Passed battery; updated docs. My coding is done, so I'm moving on to the docs.
- Added draft EVALUATION.md and DESIGN.md. Cut references to other files to condense. Pushed Claude back against the docs and repo and caught an issue in EVALUATION.
- Added folders to separate my and Aaron's per-partner files. Committed.
- Evaluated plan and structure docs across the repo to cut down on repo bloat. Directed old plans and resolved items etc. into a single log file, and sent current work to final_plan.md.
- Kept:
-- CLAUDE, PROBLEM, DESIGN, EVALUATION, both PROMPTLOGs, final_plan
- Archived:
-- plan, resolved_issues, BringUpNeeds, ProposedStructure, ShortPlan, issues, OvernightSession, rework, Terminology
- Deleted:
-- left-to-do-plan, left-to-do
- Left for Aaron:
-- CtldOutline, OsOutline, Components, os/VERIFY, setupGuide, RT-KERNEL-FALLBACK
- Updated DESIGN.md to include relevant information that used to be assumed to sit in ProposedStructure. Committing new structure and advising Aaron to finish condensing the other files.
- Imported my logs.

