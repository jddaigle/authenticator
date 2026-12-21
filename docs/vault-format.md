# Authenticated vault format V1

Issue #10 implements the bounded, portable snapshot codec in
`components/vault`. The codec is independent of filesystem, UI and ESP-IDF
drivers. It works with the existing crypto providers and account model.
The encrypted payload uses explicit length-prefixed binary records in place
of the proposed JSON schema. This avoids JSON escaping, duplicate property
handling, parser allocations and Base32 expansion within the vault codec.

## Limits and byte order

All integers are unsigned big-endian. Byte arrays are copied literally.
There is no padding or implicit alignment. Files are at most 524,288 bytes,
with 2–16 slots (exactly one recovery and at least one device) and up to
256 accounts. Counters start at 1 and must satisfy sequence >= generation >= 1.
All reserved bytes must be zero. Unknown versions, unknown types, invalid
parameters, duplicate slot IDs, duplicate device IDs, duplicate account IDs,
truncated fields and extra bytes are rejected.

### File header (48 bytes)

| Offset | Size | Value |
| --- | ---: | --- |
| 0 | 8 | ASCII `TOTPVLT` followed by NUL |
| 8 | 2 | Format version = 1 |
| 10 | 2 | Header plus slot table length = 48 + 116 × slot count |
| 12 | 16 | Random vault identifier |
| 28 | 8 | Snapshot sequence |
| 36 | 8 | Payload generation |
| 44 | 2 | Slot count |
| 46 | 2 | Reserved |

### Each slot (116 bytes)

| Offset | Size | Value |
| --- | ---: | --- |
| 0 | 1 | 1 = device, 2 = recovery |
| 1 | 1 | 1 = device PBKDF2/HMAC/HKDF, 2 = recovery HKDF |
| 2 | 2 | Reserved |
| 4 | 16 | Random slot identifier |
| 20 | 16 | Public device ID (nonzero for device, all zeros for recovery) |
| 36 | 4 | PBKDF2 iterations (10,000–1,000,000 for device, zero for recovery) |
| 40 | 16 | Random salt |
| 56 | 12 | AES-GCM nonce |
| 68 | 32 | Encrypted DEK |
| 100 | 16 | AES-GCM tag |

### Payload and manifest

Immediately after the slot table:

| Offset | Size | Value |
| --- | ---: | --- |
| 0 | 4 | Payload ciphertext length N |
| 4 | 12 | AES-GCM nonce |
| 16 | N | Ciphertext |
| 16 + N | 16 | AES-GCM tag |
| 32 + N | 32 | Manifest HMAC-SHA256 |

Total file size is 48 + 116 × slot count + 64 + N.

## Authenticated encryption

Generate the 32-byte DEK independently of the vault ID and credentials.
The caller generates and retains a separate random 32-byte recovery key
using the approved RNG provider. The caller must securely retain it outside
the snapshot. Each slot independently wraps the same DEK. Derive its KEK
according to [crypto.md](crypto.md).

The slot AAD is the two version bytes, then the 16 vault ID bytes, then
slot bytes 0 through 55 inclusive. The payload AAD is the two version
bytes, 16 vault ID bytes, one schema byte (1), eight payload-generation
bytes and four payload-length bytes. Each encryption requests a fresh
12-byte nonce from the RNG. The same DEK must never be used with a repeated
nonce. The RNG provider must supply cryptographically secure independent
bytes, including across power cycles. Payload edits additionally reject a
nonce equal to the immediately preceding payload nonce.

The manifest key is HKDF-SHA256 with IKM = DEK, salt = vault ID,
info = literal ASCII `TOTP-MANIFEST-v1` (no NUL), output length = 32.
The manifest is HMAC-SHA256 of every file byte preceding the MAC, in file
order. Mbed TLS performs the cryptographic operations and constant-time
MAC comparison. The format uses [HKDF (RFC 5869)](https://www.rfc-editor.org/rfc/rfc5869)
and [GCM (NIST SP 800-38D)](https://csrc.nist.gov/pubs/sp/800/38/d/final).

Before credentials are processed, inspect bounds and slot structure.
Inspection metadata is untrusted. Select a slot by type and public device
ID, derive the KEK from its stored parameters and authenticate the wrapped
DEK. Verify the manifest using that DEK, then authenticate and decrypt the
payload. Validate the decrypted schema before returning any plaintext or
DEK to the caller. Failures clear the output buffers for valid API arguments.

## Encrypted schema

| Offset | Size | Value |
| --- | ---: | --- |
| 0 | 1 | Schema version = 1 |
| 1 | 1 | Collection name byte length |
| 2 | 2 | Account count |
| 4 | variable | Collection name followed by account records |

Each account record is encoded as follows.

| Offset | Size | Value |
| --- | ---: | --- |
| 0 | 16 | Stable account identifier (caller generates randomly) |
| 16 | 1 | Algorithm (0 = SHA1, 1 = SHA256, 2 = SHA512) |
| 17 | 1 | Digits (6 or 8) |
| 18 | 1 | Period in seconds (15–120) |
| 19 | 1 | Issuer byte length |
| 20 | 1 | Account name byte length |
| 21 | 1 | Secret byte length |
| 22 | variable | Issuer, account name, raw secret bytes in order |

Collection name and account name are required, issuer is optional. Text
uses the existing TOTP field rules (valid UTF-8, 96 bytes max, no control
characters, colons or all-space nonempty fields). Secret length is 1–128.
There are no NUL terminators or stored OTP values. The maximum schema size
is 87,652 bytes. Account IDs remain stable across edits.

## Changes and ownership

Access changes match a device by public ID or match the single recovery
slot. A new device appends a slot if capacity permits. The matching slot
gets a fresh ID, salt, nonce and wrapped DEK. A device slot replacement
cannot lower its PBKDF2 count. Unaffected slots and the complete encrypted
payload record are copied byte-for-byte. Increment only snapshot sequence.
For an account or collection change, increment both counters and encrypt
the new payload with a fresh nonce under the existing DEK, copying all
slots exactly. Both operations authenticate the old snapshot manifest with
the DEK from a successful open and produce a new complete snapshot.

The caller supplies disjoint buffers with known sizes, checks every result
and clears plaintext, credentials and DEK with `vault_crypto_clear` on
lock, cancellation or error. No dynamic allocation or filesystem access
occurs in the format itself. The caller owns persistence, session checks
and rate limiting. File writes, readback verification and recovery ordering
are implemented in [vault transactions](vault-storage.md). Initialization and recovery-key presentation are later work.

Authenticated sequences identify snapshots but cannot prove freshness.
An attacker can delete or restore an earlier valid snapshot. Earlier backups
retain their old passwords, slots and deleted accounts. A recovery key and
a matching file grant access. A changed PIN or recovery key cannot revoke
an existing backup. Keep independent encrypted backups.

## Interoperability tests

Run `./tools/test-vault.sh` from the repository root. The deterministic
public fixture in `tests/host/vault_vector.h` is generated independently
with Python hashlib, hmac and cryptography by `tests/host/vault_vector.py`.
It contains one synthetic account, a mock root, PIN and recovery slot.
The C test compares the entire encrypted snapshot byte-for-byte and tests
both unlock methods, every-byte corruption, all truncated lengths,
duplicate slots, wrong credentials, cross-vault slot substitution, valid
manifest with invalid payload, access-only changes, new slot append,
payload edits, rollback and entropy failure.

Regenerate the fixture with
`python3 tests/host/vault_vector.py > tests/host/vault_vector.h`
using Python cryptography. The normal host test needs only the bundled
Mbed TLS sources and a C compiler. The fixture is exclusively test data.
