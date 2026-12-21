#pragma once
#include "totp.h"

totp_result_t totp_base32(totp_text_t input, bool manual, uint8_t *out, size_t *length);
// Domain primitive, internal to the component. Production calls use totp_refresh.
totp_result_t totp_counter_code(const totp_account_t *account, uint64_t counter,
                               char out[TOTP_CODE_MAX + 1]);
