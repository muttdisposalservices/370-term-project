/* audiod exit codes (ARCHIVE.md/plan.md F10 (audiod)). 1 is internal, 10-19 restart,
 * 20-29 are config errors and are in RestartPreventExitStatus. They avoid
 * 126-127, 128+n (signals) and systemd's own 200-243. */
#ifndef AUDIOD_EXIT_H
#define AUDIOD_EXIT_H

#define AUDIOD_EXIT_OK          0  /* clean stop (SIGTERM/SIGINT) */
#define AUDIOD_EXIT_INTERNAL    1  /* unexpected error, incl. -EBUSY on open (C15) */
#define AUDIOD_EXIT_DEVICE_LOST 10 /* -ENODEV mid-run */
#define AUDIOD_EXIT_RELOCK      11 /* AUDIOD_RELOCK_MAX failed locks in a row (C4) */
#define AUDIOD_EXIT_STALL       12 /* RT thread stalled (watchdog backstop, C14) */
#define AUDIOD_EXIT_NEGOTIATE   20 /* rate, period or format negotiation (C15, C16) */
#define AUDIOD_EXIT_SHM_PERM    21 /* shm segment can't be unlinked (C12) */
#define AUDIOD_EXIT_RT_SETUP    22 /* sched, affinity or mlockall (C5) */

/* Consecutive failed start/relock attempts before exiting 11. */
#define AUDIOD_RELOCK_MAX 5

#endif
