/* CRC-32, the gzip variant: reflected, polynomial 0xEDB88320.
 *
 * The table is built once on first use. A table costs 1 KiB and turns the inner
 * loop into one lookup and one xor per byte, instead of eight bit operations.
 */

#include <stdint.h>

#include "inflate.h"

static uint32_t table[256];
static int table_ready = 0;

static void build_table(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        table[i] = c;
    }
    table_ready = 1;
}

unsigned long crc32_bytes(const unsigned char *data, size_t len) {
    if (!table_ready) build_table();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return (unsigned long)(crc ^ 0xFFFFFFFFu);
}
