/* ctld's bypass/ceiling saved across restarts (final_plan.md, "Optional").
 *
 * ctld saves the live bypass/ceiling it last accepted to <dir>/ctld_state
 * (the StateDirectory) and restores them at startup, so Restart=on-failure
 * no longer silently drops an operator's SET_BYPASS/SET_CEILING/SET_PRESET.
 * Same atomic-write shape as analysis/eqstore.c.
 *
 * File v1, CTLDSTORE_LEN bytes, little-endian, written byte by byte:
 *   off 0   4 B  magic   "DSCT"
 *   off 4   u16  version CTLDSTORE_V1
 *   off 6   u16  reserved, 0
 *   off 8   u32  bypass  0 or 1
 *   off 12  f64  ceiling_dbfs
 *   off 20  u32  crc     storelog_crc32 over everything before it
 *
 * A save writes ctld_state.tmp, fdatasyncs it, renames it over ctld_state
 * and fsyncs the directory, so a power cut leaves the old file or the new
 * one, never a mix. A stale ctld_state.tmp is harmless: load never reads it
 * and the next save truncates it.
 *
 * bypass is accepted only if 0 or 1; ceiling_dbfs only if
 * limiter_ceiling_valid(). No allocation. */
#ifndef CTLDSTORE_H
#define CTLDSTORE_H

#include <stddef.h>
#include <stdint.h>

#define CTLDSTORE_V1   1u
#define CTLDSTORE_LEN  24u
#define CTLDSTORE_NAME "ctld_state"
#define CTLDSTORE_TMP  "ctld_state.tmp"

/* Pure. */
void ctldstore_encode(uint32_t bypass, double ceiling_dbfs,
                      uint8_t buf[CTLDSTORE_LEN]);

/* Returns 0 with bypass/ceiling_dbfs filled, or -EINVAL (wrong length,
 * magic, version, or a value out of range). Outputs are untouched on
 * failure. */
int ctldstore_decode(const uint8_t *buf, size_t len, uint32_t *bypass,
                     double *ceiling_dbfs);

/* Atomically replaces dir/ctld_state. Returns 0 or -errno. On failure the
 * old file, if any, is unchanged. */
int ctldstore_save(const char *dir, uint32_t bypass, double ceiling_dbfs);

/* Reads dir/ctld_state. Returns 0 with outputs filled; -ENOENT if there is
 * none; -EINVAL if it doesn't decode (ctldstore_decode), including a wrong
 * size; or another -errno. Outputs are untouched on failure. */
int ctldstore_load(const char *dir, uint32_t *bypass, double *ceiling_dbfs);

#endif
