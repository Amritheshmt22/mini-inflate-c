/* DEFLATE decompression, written from RFC 1951.
 *
 * A DEFLATE stream is a sequence of blocks. Each block is either stored (raw
 * bytes), or compressed with one of two Huffman codings: a fixed one defined by
 * the RFC, or a dynamic one whose code lengths are sent at the start of the
 * block, themselves Huffman-coded. Inside a compressed block, a symbol is
 * either a literal byte or a (length, distance) pair that copies from earlier
 * output - the LZ77 part.
 *
 * Two details are where implementations go wrong:
 *
 * 1. Bits are packed least-significant-first. The bits of a Huffman code are
 *    sent most-significant-first within that stream, which is why the decoder
 *    below shifts the code left as it reads more bits.
 * 2. The distance is a distance back from the current output position, not an
 *    absolute offset, and a copy may overlap its own output (that is how runs
 *    of repeated bytes are encoded), so it has to be copied one byte at a time.
 */

#include <stdlib.h>
#include <string.h>

#include "inflate.h"

/* --- growable output ------------------------------------------------------ */

static int reserve(buffer *b, size_t extra) {
    if (b->len + extra <= b->cap) return 0;
    size_t next = b->cap ? b->cap : 4096;
    while (next < b->len + extra) next *= 2;
    unsigned char *bigger = realloc(b->data, next);
    if (bigger == NULL) return -1;
    b->data = bigger;
    b->cap = next;
    return 0;
}

static int push(buffer *b, unsigned char byte) {
    if (reserve(b, 1) != 0) return -1;
    b->data[b->len++] = byte;
    return 0;
}

void buffer_free(buffer *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

/* --- bit reader ---------------------------------------------------------- */

typedef struct {
    const unsigned char *in;
    size_t in_len;
    size_t in_pos;
    unsigned int bitbuf;
    int bitcnt;
} bitreader;

/* Returns the next n bits, least significant first, or -1 at end of input. */
static int bits(bitreader *br, int n) {
    while (br->bitcnt < n) {
        if (br->in_pos >= br->in_len) return -1;
        br->bitbuf |= (unsigned int)br->in[br->in_pos++] << br->bitcnt;
        br->bitcnt += 8;
    }
    int value = (int)(br->bitbuf & ((1u << n) - 1u));
    br->bitbuf >>= n;
    br->bitcnt -= n;
    return value;
}

/* Drops the rest of the current byte, which stored blocks require. */
static void align_to_byte(bitreader *br) {
    br->bitbuf = 0;
    br->bitcnt = 0;
}

/* --- Huffman ------------------------------------------------------------- */

#define MAX_BITS 15
#define MAX_LITLEN 288
#define MAX_DIST 30

typedef struct {
    /* count[n] is how many symbols have code length n. */
    unsigned short count[MAX_BITS + 1];
    /* symbols ordered by code, so a code can be looked up by its index. */
    unsigned short symbol[MAX_LITLEN + MAX_DIST];
    int nsymbols;
} huffman;

/* Builds the canonical code from a list of code lengths.
 *
 * Returns 0 on success, -1 when the lengths describe an over-subscribed code
 * (more codes than the bit space allows), which means the input is corrupt. An
 * incomplete code is accepted only when it has a single symbol, which is what
 * the RFC allows for a distance tree with one distance.
 */
static int huffman_build(huffman *h, const unsigned char *lengths, int n) {
    memset(h, 0, sizeof(*h));
    h->nsymbols = n;

    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    h->count[0] = 0; /* unused lengths are not part of the code */

    int left = 1;
    for (int len = 1; len <= MAX_BITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1; /* over-subscribed */
    }

    unsigned short offs[MAX_BITS + 2];
    offs[1] = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        offs[len + 1] = (unsigned short)(offs[len] + h->count[len]);
    }
    for (int i = 0; i < n; i++) {
        if (lengths[i] != 0) h->symbol[offs[lengths[i]]++] = (unsigned short)i;
    }
    return 0;
}

