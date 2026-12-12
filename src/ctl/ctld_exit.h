/* ctld exit codes (ARCHIVE.md/plan.md F10 (audiod), "ctld's codes: Aaron"), in audiod's
 * scheme: 1 is internal, 10-19 restart, 20-29 are config errors and are in
 * RestartPreventExitStatus. A code shared with audiod/analyzerd means the
 * same thing in both. ctld never exits over shm *state* (DESIGN.md §6,
 * ARCHIVE.md/ProposedStructure.md §5): it retries attach forever and reattaches on
 * a replaced segment, the same as analyzerd. The only shm-related exit is a
 * permission error, which is config, not state. */
#ifndef CTLD_EXIT_H
#define CTLD_EXIT_H

#define CTLD_EXIT_OK          0  /* clean stop (SIGTERM/SIGINT) */
#define CTLD_EXIT_INTERNAL    1  /* allocation, unexpected errno, usage */
#define CTLD_EXIT_SHM_PERM   21  /* a shm segment can't be opened: -EACCES/-EPERM (F9) */
#define CTLD_EXIT_SOCK_SETUP 22  /* the control socket can't be created/bound/listened on */

#endif
