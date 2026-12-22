# Application lifecycle

The device still boots into the hardware diagnostics. The application controller
runs on the main task alongside LVGL and owns a card, session and view epoch.
The session reducer is independent of ESP-IDF and LVGL. It takes typed events
and monotonic time, validates transition preconditions, and returns effects to
the controller. Card classification, collection setup and vault authentication now supply worker events. The account list, manual provisioning, editing and deletion now use authenticated
snapshots and verified saves. The camera worker supplies bounded TOTP QR results to the same account
confirmation state. Recovery-key scanning remains future work.

| Boundary | Owns |
| --- | --- |
| Session reducer | Application state, setup context, access gates, retry and inactivity deadlines, and epochs |
| Main-task controller | Monotonic clock, lifecycle effects, worker invalidation and delivery to application code |
| Worker coordinator | Bounded storage, camera and KDF lanes. Storage reads and writes share a lane |
| Collection coordinator | PIN setup and unlock, one-time recovery data, worker-owned encrypted file transfer, session DEK lifecycle |
| Vault codec | Bounded binary snapshots, authenticated key slots, manifest and encrypted account payload |
| Camera scanner | OV5640 frame ownership, bounded grayscale preview, quirc decoding and epoch-gated parsed account transfer |
| Device adapters | Actual SD mount, RTC, camera and driver operations |
| LVGL UI | Rendering and user interaction on the main task |

## Events and cancellation

A job and its completion carry the epochs captured at submission. Report a card
removal before reporting a new insertion, even when both observations occur in
the same tick. This ensures that an SD card replacement invalidates prior work.
Lock, reset, removal, media failure and activity expiry end access. Cancellation
and view changes invalidate work that belonged to the previous interaction.
A late worker result is discarded before it can cause a transition or update a
screen. Worker handlers check that a job is current before starting I/O and
again before mutations. The SD adapter must bind a mutation to the mount and
card identity established for that operation. It must never remount and retry
a pending write against newly inserted media.

In-flight device calls can finish after cancellation. Epochs prevent their
results from reaching a later session. They do not undo a physical write that
the driver has already accepted. The Type B socket has no wired card-detect or write-protect switch. The storage worker owns a persistent SDMMC attachment and FatFs disk driver. Health checks run every 250 ms when present and every 1000 ms otherwise. The main task invalidates the session if the most recent health result is a second old. Each new attachment has a new token. The disk driver refuses writes unless the current worker request and card link are valid, including writes caused by close or cleanup. It never reinitializes a card during a write. Worker-side status checks refresh the health deadline during transactions. The [three-file transaction protocol](vault-storage.md) verifies staging and supports explicit backup recovery.

Read-only inspection checks FAT32, capacity, CSD write-protect flags and known vault filenames. Existing current snapshots enter a collection-detected state pending authentication. Missing or malformed current snapshots and ambiguous staging enter the recovery-review state. Structural inspection is read-only and cannot establish trust. Blank media can reach setup state, but creation is deferred to #12. Fast physical swaps between successful checks are not independently observable; the observed interval since last successful response is logged on invalidation.
The hardware diagnostic retains its current explicit MicroSD test button and
uses the serialized storage worker. Diagnostic and application completions
have separate polling endpoints on that shared lane. The vault transaction diagnostic uses a private test directory. There is no background
formatting or root-level vault initialization.

## Timing and data ownership

Idle and retry delays use elapsed monotonic time. Idle defaults to 30 seconds
and can be overridden when the controller is initialized. Clock trust is
separate application state. An RTC correction cannot grant authentication or
change a retry or inactivity deadline. Code display requires an authenticated
session, a current card and trusted time.

The reducer stores state and counters only. The collection coordinator and storage adapters own their sensitive buffers. A bounded worker transfer slot moves encrypted snapshots between storage and KDF workers, keyed by card and session epochs. The main task retains the authenticated DEK and account model. A separate candidate
model replaces it only after verified storage commit. Visible rows own bounded
TOTP caches, which clear on lock and invalid time. Register a main-task cleanup handler
for the controller's clear-input and clear-session effects. Workers separately
clear their bounded request and result copies after use or cancellation.
Callers must clear buffers they retain after polling a result. The diagnostic
screen uses no credential or vault buffers.
