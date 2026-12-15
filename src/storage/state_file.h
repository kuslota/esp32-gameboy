#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STATE_MANUAL_SLOT_COUNT 3u
#define STATE_FILE_MAX_PAYLOAD (1024u * 1024u)

typedef enum {
    STATE_FILE_OK = 0,
    STATE_FILE_MISSING,
    STATE_FILE_IO_ERROR,
    STATE_FILE_INVALID,
    STATE_FILE_WRONG_ROM,
    STATE_FILE_WRONG_SIZE,
} state_file_status_t;

/* CRC-32/ISO-HDLC, suitable for a stable ROM identity across targets. */
uint32_t state_file_crc32(const void *data, size_t size);

state_file_status_t state_file_write(const char *path, uint32_t rom_crc32,
                                     uint32_t rom_size, const uint8_t *payload,
                                     size_t payload_size);
state_file_status_t state_file_read(const char *path, uint32_t rom_crc32,
                                    uint32_t rom_size, uint8_t *payload,
                                    size_t exact_payload_size);

/* Slot 0 uses the original automatic state path. Slots 1..3 append .1..3.
 * Returns false for invalid arguments or insufficient capacity. */
bool state_file_slot_path(const char *auto_path, unsigned slot, char *out, size_t capacity);
state_file_status_t state_file_slot_write(const char *auto_path, unsigned slot,
    uint32_t rom_crc32, uint32_t rom_size, const uint8_t *payload, size_t payload_size);
state_file_status_t state_file_slot_read(const char *auto_path, unsigned slot,
    uint32_t rom_crc32, uint32_t rom_size, uint8_t *payload, size_t exact_payload_size);
/* Validates the complete state, including backup recovery, like slot_read.
 * Missing slots return OK with *exists false. */
state_file_status_t state_file_slot_exists(const char *auto_path, unsigned slot,
    uint32_t rom_crc32, uint32_t rom_size, size_t exact_payload_size, bool *exists);

#ifdef __cplusplus
}
#endif
