# mini-inflate-c

A DEFLATE and gzip decompressor written from scratch in C, from RFC 1951 and
RFC 1952. Stored blocks, fixed Huffman, dynamic Huffman, the LZ77 window copy,
CRC32 and the length check. No zlib, no libraries, 28 tests.

This is the algorithm inside every `.gz`, every `.zip` and every PNG. It is
worth writing once because it is the clearest example of a format where a
single wrong bit order produces plausible garbage instead of an error.

## Real output

Decompressing a 2.5 MB file that gzip compressed to 188 KB:

```
$ ls -l big.txt big.txt.6.gz
2559477 big.txt
 192545 big.txt.6.gz

$ ./minigunzip -t big.txt.6.gz
big.txt.6.gz: OK, 2559477 bytes

$ ./minigunzip big.txt.6.gz > ours.out
$ gunzip -c big.txt.6.gz > sys.out
$ sha256sum ours.out sys.out big.txt
1ce2c62ceb231c3a58e3b722a94e1bc37fbe2c91c709c8f493b06225407f0c8b  ours.out
1ce2c62ceb231c3a58e3b722a94e1bc37fbe2c91c709c8f493b06225407f0c8b  sys.out
1ce2c62ceb231c3a58e3b722a94e1bc37fbe2c91c709c8f493b06225407f0c8b  big.txt
```

Byte-identical to the system `gunzip`, and about as fast on this file (13 ms
against 9 ms), which is expected: the algorithm is the same and the difference
is a table-driven Huffman decoder versus a bit-at-a-time one.

The test suite:

```
$ ./tests/test_inflate.sh
...
passed 28, failed 0
```

## What it does

- **Decompresses gzip**: header (including FEXTRA, FNAME, FCOMMENT, FHCRC),
  DEFLATE stream, CRC32 and ISIZE trailer.
- **Handles all three block types**: stored, fixed Huffman, dynamic Huffman.
- **Verifies**: CRC32 of the output and the uncompressed length, so a wrong
  result fails loudly instead of silently.
- **Refuses bad input**: truncated streams, a reserved block type, an
  over-subscribed Huffman code, a distance that reaches before the start of the
  output, a non-gzip file, a corrupted CRC.
- **Raw mode**: `-r` decompresses a bare DEFLATE stream with no wrapper.

## How it works

A DEFLATE stream is blocks, and each block is one of three kinds:

```
BFINAL BTYPE
  0      00   stored: LEN, NLEN, then LEN raw bytes
  0      01   fixed Huffman: literal/length and distance codes defined by the RFC
  0      10   dynamic Huffman: code lengths sent at the start of the block
  0      11   reserved (an error)
```

Inside a compressed block each decoded symbol is either a literal byte (0-255),
an end-of-block marker (256), or a length (257-285) that must be followed by a
distance. The length and distance come from small tables with extra bits, and
together they mean "copy N bytes from D bytes back in the output".

### Bit order is the whole game

DEFLATE packs bits **least-significant-first**, but a Huffman code is written
**most-significant-first** inside that stream. The reader below therefore shifts
the code left as it consumes bits, and the decoder walks the code space one
level at a time:

```c
for (len = 1; len <= 15; len++) {
    code |= next_bit();
    if (code - first < count[len]) return symbol[index + (code - first)];
    index += count[len];
    first = (first + count[len]) << 1;
    code <<= 1;
}
```

Get that order backwards and everything decodes as nonsense that still looks
like data, which is why the tests compare against a real gzip rather than
against expected strings.

### Overlapping copies are the point

A match may refer to output that is still being written: distance 1 with length
10 means "repeat the last byte ten times". That is how runs of zeros compress to
almost nothing, and it is why the copy is a byte-at-a-time loop rather than a
`memcpy`. A `memcpy` would be faster and would produce the wrong bytes for every
overlapping match, which is most of them.

### The dynamic Huffman header is a decoder inside a decoder

The code lengths for the block's two trees are themselves Huffman-coded, using a
third alphabet whose lengths are sent in a fixed order. Three symbols are repeat
codes (16 repeats the previous length, 17 and 18 emit runs of zero), so decoding
the header means decoding a stream to build the tables needed to decode the
stream. This is the part that takes the most care, and it is why the decoder
checks that an end-of-block code exists before trusting the tree.

### CRC32 is the safety net

The gzip trailer holds the CRC32 of the uncompressed data and its length modulo
2^32. Both are checked. Without them, a bug in the Huffman decoder produces a
file that opens and is wrong - the worst possible failure mode.

## Key files

| File | What is inside |
| --- | --- |
| `src/inflate.h` | The two public functions, the result codes, the buffer type. |
| `src/inflate.c` | Bit reader, Huffman build and decode, block loop, gzip wrapper. |
| `src/crc32.c` | CRC-32 with a 256-entry table built on first use. |
| `src/main.c` | CLI: stdout, `-o`, `-t` (verify), `-r` (raw DEFLATE). |
| `tests/test_inflate.sh` | 28 tests, all against output from real gzip or zlib. |
| `Makefile` | `make`, `make test`, `make clean`, with `-Wall -Wextra -Wpedantic`. |

## How to run

Needs a C compiler and `make`. No dependencies.

```bash
make
make test
./minigunzip -t file.gz
./minigunzip file.gz > out
./minigunzip -o out file.gz
./minigunzip -r stream.deflate > out
```

## What I learned

- **A decompressor is verified by its checksum, not by its output looking
  right.** The gzip trailer exists so that a decoder can prove it produced the
  original bytes. Checking both CRC32 and length turned every one of the 18
  gzip round trips in the test suite into real evidence rather than a hope.
- **The tests have to come from a different implementation.** Every compressed
  input in the suite is produced by the system `gzip` or by Python's `zlib`.
  A decoder tested only against its own compressor can be wrong in the same
  direction as the compressor and still pass.
- **Two block types never appear in ordinary gzip output.** `gzip` on the command
  line does not emit stored blocks or fixed-Huffman blocks for normal files, so
  a decoder missing those paths passes every obvious test. The suite builds both
  with `zlib.compressobj(level=0)` and `Z_FIXED` for exactly that reason.
- **Bit order is the bug that hides.** Reading the Huffman code least-significant
  first produces output that is the right length and wrong content; only the
  CRC catches it.
- **Overlapping matches need a byte loop.** `memcpy` for a match that overlaps
  its own destination reads bytes that have not been written yet.
- **The header is a decoder inside a decoder.** The code-length alphabet, the
  repeat codes 16/17/18, and the fixed order the lengths arrive in took the
  longest to get right, and the RFC's own table is the only way through it.

## Limits and next steps

- Decompression only. There is no compressor, so this is half of the format.
- A bit-at-a-time Huffman decoder: correct and short, but roughly 1.5x slower
  than a table-driven one. The next step is a 9-bit primary lookup table.
- One gzip member only; concatenated `.gz` files (multiple members) are not
  walked.
- No zip container support (central directory, per-entry headers), no PNG.
- No dictionary support (FDICT) and no multi-threaded decoding.
- Output is held in memory rather than streamed, so a 10 GB file needs 10 GB of
  RAM.
- Next steps: streaming output, a table-driven decoder, a matching compressor,
  and multi-member gzip.

## AI assistance

Built with an AI pair programmer (Instinct) writing code, tests and this README
alongside me. The design decisions (bit-at-a-time Huffman decode for
checkability, CRC and length both verified, a byte loop for overlapping
matches), the test inputs generated with the system `gzip` and `zlib`, and
running the comparisons against `gunzip` were done in the same session. Treat it
as AI-assisted work, not purely hand-written code.
