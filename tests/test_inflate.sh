#!/usr/bin/env bash
# Tests for minigunzip. Every compressed input is produced by a real gzip
# implementation (the system gzip, or Python's zlib), so the decompressor is
# always checked against something that is not itself.
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/minigunzip"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0
ok() { pass=$((pass + 1)); printf 'ok   %s\n' "$1"; }
no() { fail=$((fail + 1)); printf 'FAIL %s: %s\n' "$1" "$2"; }

# --- test payloads ---------------------------------------------------------
printf 'hello world\n' > "$TMP/small.txt"
: > "$TMP/empty.txt"
python3 - "$TMP" <<'PY'
import os, random, sys
d = sys.argv[1]
random.seed(7)
with open(os.path.join(d, "text.txt"), "w") as f:
    f.write("the quick brown fox jumps over the lazy dog\n" * 2000)
with open(os.path.join(d, "rand.bin"), "wb") as f:
    f.write(bytes(random.randrange(256) for _ in range(200000)))
with open(os.path.join(d, "zeros.bin"), "wb") as f:
    f.write(b"\x00" * 300000)
with open(os.path.join(d, "big.txt"), "w") as f:
    f.write("".join(f"line {i} of a longer file with repetition {i%17}\n" for i in range(50000)))
PY

echo "== round trips through the system gzip =="
for name in small.txt empty.txt text.txt rand.bin zeros.bin big.txt; do
    for level in 1 6 9; do
        gzip -k -c "-$level" "$TMP/$name" > "$TMP/$name.$level.gz"
        if "$BIN" "$TMP/$name.$level.gz" > "$TMP/out" 2>"$TMP/err" && cmp -s "$TMP/out" "$TMP/$name"; then
            ok "$name at gzip -$level"
        else
            no "$name at gzip -$level" "$(cat "$TMP/err")"
        fi
    done
done

echo "== block types gzip does not emit for these inputs =="
# zlib can be told to use stored blocks (level 0) and fixed Huffman codes
# (Z_FIXED), which gzip's command line never does. Both are legal DEFLATE and a
# decoder that only handles dynamic blocks would pass every test above and fail
# on a real-world file.
python3 - "$TMP" <<'PY'
import sys, zlib
d = sys.argv[1]
data = open(f"{d}/text.txt", "rb").read()

co = zlib.compressobj(0, zlib.DEFLATED, 16 + 15)   # gzip wrapper, stored blocks
open(f"{d}/text.stored.gz", "wb").write(co.compress(data) + co.flush())

co = zlib.compressobj(9, zlib.DEFLATED, 16 + 15, 8, zlib.Z_FIXED)
open(f"{d}/text.fixed.gz", "wb").write(co.compress(data) + co.flush())

# A raw DEFLATE stream with no gzip wrapper, to check the raw path directly.
co = zlib.compressobj(6, zlib.DEFLATED, -15)
open(f"{d}/text.raw.deflate", "wb").write(co.compress(data) + co.flush())
PY

for f in text.stored.gz text.fixed.gz; do
    if "$BIN" "$TMP/$f" > "$TMP/out" 2>"$TMP/err" && cmp -s "$TMP/out" "$TMP/text.txt"; then
        ok "decompresses $f"
    else
        no "decompresses $f" "$(cat "$TMP/err")"
    fi
done

# The raw path has no header and no checksum, so the only way to check it is to
# compare against the original bytes.
if "$BIN" -r "$TMP/text.raw.deflate" > "$TMP/out" 2>"$TMP/err" && cmp -s "$TMP/out" "$TMP/text.txt"; then
    ok "decompresses a raw DEFLATE stream with -r"
else
    no "decompresses a raw DEFLATE stream with -r" "$(cat "$TMP/err")"
fi

echo "== corrupt and malformed input is refused =="
head -c 200 "$TMP/text.txt.6.gz" > "$TMP/truncated.gz"
if "$BIN" -t "$TMP/truncated.gz" >/dev/null 2>&1; then
    no "truncated file is rejected" "exit status was 0"
else
    ok "truncated file is rejected"
fi

python3 - "$TMP" <<'PY'
import sys
d = sys.argv[1]
raw = bytearray(open(f"{d}/small.txt.6.gz", "rb").read())
raw[-6] ^= 0xFF          # flip a bit inside the CRC32
open(f"{d}/badcrc.gz", "wb").write(bytes(raw))
PY
if "$BIN" -t "$TMP/badcrc.gz" >/dev/null 2>"$TMP/err"; then
    no "bad CRC is rejected" "exit status was 0"
else
    case "$(cat "$TMP/err")" in
        *CRC*) ok "bad CRC is rejected with a CRC message" ;;
        *) no "bad CRC is rejected with a CRC message" "$(cat "$TMP/err")" ;;
    esac
fi

printf 'this is not a gzip file at all\n' > "$TMP/notgzip.txt"
if "$BIN" -t "$TMP/notgzip.txt" >/dev/null 2>"$TMP/err"; then
    no "a non-gzip file is rejected" "exit status was 0"
else
    case "$(cat "$TMP/err")" in
        *magic*) ok "a non-gzip file is rejected with a magic message" ;;
        *) no "a non-gzip file is rejected with a magic message" "$(cat "$TMP/err")" ;;
    esac
fi

echo "== command line =="
"$BIN" -o "$TMP/written.txt" "$TMP/text.txt.9.gz" 2>"$TMP/err"
if cmp -s "$TMP/written.txt" "$TMP/text.txt"; then ok "-o writes the file"; else no "-o writes the file" "$(cat "$TMP/err")"; fi

out="$("$BIN" -t "$TMP/small.txt.6.gz" 2>&1)"
case "$out" in
    *OK*) ok "-t reports success" ;;
    *) no "-t reports success" "$out" ;;
esac

"$BIN" >/dev/null 2>&1
if [ $? -eq 2 ]; then ok "no arguments exits 2"; else no "no arguments exits 2" "wrong status"; fi

"$BIN" /nonexistent.gz >/dev/null 2>&1
if [ $? -eq 1 ]; then ok "a missing file exits 1"; else no "a missing file exits 1" "wrong status"; fi

echo
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
