# Verified MicroSD transactions (#11)

The repository uses three reserved filenames in the root of an existing FAT32
volume.

| File | Role |
| --- | --- |
| `vault.dat` | Current verified snapshot |
| `vault.bak` | Previous verified snapshot |
| `vault.tmp` | Complete or interrupted candidate |

Every snapshot is a self-contained encrypted [V1 vault](vault-format.md).
All account and credential material remains encrypted on the card. The
repository never formats media or changes unrelated files. A legacy
`vault.bak.tmp` artifact is recognized and blocks root-level mutations until
reviewed. It is outside the three-file protocol.

## Normal save

A storage worker owns the mounted volume and a particular attachment token.
The caller provides the DEK obtained from the successful unlock, the exact
previous manifest MAC and a complete candidate produced by the vault codec.
The repository authenticates the candidate and current file, including the
payload schema, and requires a matching vault ID, exact current MAC and the
next sequence. It refuses a normal save while any temporary artifact exists.

1. Exclusively create `vault.tmp`. Write its bytes in bounded chunks,
   check short writes, call `f_sync`, close, reopen and read the file.
2. Verify its length, bytes, slot framing, manifest, payload GCM and schema
   with the unlocked DEK.
3. Remove an existing `vault.bak` only after both current and temporary
   snapshots have been verified. Rename `vault.dat` to `vault.bak`.
   Reopen and authenticate the backup against the exact previous MAC.
4. Rename `vault.tmp` to `vault.dat`. Reopen and authenticate the resulting
   current file against the candidate MAC. Report success only after this
   readback.

Any error stops the transaction immediately. Existing artifacts remain for
inspection. There is no automatic retry against a new attachment. The
application must use the exact committed snapshot as the basis for the next
edit.

During first initialization, all three paths must be absent and the candidate
must have sequence and generation 1. Steps 1–2 are the same. Since the
verified temporary file is the only known-good copy, exclusively create and
verify a second copy at `vault.dat` before removing `vault.tmp`. A failure
before the first complete verified write may leave no recoverable snapshot.

## Inspection and explicit recovery

The boot-time inspection checks the structure of all three files read-only,
including lengths, version, slot framing and file type. It reports absent,
malformed and structurally valid but unverified files. File presence alone
never implies recoverability, and inspection never trusts counter values
before authentication. A directory using a reserved filename is treated as
a conflict and is never removed.

| Observed paths | Action |
| --- | --- |
| All absent | Blank collection may be initialized after confirmation |
| Only temporary present | Interrupted initialization or save; authenticate temporary and explicitly promote if valid |
| Current missing or malformed, backup present | Authenticate backup before offering explicit restore |
| Current present, temporary present | Interrupted or ambiguous save; authenticate candidates and let the user choose |
| Current valid, no temporary | Normal unlock; previous backup may be available |

`vault_repo_scan` also accepts an already unlocked DEK and authenticates
the manifest, GCM payload and schema of each available file under that key.
If the user has credentials applicable to an older snapshot, read that
specific artifact and use `vault_open` to obtain its DEK first. The
repository does not compare untrusted generations or automatically choose a
snapshot. The caller checks authenticated counters and binds the user's
explicit confirmation to the selected snapshot's exact manifest MAC.

- **Restore backup.** Verify the selected backup against its confirmed MAC.
  Explicit backup selection permits discarding an abandoned temporary file.
  Stage a verified copy of the backup as temporary. If the current file also
  verifies under this DEK and has the same vault ID, rotate it into backup
  and promote temporary. Otherwise replace the missing, malformed or
  authentication-failed current while retaining the verified backup.
- **Promote temporary.** Verify the selected temporary against its confirmed
  MAC. If current verifies and shares its vault ID, rotate current as in a
  normal save. If current is missing or invalid, retain temporary until a
  newly created current copy has been written and verified. Existing backup
  is retained.
- **Keep current.** After explicit confirmation, `vault_repo_discard_temp`
  authenticates current against its exact MAC and removes temporary. This
  allows saving again following an interrupted update.

