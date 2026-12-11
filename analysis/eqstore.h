/* EQ band gains saved across analyzerd restarts (ARCHIVE.md/ProposedStructure.md §4).
 *
 * analyzerd saves the gains it last published to <dir>/eq_gains (the
 * StateDirectory) and restores them at startup, so a restart republishes
 * them instead of re-converging from flat. Graded analysis state: all ours.
 *
 * File v1, EQSTORE_LEN bytes, little-endian, written byte by byte:
 *   off 0    4 B  magic        "DSEQ"
 *   off 4    u16  version      EQSTORE_V1
 *   off 6    u16  bands        EQ_BANDS
 *   off 8    f64  gain_db[EQ_BANDS]
 *   off 160  u32  crc          storelog_crc32 over everything before it
 *
 * A save writes eq_gains.tmp, fdatasyncs it, renames it over eq_gains and
 * fsyncs the directory, so a power cut leaves the old file or the new one,
 * never a mix. A stale eq_gains.tmp is harmless: load never reads it and
 * the next save truncates it.
 *
 * A gain is accepted only if finite and within [EQS_CUT_MAX_DB,
 * EQS_BOOST_MAX_DB], the solver's own caps. No allocation. */
#ifndef EQSTORE_H
#define EQSTORE_H

#include <stddef.h>
#include <stdint.h>

#include "biquad.h"

#define EQSTORE_V1   1u
#define EQSTORE_LEN  (8u + 8u * EQ_BANDS + 4u)
#define EQSTORE_NAME "eq_gains"
#define EQSTORE_TMP  "eq_gains.tmp"

/* Pure. */
void eqstore_encode(const double db[EQ_BANDS], uint8_t buf[EQSTORE_LEN]);

/* Returns 0 with db filled, or -EINVAL (wrong length, magic, version, band
 * count or CRC, or a gain that is non-finite or outside the caps). db is
 * untouched on failure. */
int eqstore_decode(const uint8_t *buf, size_t len, double db[EQ_BANDS]);

/* Atomically replaces dir/eq_gains. Returns 0 or -errno. On failure the old
 * file, if any, is unchanged. */
int eqstore_save(const char *dir, const double db[EQ_BANDS]);

/* Reads dir/eq_gains. Returns 0 with db filled; -ENOENT if there is none;
 * -EINVAL if it doesn't decode (eqstore_decode), including a wrong size;
 * or another -errno. db is untouched on failure. */
int eqstore_load(const char *dir, double db[EQ_BANDS]);

#endif
