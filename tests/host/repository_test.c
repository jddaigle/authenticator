#include "vault_repository.h"
#include "vault_vector.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { BUFFER = 1024 };

typedef struct {
    bool present;
    size_t length;
    uint8_t data[BUFFER];
} image_t;

typedef struct {
    image_t files[VAULT_FILE_COUNT];
    unsigned steps;
    unsigned fail_at;
    vault_repo_result_t failure;
    bool corrupt_stage;
    bool read_only;
    bool mounted;
} medium_t;

static vault_repo_result_t step(medium_t *medium, bool write)
{
    medium->steps++;
    if (!medium->mounted) return VAULT_REPO_CANCELLED;
    if (write && medium->read_only) return VAULT_REPO_READ_ONLY;
    if (medium->steps == medium->fail_at) return medium->failure;
    return VAULT_REPO_OK;
}

static vault_repo_result_t exists(void *context, vault_file_t file)
{
    medium_t *medium = context;
    vault_repo_result_t result = step(medium, false);
    if (result != VAULT_REPO_OK) return result;
    return medium->files[file].present ? VAULT_REPO_OK : VAULT_REPO_MISSING;
}

static vault_repo_result_t read_file(void *context, vault_file_t file, uint8_t *out, size_t capacity, size_t *length)
{
    medium_t *medium = context;
    vault_repo_result_t result = exists(context, file);
    if (result != VAULT_REPO_OK) return result;
    const image_t *image = &medium->files[file];
    if (image->length > capacity) return VAULT_REPO_CAPACITY;
    result = step(medium, false); // Open.
    if (result != VAULT_REPO_OK) return result;
    result = step(medium, false); // Read.
    if (result != VAULT_REPO_OK) return result;
    memcpy(out, image->data, image->length);
    *length = image->length;
    return step(medium, false); // Close.
}

static vault_repo_result_t stage(void *context, vault_file_t file, const uint8_t *data, size_t length)
{
    medium_t *medium = context;
    assert((file == VAULT_FILE_TEMP || file == VAULT_FILE_CURRENT) && length <= BUFFER);
    vault_repo_result_t result = step(medium, true); // Exclusive create.
    if (result != VAULT_REPO_OK) return result;
    image_t *image = &medium->files[file];
    if (image->present) return VAULT_REPO_CONFLICT;
    image->present = true;
    image->length = 0;
    result = step(medium, true); // First write, which can leave a prefix.
    if (result != VAULT_REPO_OK) return result;
    memcpy(image->data, data, length / 2);
    image->length = length / 2;
    result = step(medium, true); // Remaining write (including full-card failure).
    if (result != VAULT_REPO_OK) return result;
    memcpy(image->data, data, length);
    image->length = length;
    if (medium->corrupt_stage) image->data[length / 2] ^= 1;
    result = step(medium, true); // Flush.
    if (result != VAULT_REPO_OK) return result;
    return step(medium, true); // Close.
}

static vault_repo_result_t rename_file(void *context, vault_file_t source, vault_file_t destination)
{
    medium_t *medium = context;
    vault_repo_result_t result = step(medium, true);
    if (result != VAULT_REPO_OK) return result;
    assert(medium->files[source].present && !medium->files[destination].present);
    medium->files[destination] = medium->files[source];
    medium->files[source].present = false;
    return step(medium, true); // Error after a completed rename.
}

static vault_repo_result_t remove_file(void *context, vault_file_t file)
{
    medium_t *medium = context;
    vault_repo_result_t result = step(medium, true);
    if (result != VAULT_REPO_OK) return result;
    assert(medium->files[file].present);
    medium->files[file].present = false;
    return step(medium, true); // Error after a completed unlink.
}

static vault_repository_t repository(medium_t *medium)
{
    return (vault_repository_t){medium, exists, read_file, stage, rename_file, remove_file};
}

static void place(medium_t *medium, vault_file_t file, const uint8_t *data, size_t length)
{
    medium->files[file].present = true;
    medium->files[file].length = length;
    memcpy(medium->files[file].data, data, length);
}

static bool rng(void *context, uint8_t *out, size_t length)
{
    unsigned *counter = context;
    memset(out, ++*counter, length);
    return true;
}

static void assert_image(const medium_t *medium, vault_file_t file, const uint8_t *data, size_t length)
{
    assert(medium->files[file].present && medium->files[file].length == length);
    assert(!memcmp(medium->files[file].data, data, length));
}

static unsigned verify_survivors(medium_t *medium, vault_repo_workspace_t *workspace,
                                  const uint8_t *dek)
{
    medium->fail_at = 0;
    medium->mounted = true;
    vault_repository_t repo = repository(medium);
    vault_repo_inventory_t inventory;
    assert(vault_repo_scan(&repo, workspace, dek, &inventory) == VAULT_REPO_OK);
    unsigned verified = 0;
    for (unsigned i = 0; i < VAULT_FILE_COUNT; i++) {
        if (inventory.files[i].state == VAULT_ARTIFACT_VERIFIED) verified++;
    }
    return verified;
}

