/* DEFLATE (RFC 1951) and gzip (RFC 1952) decompression.
 *
 * The public surface is two functions and a buffer. Everything else - the bit
 * reader, the Huffman tables, the window copy - is an implementation detail of
 * this file, because a decompressor has exactly one job and the caller should
 * not have to know how it does it.
 */
#ifndef INFLATE_H
#define INFLATE_H

#include <stddef.h>

/* A growable byte buffer. The caller owns data and must free it. */
typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} buffer;

/* Result codes. Negative values are failures, and the message is in *err. */
#define INFLATE_OK 0
#define INFLATE_ERR_TRUNCATED -1
#define INFLATE_ERR_BAD_BLOCK -2
#define INFLATE_ERR_BAD_HUFFMAN -3
#define INFLATE_ERR_BAD_DISTANCE -4
#define INFLATE_ERR_OUT_OF_MEMORY -5
#define INFLATE_ERR_BAD_GZIP -6
#define INFLATE_ERR_CRC -7
#define INFLATE_ERR_SIZE -8

/* Decompresses a raw DEFLATE stream (no header, no checksum) into out. */
int inflate_raw(const unsigned char *in, size_t in_len, buffer *out, const char **err);

/* Decompresses a gzip member: header, DEFLATE stream, CRC32 and length check. */
int gunzip(const unsigned char *in, size_t in_len, buffer *out, const char **err);

/* CRC-32 as gzip uses it (IEEE polynomial, reflected). */
unsigned long crc32_bytes(const unsigned char *data, size_t len);

/* Frees the buffer and resets it. */
void buffer_free(buffer *b);

#endif /* INFLATE_H */
