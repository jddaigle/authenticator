#pragma once
#include <stdint.h>

static inline uint64_t read_be(const uint8_t *data, unsigned bytes)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < bytes; i++) value = (value << 8) | data[i];
    return value;
}

static inline void write_be(uint8_t *data, unsigned bytes, uint64_t value)
{
    while (bytes) {
        data[--bytes] = (uint8_t)value;
        value >>= 8;
    }
}