int main(void)
{
    uint8_t dek[32], recovery_key[32], scratch[BUFFER], plaintext[BUFFER], payload[BUFFER];
    memset(dek, 2, sizeof(dek));
    memset(recovery_key, 0xd1, sizeof(recovery_key));
    vault_access_t recovery = {.type = VAULT_RECOVERY, .secret = recovery_key};
    vault_info_t info;
    const uint8_t *first = expected_snapshot;
    size_t first_length = sizeof(expected_snapshot);
    const uint8_t *first_mac = first + first_length - VAULT_MANIFEST_BYTES;
    assert(vault_open(first, first_length, &recovery, dek, plaintext, sizeof(plaintext), &info) == VAULT_OK);

    uint8_t second[BUFFER], third[BUFFER];
    size_t second_length, third_length, payload_length;
    unsigned counter = 20;
    assert(vault_payload_encode("Second", NULL, 0, payload, sizeof(payload), &payload_length) == VAULT_OK);
    assert(vault_set_payload(rng, &counter, first, first_length, dek, payload, payload_length,
        second, sizeof(second), &second_length) == VAULT_OK);
    const uint8_t *second_mac = second + second_length - VAULT_MANIFEST_BYTES;
    assert(vault_payload_encode("Third", NULL, 0, payload, sizeof(payload), &payload_length) == VAULT_OK);
    assert(vault_set_payload(rng, &counter, second, second_length, dek, payload, payload_length,
        third, sizeof(third), &third_length) == VAULT_OK);
    const uint8_t *third_mac = third + third_length - VAULT_MANIFEST_BYTES;

    vault_repo_workspace_t workspace = {scratch, sizeof(scratch), plaintext, sizeof(plaintext)};
    medium_t empty = {.mounted = true};
    medium_t medium = empty;
    vault_repository_t repo = repository(&medium);
    assert(vault_repo_save(&repo, &workspace, dek, first, first_length, NULL) == VAULT_REPO_OK);
    unsigned init_steps = medium.steps;
    assert_image(&medium, VAULT_FILE_CURRENT, first, first_length);
    assert(!medium.files[VAULT_FILE_TEMP].present && !medium.files[VAULT_FILE_BACKUP].present);
    assert(vault_repo_save(&repo, &workspace, dek, second, second_length, first_mac) == VAULT_REPO_OK);
    medium_t original = medium;
    original.steps = 0;
    assert_image(&medium, VAULT_FILE_CURRENT, second, second_length);
    assert_image(&medium, VAULT_FILE_BACKUP, first, first_length);
    medium.steps = 0;
    assert(vault_repo_save(&repo, &workspace, dek, third, third_length, second_mac) == VAULT_REPO_OK);
    unsigned save_steps = medium.steps;
    assert_image(&medium, VAULT_FILE_CURRENT, third, third_length);
    assert_image(&medium, VAULT_FILE_BACKUP, second, second_length);
    assert(!medium.files[VAULT_FILE_TEMP].present);
    medium_t committed = medium;
    committed.steps = 0;

    // Interrupt each filesystem boundary before/after durable operations.
    const vault_repo_result_t failures[] = {VAULT_REPO_IO, VAULT_REPO_CANCELLED, VAULT_REPO_FULL};
    for (size_t f = 0; f < sizeof(failures) / sizeof(failures[0]); f++) {
        for (unsigned i = 1; i <= save_steps; i++) {
            medium = original;
            medium.fail_at = i;
            medium.failure = failures[f];
            assert(vault_repo_save(&repo, &workspace, dek, third, third_length, second_mac) != VAULT_REPO_OK);
            assert(medium.steps == i); // No subsequent mutation after failure.
            assert(verify_survivors(&medium, &workspace, dek) >= 1);
        }
        for (unsigned i = 1; i <= init_steps; i++) {
            medium = empty;
            medium.fail_at = i;
            medium.failure = failures[f];
            assert(vault_repo_save(&repo, &workspace, dek, first, first_length, NULL) != VAULT_REPO_OK);
            assert(medium.steps == i);
            medium.fail_at = 0;
            vault_repo_inventory_t inventory;
            assert(vault_repo_scan(&repo, &workspace, NULL, &inventory) == VAULT_REPO_OK);
            if (medium.files[VAULT_FILE_TEMP].present)
                assert(vault_repo_save(&repo, &workspace, dek, first, first_length, NULL) == VAULT_REPO_CONFLICT);
        }
    }

    medium = original;
    medium.corrupt_stage = true;
    assert(vault_repo_save(&repo, &workspace, dek, third, third_length, second_mac) == VAULT_REPO_AUTH);
    assert_image(&medium, VAULT_FILE_CURRENT, second, second_length);
    assert_image(&medium, VAULT_FILE_BACKUP, first, first_length);

    medium = original;
    medium.mounted = false;
    assert(vault_repo_save(&repo, &workspace, dek, third, third_length, second_mac) == VAULT_REPO_CANCELLED);
    medium = original;
    medium.read_only = true;
    assert(vault_repo_save(&repo, &workspace, dek, third, third_length, second_mac) == VAULT_REPO_READ_ONLY);
    assert_image(&medium, VAULT_FILE_CURRENT, second, second_length);
    medium = original;
    assert(vault_repo_save(&repo, &workspace, dek, third, third_length, first_mac) == VAULT_REPO_CONFLICT);
    dek[0] ^= 1;
    assert(vault_repo_save(&repo, &workspace, dek, third, third_length, second_mac) == VAULT_REPO_AUTH);
    dek[0] ^= 1;
    assert(!medium.files[VAULT_FILE_TEMP].present);

    // Explicit backup restore swaps current and backup. Selecting tmp promotes it.
    medium = committed;
    assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_BACKUP, second_mac) == VAULT_REPO_OK);
    unsigned restore_steps = medium.steps;
    assert_image(&medium, VAULT_FILE_CURRENT, second, second_length);
    assert_image(&medium, VAULT_FILE_BACKUP, third, third_length);
    medium_t interrupted = original;
    place(&interrupted, VAULT_FILE_TEMP, third, third_length);
    medium = interrupted;
    assert(vault_repo_save(&repo, &workspace, dek, third, third_length, second_mac) == VAULT_REPO_CONFLICT);
    medium.steps = 0;
    assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_TEMP, third_mac) == VAULT_REPO_OK);
    unsigned promote_steps = medium.steps;
    assert_image(&medium, VAULT_FILE_CURRENT, third, third_length);
    assert_image(&medium, VAULT_FILE_BACKUP, second, second_length);
    for (size_t f = 0; f < sizeof(failures) / sizeof(failures[0]); f++) {
        for (unsigned i = 1; i <= restore_steps; i++) {
            medium = committed;
            medium.fail_at = i;
            medium.failure = failures[f];
            assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_BACKUP, second_mac) != VAULT_REPO_OK);
            assert(medium.steps == i);
            assert(verify_survivors(&medium, &workspace, dek) >= 1);
        }
        for (unsigned i = 1; i <= promote_steps; i++) {
            medium = interrupted;
            medium.fail_at = i;
            medium.failure = failures[f];
            assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_TEMP, third_mac) != VAULT_REPO_OK);
            assert(medium.steps == i);
            assert(verify_survivors(&medium, &workspace, dek) >= 1);
        }
    }

    medium = original;
    medium.files[VAULT_FILE_CURRENT].data[300] ^= 1;
    assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_BACKUP, second_mac) == VAULT_REPO_CONFLICT);
    assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_BACKUP, first_mac) == VAULT_REPO_OK);
    assert_image(&medium, VAULT_FILE_CURRENT, first, first_length);
    assert_image(&medium, VAULT_FILE_BACKUP, first, first_length);
    medium = interrupted;
    assert(vault_repo_discard_temp(&repo, &workspace, dek, first_mac) == VAULT_REPO_CONFLICT);
    assert(vault_repo_discard_temp(&repo, &workspace, dek, second_mac) == VAULT_REPO_OK);
    assert(!medium.files[VAULT_FILE_TEMP].present);
    assert_image(&medium, VAULT_FILE_CURRENT, second, second_length);
    medium = empty;
    place(&medium, VAULT_FILE_TEMP, first, first_length);
    medium_t sole_temp = medium;
    assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_TEMP, first_mac) == VAULT_REPO_OK);
    assert_image(&medium, VAULT_FILE_CURRENT, first, first_length);

    unsigned sole_steps = medium.steps;
    for (unsigned i = 1; i <= sole_steps; i++) {
        medium = sole_temp;
        medium.fail_at = i;
        medium.failure = VAULT_REPO_CANCELLED;
        assert(vault_repo_restore(&repo, &workspace, dek, VAULT_FILE_TEMP, first_mac) != VAULT_REPO_OK);
        assert(verify_survivors(&medium, &workspace, dek) >= 1);
    }

    printf("PASS: repository fault injection (%u initialization, %u save, %u backup restore, %u temporary restore boundaries; three failure modes; %u sole-copy restore boundaries)\n",
           init_steps, save_steps, restore_steps, promote_steps, sole_steps);
    return 0;
}