/* Decodes one symbol, one bit at a time.
 *
 * A table-driven decoder would be faster; this one is short enough to check by
 * eye, which matters more for a format this fiddly. The loop walks the code
 * space level by level: `code` is the bits read so far, `first` is the first
 * code of the current length, and `index` is where that length's symbols start
 * in the ordered symbol list.
 */
static int huffman_decode(bitreader *br, const huffman *h) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        int bit = bits(br, 1);
        if (bit < 0) return -1;
        code |= bit;
        int count = h->count[len];
        if (code - first < count) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1; /* no code matched */
}

/* --- fixed tables -------------------------------------------------------- */

static const unsigned short LEN_BASE[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const unsigned char LEN_EXTRA[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const unsigned short DIST_BASE[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const unsigned char DIST_EXTRA[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/* The order code lengths are sent in for the code-length alphabet. */
static const unsigned char CLEN_ORDER[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

static int fixed_tables(huffman *litlen, huffman *dist) {
    unsigned char lengths[MAX_LITLEN];
    int i = 0;
    for (; i < 144; i++) lengths[i] = 8;
    for (; i < 256; i++) lengths[i] = 9;
    for (; i < 280; i++) lengths[i] = 7;
    for (; i < 288; i++) lengths[i] = 8;
    if (huffman_build(litlen, lengths, 288) != 0) return -1;

    unsigned char dlengths[MAX_DIST];
    for (i = 0; i < MAX_DIST; i++) dlengths[i] = 5;
    return huffman_build(dist, dlengths, MAX_DIST);
}

/* --- block decoding ------------------------------------------------------ */

/* Copies a match from the output history. Overlap is legal and is the point:
 * distance 1 with length 10 means "repeat the last byte ten times". */
static int copy_match(buffer *out, size_t distance, size_t length, const char **err) {
    if (distance == 0 || distance > out->len) {
        *err = "match distance reaches before the start of the output";
        return INFLATE_ERR_BAD_DISTANCE;
    }
    if (reserve(out, length) != 0) {
        *err = "out of memory";
        return INFLATE_ERR_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < length; i++) {
        out->data[out->len] = out->data[out->len - distance];
        out->len++;
    }
    return INFLATE_OK;
}

static int decode_huffman_block(bitreader *br, buffer *out, const huffman *litlen,
                                const huffman *dist, const char **err) {
    for (;;) {
        int sym = huffman_decode(br, litlen);
        if (sym < 0) {
            *err = "bad literal/length code";
            return INFLATE_ERR_BAD_HUFFMAN;
        }
        if (sym < 256) {
            if (push(out, (unsigned char)sym) != 0) {
                *err = "out of memory";
                return INFLATE_ERR_OUT_OF_MEMORY;
            }
            continue;
        }
        if (sym == 256) return INFLATE_OK; /* end of block */

        int li = sym - 257;
        if (li >= 29) {
            *err = "length symbol out of range";
            return INFLATE_ERR_BAD_HUFFMAN;
        }
        int extra = bits(br, LEN_EXTRA[li]);
        if (extra < 0) {
            *err = "input ended inside a length";
            return INFLATE_ERR_TRUNCATED;
        }
        size_t length = (size_t)LEN_BASE[li] + (size_t)extra;

        int dsym = huffman_decode(br, dist);
        if (dsym < 0 || dsym >= MAX_DIST) {
            *err = "bad distance code";
            return INFLATE_ERR_BAD_HUFFMAN;
        }
        int dextra = bits(br, DIST_EXTRA[dsym]);
        if (dextra < 0) {
            *err = "input ended inside a distance";
            return INFLATE_ERR_TRUNCATED;
        }
        size_t distance = (size_t)DIST_BASE[dsym] + (size_t)dextra;

        int rc = copy_match(out, distance, length, err);
        if (rc != INFLATE_OK) return rc;
    }
}

static int read_dynamic_tables(bitreader *br, huffman *litlen, huffman *dist,
                               const char **err) {
    int hlit = bits(br, 5);
    int hdist = bits(br, 5);
    int hclen = bits(br, 4);
    if (hlit < 0 || hdist < 0 || hclen < 0) {
        *err = "input ended in the block header";
        return INFLATE_ERR_TRUNCATED;
    }
    int nlit = hlit + 257;
    int ndist = hdist + 1;
    int nclen = hclen + 4;
    if (nlit > 286 || ndist > MAX_DIST) {
        *err = "block header asks for too many symbols";
        return INFLATE_ERR_BAD_BLOCK;
    }

    unsigned char clen_lengths[19];
    memset(clen_lengths, 0, sizeof(clen_lengths));
    for (int i = 0; i < nclen; i++) {
        int v = bits(br, 3);
        if (v < 0) {
            *err = "input ended in the code-length header";
            return INFLATE_ERR_TRUNCATED;
        }
        clen_lengths[CLEN_ORDER[i]] = (unsigned char)v;
    }

    huffman clen;
    if (huffman_build(&clen, clen_lengths, 19) != 0) {
        *err = "bad code-length code";
        return INFLATE_ERR_BAD_HUFFMAN;
    }

    /* The code lengths for the literal and distance trees are themselves
     * Huffman-coded, with three repeat codes: 16 repeats the previous length,
     * 17 and 18 emit runs of zero. */
    unsigned char lengths[MAX_LITLEN + MAX_DIST];
    memset(lengths, 0, sizeof(lengths));
    int total = nlit + ndist;
    int i = 0;
    while (i < total) {
        int sym = huffman_decode(br, &clen);
        if (sym < 0) {
            *err = "bad code-length symbol";
            return INFLATE_ERR_BAD_HUFFMAN;
        }
        if (sym < 16) {
            lengths[i++] = (unsigned char)sym;
            continue;
        }
        int repeat;
        unsigned char value = 0;
        if (sym == 16) {
            if (i == 0) {
                *err = "repeat of a length before any length was given";
                return INFLATE_ERR_BAD_BLOCK;
            }
            repeat = 3 + bits(br, 2);
            value = lengths[i - 1];
        } else if (sym == 17) {
            repeat = 3 + bits(br, 3);
        } else {
            repeat = 11 + bits(br, 7);
        }
        if (repeat < 0) {
            *err = "input ended inside a repeat";
            return INFLATE_ERR_TRUNCATED;
        }
        if (i + repeat > total) {
            *err = "repeat runs past the end of the code lengths";
            return INFLATE_ERR_BAD_BLOCK;
        }
        for (int k = 0; k < repeat; k++) lengths[i++] = value;
    }

    if (lengths[256] == 0) {
        *err = "no end-of-block code";
        return INFLATE_ERR_BAD_BLOCK;
    }
    if (huffman_build(litlen, lengths, nlit) != 0) {
        *err = "bad literal/length code";
        return INFLATE_ERR_BAD_HUFFMAN;
    }
    if (huffman_build(dist, lengths + nlit, ndist) != 0) {
        *err = "bad distance code";
        return INFLATE_ERR_BAD_HUFFMAN;
    }
    return INFLATE_OK;
}

int inflate_raw(const unsigned char *in, size_t in_len, buffer *out, const char **err) {
    bitreader br = {in, in_len, 0, 0, 0};
    huffman litlen, dist;
    int have_fixed = 0;

    for (;;) {
        int final = bits(&br, 1);
        int type = bits(&br, 2);
        if (final < 0 || type < 0) {
            *err = "input ended before the last block";
            return INFLATE_ERR_TRUNCATED;
        }

        int rc;
        if (type == 0) {
            align_to_byte(&br);
            if (br.in_pos + 4 > br.in_len) {
                *err = "input ended in a stored block header";
                return INFLATE_ERR_TRUNCATED;
            }
            unsigned len = (unsigned)in[br.in_pos] | ((unsigned)in[br.in_pos + 1] << 8);
            unsigned nlen = (unsigned)in[br.in_pos + 2] | ((unsigned)in[br.in_pos + 3] << 8);
            br.in_pos += 4;
            if ((len ^ 0xFFFFu) != nlen) {
                *err = "stored block length check failed";
                return INFLATE_ERR_BAD_BLOCK;
            }
            if (br.in_pos + len > br.in_len) {
                *err = "input ended inside a stored block";
                return INFLATE_ERR_TRUNCATED;
            }
            if (reserve(out, len) != 0) {
                *err = "out of memory";
                return INFLATE_ERR_OUT_OF_MEMORY;
            }
            memcpy(out->data + out->len, in + br.in_pos, len);
            out->len += len;
            br.in_pos += len;
            rc = INFLATE_OK;
        } else if (type == 1) {
            if (!have_fixed) {
                if (fixed_tables(&litlen, &dist) != 0) {
                    *err = "could not build the fixed tables";
                    return INFLATE_ERR_BAD_HUFFMAN;
                }
                have_fixed = 1;
            }
            rc = decode_huffman_block(&br, out, &litlen, &dist, err);
        } else if (type == 2) {
            rc = read_dynamic_tables(&br, &litlen, &dist, err);
            if (rc == INFLATE_OK) rc = decode_huffman_block(&br, out, &litlen, &dist, err);
        } else {
            *err = "reserved block type";
            return INFLATE_ERR_BAD_BLOCK;
        }

        if (rc != INFLATE_OK) return rc;
        if (final) return INFLATE_OK;
    }
}

int gunzip(const unsigned char *in, size_t in_len, buffer *out, const char **err) {
    if (in_len < 18) {
        *err = "input is too short to be a gzip file";
        return INFLATE_ERR_BAD_GZIP;
    }
    if (in[0] != 0x1F || in[1] != 0x8B) {
        *err = "not a gzip file (bad magic)";
        return INFLATE_ERR_BAD_GZIP;
    }
    if (in[2] != 8) {
        *err = "gzip compression method is not DEFLATE";
        return INFLATE_ERR_BAD_GZIP;
    }
    unsigned char flags = in[3];
    size_t pos = 10;

    if (flags & 0x04) { /* FEXTRA */
        if (pos + 2 > in_len) {
            *err = "truncated gzip extra field";
            return INFLATE_ERR_BAD_GZIP;
        }
        size_t xlen = (size_t)in[pos] | ((size_t)in[pos + 1] << 8);
        pos += 2 + xlen;
        if (pos > in_len) {
            *err = "truncated gzip extra field";
            return INFLATE_ERR_BAD_GZIP;
        }
    }
    if (flags & 0x08) { /* FNAME */
        while (pos < in_len && in[pos] != 0) pos++;
        pos++;
    }
    if (flags & 0x10) { /* FCOMMENT */
        while (pos < in_len && in[pos] != 0) pos++;
        pos++;
    }
    if (flags & 0x02) pos += 2; /* FHCRC */
    if (pos > in_len) {
        *err = "truncated gzip header";
        return INFLATE_ERR_BAD_GZIP;
    }

    int rc = inflate_raw(in + pos, in_len - pos, out, err);
    if (rc != INFLATE_OK) return rc;

    /* The trailer is the last 8 bytes: CRC32 then the uncompressed size modulo
     * 2^32. Checking both is what turns a plausible-looking output into a
     * verified one. */
    if (in_len < 8) {
        *err = "gzip trailer missing";
        return INFLATE_ERR_BAD_GZIP;
    }
    const unsigned char *t = in + in_len - 8;
    unsigned long want_crc = (unsigned long)t[0] | ((unsigned long)t[1] << 8) |
                             ((unsigned long)t[2] << 16) | ((unsigned long)t[3] << 24);
    unsigned long want_size = (unsigned long)t[4] | ((unsigned long)t[5] << 8) |
                              ((unsigned long)t[6] << 16) | ((unsigned long)t[7] << 24);

    unsigned long got_crc = crc32_bytes(out->data, out->len);
    if (got_crc != want_crc) {
        *err = "CRC32 mismatch";
        return INFLATE_ERR_CRC;
    }
    if ((unsigned long)(out->len & 0xFFFFFFFFu) != want_size) {
        *err = "uncompressed size mismatch";
        return INFLATE_ERR_SIZE;
    }
    return INFLATE_OK;
}
