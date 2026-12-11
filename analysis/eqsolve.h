/* EQ solver: H(f) band estimates -> the band gains to apply
 * (ARCHIVE.md/ProposedStructure.md §4, §7.1). Graded analysis: all ours.
 *
 * H(f) here is measured against Source run through the applied EQ
 * (analyzerd mirrors it), so gain_db holds room + mic + preamp, never the
 * EQ itself: the solver aims straight at the correction rather than
 * stepping on a residual. Per call:
 *   1. Warm-up: nothing moves until H has had EQS_MIN_UPDATES updates since
 *      its last reset. One window reads coherence 1 in every band exactly
 *      (|Sxy|^2 = Sxx Syy), so the gate below means nothing before then.
 *      64 is about the effective number of windows in H's average,
 *      (2 - alpha) / alpha for alpha = 1/32.
 *   2. Freeze: a band is trusted only if its coherence is at least
 *      EQS_COH_MIN and its gain is finite. Untrusted bands keep their gain.
 *      Fewer than EQS_MIN_BANDS trusted bands and nothing moves.
 *   3. Mic curve: r[b] = gain_db[b] - mic_db[b].
 *   4. Level: subtract the coherence-weighted mean of r over the trusted
 *      bands. That removes preamp gain and programme level; only the shape
 *      is corrected.
 *   5. Target: -r[b], clamped to [EQS_CUT_MAX_DB, EQS_BOOST_MAX_DB]. Cuts
 *      go deeper than boosts: a room null can't be filled by boosting.
 *   6. Slew: a band moves at most EQS_STEP_DB per call, and not at all if
 *      the target is within EQS_DEADBAND_DB of where it is.
 * The caller rate-limits calls (analyzerd: one publish a second at most).
 *
 * Pure: no allocation, no syscalls. */
#ifndef EQSOLVE_H
#define EQSOLVE_H

#include "xfer.h"

#define EQS_MIN_UPDATES  64ul
#define EQS_COH_MIN      0.5
#define EQS_MIN_BANDS    10u
#define EQS_CUT_MAX_DB   (-12.0)
#define EQS_BOOST_MAX_DB 3.0
#define EQS_STEP_DB      1.0
#define EQS_DEADBAND_DB  0.25

enum eqs_result {
    EQS_WARMING_UP,     /* too few H updates since its reset */
    EQS_TOO_FEW_BANDS,  /* fewer than EQS_MIN_BANDS trusted */
    EQS_SETTLED,        /* every trusted band within the deadband */
    EQS_MOVED,          /* next_db differs from cur_db */
};

/* h: the latest H(f). updates: H updates since its last reset. mic_db: the
 * mic's response per band. cur_db: the gains applied now. next_db is
 * always filled: equal to cur_db unless the result is EQS_MOVED. */
enum eqs_result eqs_step(const struct xfer_est *h, unsigned long updates,
                         const double mic_db[XFER_BANDS],
                         const double cur_db[XFER_BANDS],
                         double next_db[XFER_BANDS]);

/* Short name for STATUS=. */
const char *eqs_result_str(enum eqs_result r);

#endif
