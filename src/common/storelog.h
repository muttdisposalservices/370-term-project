/* Append-only, crash-consistent record log on disk (ARCHIVE.md/plan.md Mechanism D).
 * analyzerd writes its 1 Hz level/delay summaries here. The payload is
 * opaque, so ctld can reuse the log for presets (CtldOutline.md §6).
 *
 * On disk, every field is little-endian and serialised byte by byte:
 *   off 0   u32 magic  STORELOG_MAGIC
 *   off 4   u32 len    payload bytes, 1..STORELOG_MAX_PAYLOAD
 *   off 8   u64 seq    previous record's seq + 1
 *   off 16  len bytes  payload
 *   then    u32 crc    CRC-32/IEEE over everything before it
 *
 * Crash consistency: there is one writer (flock), and every append is
 * fdatasync'd before the next starts, so a crash or power cut can tear at
 * most the last record. On open, recovery scans forward to the first record
 * that fails magic, length, CRC or seq continuity:
 *   - nothing bad: the file is clean;
 *   - at most STORELOG_MAX_REC bytes from there to EOF: a torn tail, which is
 *     truncated away;
 *   - more than that: not a crash (media corruption). The file is moved aside
 *     intact as <name>.corrupt-<seq>-<n>, and a new file continues seq.
 * A failed append truncates back to the last good record, so the writer
 * never leaves garbage in the middle of the file itself.
 *
 * Not RT-safe: every call makes blocking syscalls. Nothing allocates, and
 * nothing logs: functions return 0/1 or -errno, and the caller logs. All fds
 * are O_CLOEXEC and released by storelog_close. */
#ifndef STORELOG_H
#define STORELOG_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define STORELOG_MAGIC       0x474C5344u /* "DSLG" read as little-endian */
#define STORELOG_HDR         16u
#define STORELOG_MAX_PAYLOAD 1024u
#define STORELOG_MAX_REC     (STORELOG_HDR + STORELOG_MAX_PAYLOAD + 4u)

/* Test seam: the writes whose failures can't be produced on demand on a
 * real filesystem. NULL in storelog_open means the real syscalls. */
struct storelog_io {
    ssize_t (*pwrite)(int fd, const void *buf, size_t n, off_t off);
    int (*fdatasync)(int fd);
    int (*ftruncate)(int fd, off_t len);
};

/* A zeroed struct is closed. Fields are read-only to callers. */
struct storelog {
    int is_open;
    int failed;   /* an append couldn't restore good_end: close and reopen */
    int fd, dirfd;
    uint64_t next_seq;
    off_t good_end; /* end of the last durable record */
    const struct storelog_io *io;
    uint8_t buf[STORELOG_MAX_REC];
};

/* What storelog_open found, for the caller to log. */
struct storelog_recovery {
    uint64_t records;  /* valid records before the first bad one (left in the
                          quarantined file if quarantined) */
    off_t truncated;   /* torn-tail bytes removed */
    int quarantined;   /* 1 if the old file was moved aside */
};

uint32_t storelog_crc32(const void *p, size_t n);

/* Opens or creates dir/name (mode 0640 before umask) and runs recovery.
 * rec may be NULL. Returns 0 or -errno: -ENOENT/-EACCES/-ENOTDIR for the
 * directory or file, -EWOULDBLOCK if another writer holds the log,
 * -EINVAL for bad args, -ENAMETOOLONG if name leaves no room for the
 * quarantine suffix. On failure nothing is left open. */
int storelog_open(struct storelog *l, const char *dir, const char *name,
                  const struct storelog_io *io, struct storelog_recovery *rec);

/* Appends one durable record with seq l->next_seq. Returns 0, -EINVAL for
 * len 0 or > STORELOG_MAX_PAYLOAD, -EIO if the log has failed, or the
 * write/fdatasync -errno (the record is dropped, seq isn't consumed, and the
 * file is back at good_end). If restoring good_end fails too, returns that
 * -errno and sets failed. */
int storelog_append(struct storelog *l, const void *payload, uint32_t len);

/* Releases the lock and both fds. Safe on a zeroed or closed log. Returns 0
 * or the first close -errno; the log is closed either way. */
int storelog_close(struct storelog *l);

/* Reads the record at *off of an open log file. payload, if not NULL,
 * must hold STORELOG_MAX_PAYLOAD bytes. Returns 1 (valid record, *off moved
 * past it), 0 (clean EOF at *off), -EBADMSG (bad magic, length or CRC, or a
 * record cut short by EOF) or a read -errno. seq continuity is the caller's
 * check. */
int storelog_next(int fd, off_t *off, void *payload, uint32_t *len, uint64_t *seq);

#endif
