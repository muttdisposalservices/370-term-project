# ctld: design outline

## 1. Role
`ctld` is the control daemon: the control plane on a Unix domain socket, handling presets,
limits, bypass and meters (`Terminology.md`). It translates UI requests into parameter
writes and is the only producer of the `ctld → audiod` param block. It samples audiod's
status block at 20 Hz and serves meters to `ui` (`ProposedStructure.md` §3). Lang/placement:
C17, `src/ctl/`, `SCHED_OTHER`, cores 0-1.

## 2. ctld is a standalone daemon (settled, resolved_issues.md B12)
An earlier design option had ctld "folded into the UI backend," which would make `src/ctl/`
disappear entirely. That option is rejected, not merely deferred: the UI is Python and never
maps shm (§3), ctld is the sole producer of the shm param block, and CLAUDE.md keeps graded
mechanisms out of Python and makes ctld C17 and Aaron's. The `Makefile` (`CTLD_OWN`,
`$(BIN_NATIVE)/ctld`) and the `CLAUDE.md` ownership split ("Aaron: ctld") already treated it
as a standalone daemon; this section now matches.

## 3. Responsibilities
- Serve `ui` requests over a Unix domain socket: presets, limits, bypass, meter queries.
  `ui` talks only to this socket and never maps shm directly (`ProposedStructure.md` §3).
- Be the sole producer of the `ctld → audiod` triple-buffered param block (bypass, limits,
  presets, dynamics); publish on change, capped at 50/s (republishing in full, not a
  delta, after an `-ESTALE` reattach is the exception -- see §9).
- Consume the `audiod → ctld` status/meter block (peaks, gain reduction, xrun count,
  heartbeat counter, `mute_state`/`mute_reason`); sample it at 20 Hz and push meters
  onward to `ui`.
- Own preset storage as actual persisted data (§6).
- Be supervisable under systemd: `Type=notify`, watchdog heartbeat, clean exit codes, no
  orphaned fds across restart (`CLAUDE.md` hard constraints).

## 4. Module breakdown (`src/ctl/`)
- **`main.c`** — argument parsing; attaches to the shared param/status blocks; opens the
  Unix socket; runs the event loop (socket I/O + 20 Hz meter tick); `sd_notify`
  READY/WATCHDOG; `goto cleanup` teardown on exit (`CLAUDE.md` style rules).
- **`sock.c` / `sock.h`** — Unix domain socket server: accept/read/write framing for `ui`
  connections. No business logic here.
- **`params.c` / `params.h`** — owns in-memory param state (bypass, limits, dynamics,
  active preset); publishes it into the triple buffer whenever it changes.
- **`presets.c` / `presets.h`** — preset storage: defaults, load/save to disk.
- **`meters.c` / `meters.h`** — reads the status block at 20 Hz and formats it for the
  socket protocol.
- **`ctld.h`** — internal types shared across the files above.

## 5. Shared contracts (land in `src/common/`, coordinate with Hazel)
These are cross-daemon layouts, not ctld's to decide alone — `audiod` reads/writes the same
memory:
- Param block and status block struct layouts.
- The generic triple-buffer mechanism (also used by `analyzerd`'s coefficient block).
- `sd_notify` wrapper and logging, shared by every daemon.

ctld's module breakdown above assumes these live in `src/common/` and match whatever
`audiod`/`analyzerd` expect.

## 6. Persistence (candidate fix for an open project gap)
`rework.md` §1 flags mechanism D (storage with crash-consistency) as currently unclaimed —
the SPSC ring lives in `/dev/shm` (tmpfs) and is wiped on power loss, so there's no real
crash-consistency story yet. ctld, as the owner of presets, is the natural place for a
small on-disk append-only preset/session log that would close this gap. Flagged here as a
candidate, not a committed decision.

## 7. Socket protocol (decided and implemented, 2026-10-29)
Newline-delimited ASCII, `VERB arg1 arg2...\n`. Implemented in
`src/ctl/ctldproto.{h,c}`, tested in `tests/test_ctldproto.c`. Socket I/O itself
(`src/ctl/main.c`/`sock.c`) is not yet written.

**ctld.sock permissions (decided, 2026-12-06):** `/run/ctld/ctld.sock` is 0660,
owned `dspunit:dspunit` (`sock_server_open`, `src/ctl/sock.c`); the `RuntimeDirectory`
itself is 0750 (`systemd/ctld.service`). `ui` runs as a separate user, `dspui`, added
as a supplementary member of the `dspunit` group (`os/sysusers.d/dspunit.conf`), so it
can reach the socket without running as `dspunit` itself. This keeps the isolation
`ui/ctld_client.py` already documents -- ui talks only to this socket, never shm,
storelog or eqstore -- enforced by permissions instead of just by convention.
`systemd/ui.service` sets `User=dspui` accordingly.

## 8. Testability split (per the Makefile's existing philosophy)
**RESOLVED (2026-10-30):** `ctldproto.{h,c}`/`ctldstate.{h,c}` moved to `src/ctl/`, where
they semantically belong (they're ctld-only -- nothing in audiod or analyzerd ever
included them, so leaving them in `src/common/` meant those two daemons were compiling
and linking dead ctld-only code for no reason). `TESTABLE_SRCS` now adds
`$(filter-out src/ctl/main.c,$(CTLD_OWN))`, mirroring the existing `ANALYZERD_OWN`
pattern one line above it, and `CFLAGS` gained `-Isrc/ctl` so files outside `src/ctl/`
(the tests) can still resolve `ctldproto.h`/`ctldstate.h`. For ctld this still means:
- Pure logic — param validation, preset (de)serialization — lives in `src/ctl/` and is
  covered by the test targets via the `CTLD_OWN` filter above, same as analyzerd's.
- Socket/event-loop/`sd_notify` glue stays in `src/ctl/main.c`, filtered out of
  `TESTABLE_SRCS` by name once it exists, untestable directly, exercised only via
  `make soakcheck`.
- `make soakcheck` reaches status through ctld's socket (`GET_METERS`), not shm
  directly (resolved_issues.md C10) -- `ctld_proto_fmt_meters` already formats the
  full status block for that reply, so only the socket/event-loop glue is missing.

## 9. Failure / supervision behavior
Per `ProposedStructure.md` §5, as it applies to ctld:
- Recoverable errors (e.g. a malformed request) are handled in-process and only counted.
- Unrecoverable errors (repeated internal failures) go: log → cleanup → exit with a
  distinct nonzero code; systemd restarts (`Restart=on-failure`, `StartLimitBurst` guards
  against restart storms).
- ctld only attaches to shm (`shm_seg_attach`), never creates a segment, and never exits
  over shm state: it sends `READY=1`, then retries attach every 100 ms while sending
  `WATCHDOG=1` -- `-ENOENT`, `-EPROTO` and `-EAGAIN` all just mean audiod hasn't (re)made
  the segment yet. After `SHM_STALL_MS` (1 s) without progress it calls
  `shm_seg_replaced` at most once a second, and attaches by name again if the segment
  was replaced (resolved_issues.md C12).
- A process that hangs misses its watchdog ping and is killed and restarted the same way.
- On `-ESTALE` from `tbuf_publish` (audiod restarted), ctld reattaches and republishes
  its **full** param state, not just a delta -- that full republish is what re-arms
  audiod's mute gate (`params_seen`) after the restart (resolved_issues.md C11).
- While ctld itself is down or hasn't yet published, audiod's output stays muted; this
  is audiod's own fail-safe and needs no action from ctld.
