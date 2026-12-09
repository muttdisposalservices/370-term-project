/* The calling process's own resource use, for the daemons' heartbeat log
 * line (the soak's "process liveness, RSS and cumulative counts", checked by
 * tools/soakcheck.py). Each daemon logs
 *
 *     heartbeat uptime=<s>s rss_kb=<n> fds=<n> <counter>=<n> ...
 *
 * HEARTBEAT_FIRST_NS after start (inside CLAUDE.md's 60 s) and every
 * HEARTBEAT_EVERY_NS after that (the soak asks for at least hourly; ten
 * minutes gives an RSS trend).
 *
 * Not for the RT thread: procstat_fds allocates (opendir) and both make
 * syscalls on /proc. */
#ifndef PROCSTAT_H
#define PROCSTAT_H

#include <stddef.h>
#include <stdint.h>

#define HEARTBEAT_FIRST_NS (30ull * 1000000000ull)
#define HEARTBEAT_EVERY_NS (600ull * 1000000000ull)

/* Resident set size in KiB, from /proc/self/statm. Returns 0, -errno, or
 * -EPROTO if the file doesn't parse. */
int procstat_rss_kb(uint64_t *kb);

/* Open file descriptors, from /proc/self/fd (the one used to read it is not
 * counted). Returns 0 or -errno. */
int procstat_fds(unsigned *n);

/* "rss_kb=<n> fds=<n>" into buf (cut off to fit, always terminated), with
 * "unknown" for a value that couldn't be read: soakcheck then won't count
 * the line, which is the truth. *rss_err and *fds_err get 0 or the -errno
 * for the caller to log. */
void procstat_fmt(char *buf, size_t size, int *rss_err, int *fds_err);

#endif
