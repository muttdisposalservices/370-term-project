/* analyzerd exit codes (ARCHIVE.md/plan.md F10 (analyzerd)), in audiod's scheme: 1 is
 * internal, 10-19 restart, 20-29 are config errors and are in
 * RestartPreventExitStatus. A code shared with audiod means the same thing
 * in both. Every runtime condition (shm absent or replaced, ring
 * -EPIPE/-ESTALE, storage errors, non-finite estimates) is handled
 * in-process, so it needs no code. */
#ifndef ANALYZERD_EXIT_H
#define ANALYZERD_EXIT_H

#define ANALYZERD_EXIT_OK       0  /* clean stop (SIGTERM/SIGINT) */
#define ANALYZERD_EXIT_INTERNAL 1  /* allocation, unexpected errno, usage */
#define ANALYZERD_EXIT_SHM_PERM 21 /* ring segment can't be opened: -EACCES/-EPERM */

#endif
