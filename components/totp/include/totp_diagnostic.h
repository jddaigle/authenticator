#pragma once
#include "totp.h"

// Public, fixed RFC fixtures only. No provisioned account or vault input.
typedef struct {
    unsigned rfc6238_passed;
    unsigned rfc4226_passed;
    unsigned parser_passed;
    unsigned parser_total;
} totp_diagnostic_result_t;

totp_diagnostic_result_t totp_diagnostic_run(void);

// The live demonstration uses the public RFC SHA1 fixture with six digits
// and a 30 second period. Pass a negative time to clear the demo output.
totp_result_t totp_diagnostic_live(int64_t utc_seconds, totp_cache_t *cache,
                                   totp_display_t *display);
