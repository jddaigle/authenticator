#include "vault_crypto_diagnostic.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool sequence_nonce(void *context, uint8_t *out, size_t length)
{
    unsigned *counter = context;
    memset(out, ++*counter, length);
    return true;
}

int main(void)
{
    vault_crypto_test_result_t result = vault_crypto_selftest();
    assert(result.total == 14 && result.passed == result.total);
    uint8_t key[32] = {0}, input[32] = {0}, cipher[32], output[32];
    uint8_t nonce[12], previous[12], tag[16];
    const uint8_t aad[] = "test header";
    unsigned counter = 0;
    assert(vault_encrypt(sequence_nonce, &counter, key, aad, sizeof(aad), input, sizeof(input), cipher, nonce, tag) == VAULT_CRYPTO_OK);
    memcpy(previous, nonce, sizeof(nonce));
    assert(vault_decrypt(key, aad, sizeof(aad), cipher, sizeof(cipher), nonce, tag, output) == VAULT_CRYPTO_OK);
    assert(memcmp(input, output, sizeof(input)) == 0);
    assert(vault_encrypt(sequence_nonce, &counter, key, aad, sizeof(aad), input, sizeof(input), cipher, nonce, tag) == VAULT_CRYPTO_OK);
    assert(memcmp(previous, nonce, sizeof(nonce)) != 0 && counter == 2);
    nonce[0] ^= 1;
    assert(vault_decrypt(key, aad, sizeof(aad), cipher, sizeof(cipher), nonce, tag, output) == VAULT_CRYPTO_AUTH_FAILED);
    assert(!memcmp(output, input, sizeof(output)));
    assert(vault_crypto_benchmark());
    puts("PASS: device/recovery KEK interoperability, AES-GCM, tampering, provider failures, nonce requests");
    return 0;
}
