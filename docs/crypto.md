# Cryptographic providers (#9)

This component implements the V1 primitives used by the [vault format](vault-format.md). Key provisioning remains separate. Mbed TLS supplies AES-256-GCM, PBKDF2-HMAC-SHA256,
HKDF-SHA256 and secure zeroization. The application receives explicit
provider callbacks for random bytes and device-root HMAC. The mock HMAC root
is confined to the public diagnostic fixtures. Production has no software
root fallback.

## Version 1 derivation

Byte concatenation is literal, with no NUL terminators. IDs and salts are
exactly 16 bytes. The PIN is exactly six ASCII digits. Keys are 32 bytes.

1. PIN factor = PBKDF2-HMAC-SHA256(PIN, slot salt, iterations, 32).
2. Device factor = device HMAC-SHA256 over the ASCII domain
   `TOTP-DEVICE-KEK-v1`, vault ID, slot salt, public device ID, PIN factor.
3. Device KEK = HKDF-SHA256(device factor, slot salt, ASCII
   `TOTP-WRAP-DEVICE-v1` followed by vault ID and device ID, 32).
4. Recovery KEK = HKDF-SHA256(recovery key, recovery-slot salt, ASCII
   `TOTP-WRAP-RECOVERY-v1` followed by vault ID, 32).

The current accepted work-factor range is 10,000–1,000,000 iterations for
development and interoperability. The 100,000-iteration benchmark is
provisional. The actual production policy and persistent throttling need
review in the vault/login work. Fixed-size fields prevent ambiguous
concatenation. The caller generates independent IDs, salts and keys through
the RNG provider. The device ID is a public lookup value and its generation
is implemented by the device identity adapter (see [collection setup](collection-setup.md)).

## Encryption and entropy

Each AES-GCM encryption obtains a fresh 12-byte nonce from the supplied RNG,
and produces a 16-byte tag. Supply canonical authenticated metadata as AAD
as defined in the vault format. Decryption only returns success after the tag
is verified, and clears the output on authentication failure. Buffers must
have the specified capacities and must be disjoint. Callers own the
lifetime of keys and plaintext. The component clears intermediate PIN
factors and KEKs on error. It does not persist keys, PINs or secrets.

The ESP32-S3 entropy adapter temporarily enables the SAR ADC entropy source,
calls `esp_fill_random`, and disables the source. Concurrent provider
calls are rejected. This is appropriate for the current offline firmware,
which has neither RF nor ADC clients. Coordinate exclusive ADC/RF ownership
before adding either feature. ESP-IDF's entropy activation API returns void,
so the provider cannot independently attest to hardware entropy quality.
There is no weak fallback. A smoke test checks two outputs for difference;
this does not validate entropy statistically.

The ESP32-S3 device HMAC adapter checks the selected key block 0–5 for
HMAC_UP purpose and read/write protection, then uses `esp_hmac_calculate`.
Unprovisioned or improperly protected blocks fail. The firmware performs
no eFuse writes. Actual HMAC operation with a protected root requires a
separately provisioned test device. Secure boot, flash encryption, signing
and permanent hardware configuration belong to a separate provisioning task.

## Testing

Run `./tools/test-crypto.sh` on the host. It builds the bundled Mbed TLS
sources and tests fixed derivation and AES-GCM vectors, wrong inputs,
tampered tags and ciphertext, unavailable providers and nonce requests.

On the device, open **TOTP**, scroll down and tap **Crypto self-test**.
The worker runs public fixtures, benchmarks PIN derivation with a public
mock root and reports an RNG smoke result. No key material is displayed
or logged. The benchmark is not an eFuse HMAC measurement.

References:
- [ESP-IDF v5.5 random number generation](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/system/random.html)
- [ESP-IDF v5.5 hardware HMAC](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/hmac.html)
- [RFC 5869](https://www.rfc-editor.org/rfc/rfc5869)
