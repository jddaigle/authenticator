#pragma once
#include "vault_crypto.h"

// Public synthetic fixtures. Never use the mock root for a collection.
typedef struct {
    unsigned passed;
    unsigned total;
} vault_crypto_test_result_t;

vault_crypto_test_result_t vault_crypto_selftest(void);
bool vault_crypto_benchmark(void);