A verified current with a different vault ID causes a conflict rather than
rotation. Restoring an earlier snapshot deliberately restores its old
sequence, account data and key slots. Authentication establishes integrity,
while rollback remains possible.

## Worker and hardware integration

`vault_repository.c` implements the transaction protocol independently of
the filesystem. `sd_vault.c` implements the FatFs callbacks. A storage worker
uses `storage_vault_begin` to bind the repository to its current job and
attachment, then calls `storage_vault_end` on all exit paths. The next
health observation refreshes the inventory after mutations. Read and write
jobs share one lane. The card checks and worker epochs guard each operation
and disk write, including writes attempted during file close. Successful
worker-side SD status checks update the existing one-second health deadline
during longer transactions. Card removal or cancellation prevents later
mutations and stale result delivery. A cancelled write invalidates the mount
so a later request cannot flush dirty state left by the stale job.

The repository uses caller-owned, disjoint buffers. A workspace capable
of reading any allowed file requires at most 512 KiB of ciphertext storage
and 87,652 bytes of plaintext scratch. Verification clears plaintext scratch
before returning. The application owns credential and DEK lifecycle and
must clear these on lock/removal/cancellation. Future collection setup and
unlock handlers will call this worker API. They must dispatch
`APP_EVENT_SAVE_VERIFIED` only after success and `APP_EVENT_SAVE_FAILED`
on errors, using the original job epochs. The existing session reducer
already enforces the saving, storage-error and explicit backup confirmation
states. The diagnostic UI reports the artifact status and transaction test
progress. Production PIN entry and restore confirmation screens depend on
the subsequent collection setup and UI work.

## Automated and physical validation

Run `./tools/test-vault.sh`. The host repository test simulates failures
before every filesystem operation, after rename and removal, and at
individual create, write, flush, close and reopen/read boundaries. It
checks initialization, normal save, backup restore, temporary promotion,
sole-copy recovery, corrupt readback, full-card failure, unmounted and
read-only media, wrong credentials, mismatched confirmation and explicit
discard. It asserts that no operation follows a failed boundary and that
at least one authenticated snapshot survives interrupted updates in the
modeled filesystem. Initial interrupted creation may have only a partial
temporary file, which must block reinitialization. This test models power
loss between operations and partial candidate writes; it cannot model every
possible torn FAT sector or SD controller behavior.

On the device, insert a FAT32 test card and open **MicroSD**. Scroll to
**Run vault transaction test**. The worker exclusively creates an unused
`VTEST00`–`VTEST99` directory, creates a synthetic encrypted snapshot,
saves an updated payload, checks both generations, explicitly restores the
backup and checks both files again. The test uses a public mock device root
and random disposable recovery key. It removes only the three files inside
its own newly created directory and then removes that directory. Expect
**Vault transaction Pass**. The root-level vault and unrelated files are
untouched. If power or the card is removed during the test, an isolated test
directory may remain. Remove leftover VTEST directories manually from a
test card after verifying their identity. A subsequent test uses a fresh
directory.

Test report (2026-12-21): the format and repository host suites passed,
including all modeled failure boundaries. ESP-IDF compilation succeeded.
The firmware was flashed to the Waveshare Type B and the operator confirmed
the on-device vault transaction test passed. Physical interruption and
card-removal fault testing remain pending.

## Durability limits

FatFs flushes file state through `f_sync` and checks rename name collisions.
The SDMMC adapter uses synchronous sector writes and checks the card link
for `CTRL_SYNC`. File-level readback verifies what the card returns at that
time. FAT32 metadata operations and SD firmware buffering cannot guarantee
atomicity or durability through arbitrary loss of power. A rename may fail
partway through FAT directory updates, or card firmware may lose previously
acknowledged writes. Preserve external encrypted backups and never rely on
the on-card backup as the only copy. No secure erase of previous snapshots
is attempted. [FatFs sync reference](https://elm-chan.org/fsw/ff/doc/sync.html)
and [rename reference](https://elm-chan.org/fsw/ff/doc/rename.html).
