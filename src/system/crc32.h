#ifndef CRC32_H
#define CRC32_H

#include <stddef.h>
#include <stdint.h>

// CRC-32 (the one used by zip, Ethernet, PNG and Python's zlib.crc32).
uint32_t crc32(const void *data, size_t len);

#endif
