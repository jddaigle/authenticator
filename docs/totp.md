# Account provisioning and TOTP (#8)

The component implements RFC 6238 (T0 = 0) with RFC 4226 dynamic truncation.
HMAC is provided by the Mbed TLS library bundled with ESP-IDF v5.5.7. The
account model uses decoded secret bytes, UTF-8 issuer/account labels and
explicit algorithm, digit and period settings. It limits a secret to
128 bytes, each label to 96 UTF-8 bytes, and a provisioning URI to 2048 bytes.

Defaults are SHA1, six digits and a 30-second period. SHA256 and SHA512,
eight digits and periods of 15–120 seconds are supported. Counters and time
are 64-bit. Negative timestamps and invalid settings are rejected.

The parser accepts `otpauth://totp/` URIs with secret, issuer, algorithm,
digits and period parameters. It decodes percent escapes once, preserves
literal plus characters, rejects malformed UTF-8 and control characters,
and requires issuer consistency between the label and query. Unknown
parameters, duplicate parameters, HOTP and migration URIs are rejected.
Base32 accepts either case and optional canonical padding, with zero
unused trailing bits. Manual entry additionally accepts ASCII space and
hyphen separators. A matching issuer/account pair can be detected by
`totp_same_identity`; the future account controller decides how to confirm
or reject duplicates.

Use `totp_refresh` on the main task with the authenticated session and
current epoch. It refuses output while the card is absent, the clock is
invalid, the session is locked or the epoch is stale. A cache belongs to
one logical account. Change its revision whenever account data changes.
The cache reuses a code within the same time counter and reports the
remaining seconds. Account and cached output buffers must be cleared by
their owner on cancellation or lock; explicit secure clearing functions
are provided. No account secrets are persisted or logged by this module.
The UI, RTC trust and authenticated vault integration remain separate work.

## Verification

Run `./tools/test-totp.sh` with a C compiler and the pinned ESP-IDF checkout.
The host suite compiles the same Mbed TLS digest implementation with a
minimal host configuration. It checks all 18 RFC 6238 Appendix B vectors,
ten RFC 4226 vectors, leading zeros, period boundaries and post-2038 time,
URI/manual validation and stale/denied sessions. See
[validation results](../VALIDATION.md).

References:
- [RFC 6238](https://www.rfc-editor.org/rfc/rfc6238)
- [RFC 4226](https://www.rfc-editor.org/rfc/rfc4226)
- [RFC 4648](https://www.rfc-editor.org/rfc/rfc4648)
- [Key URI Format](https://github.com/google/google-authenticator/wiki/Key-Uri-Format)

## Device diagnostic screen

Select **TOTP** on the hardware diagnostic dashboard. The self-test runs
at startup and can be repeated with **Run self-test**. It executes the
18 TOTP vectors, 10 HOTP vectors, and nine provisioning checks on the target.
The live six-digit code uses the fixed public RFC SHA1 test key, encoded as
`GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ` in Base32, with a 30-second period.
Set UTC on the System tab first if the RTC lost power. Compare the demo
with an independent RFC-compatible authenticator configured with this public
test key and the same UTC time. The diagnostic has no input for actual
account secrets and uses an isolated synthetic session for this fixture.
