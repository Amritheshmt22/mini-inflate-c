/* minigunzip: decompress a gzip file, or a raw DEFLATE stream with -r.
 *
 *   minigunzip file.gz > out
 *   minigunzip -o out file.gz
 *   minigunzip -t file.gz        (verify only)
 *   minigunzip -r raw.deflate    (no gzip header, no checksum)
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inflate.h"

static unsigned char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "minigunzip: %s: %s\n", path, strerror(errno));
        return NULL;
    }
    size_t cap = 1 << 16;
    size_t n = 0;
    unsigned char *data = malloc(cap);
    if (data == NULL) {
        fclose(f);
        return NULL;
    }
    for (;;) {
        if (n == cap) {
            cap *= 2;
            unsigned char *bigger = realloc(data, cap);
            if (bigger == NULL) {
                free(data);
                fclose(f);
                return NULL;
            }
            data = bigger;
        }
        size_t got = fread(data + n, 1, cap - n, f);
        n += got;
        if (got == 0) {
            if (ferror(f)) {
                fprintf(stderr, "minigunzip: %s: read error\n", path);
                free(data);
                fclose(f);
                return NULL;
            }
            break;
        }
    }
    fclose(f);
    *len = n;
    return data;
}

int main(int argc, char **argv) {
    const char *out_path = NULL;
    int test_only = 0;
    int raw = 0;
    const char *in_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0) {
            test_only = 1;
        } else if (strcmp(argv[i], "-r") == 0) {
            raw = 1;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: minigunzip [-t] [-r] [-o out] file\n");
            return 0;
        } else if (in_path == NULL) {
            in_path = argv[i];
        } else {
            fprintf(stderr, "minigunzip: unexpected argument %s\n", argv[i]);
            return 2;
        }
    }
    if (in_path == NULL) {
        fprintf(stderr, "usage: minigunzip [-t] [-r] [-o out] file\n");
        return 2;
    }

    size_t in_len = 0;
    unsigned char *in = read_file(in_path, &in_len);
    if (in == NULL) return 1;

    buffer out = {NULL, 0, 0};
    const char *err = "unknown error";
    /* -r decodes a bare DEFLATE stream: no header, no CRC, nothing to check the
     * result against, which is exactly why gzip wraps it. */
    int rc = raw ? inflate_raw(in, in_len, &out, &err) : gunzip(in, in_len, &out, &err);
    if (rc != INFLATE_OK) {
        fprintf(stderr, "minigunzip: %s: %s\n", in_path, err);
        free(in);
        buffer_free(&out);
        return 1;
    }

    if (test_only) {
        printf("%s: OK, %zu bytes\n", in_path, out.len);
    } else if (out_path != NULL) {
        FILE *f = fopen(out_path, "wb");
        if (f == NULL) {
            fprintf(stderr, "minigunzip: %s: %s\n", out_path, strerror(errno));
            free(in);
            buffer_free(&out);
            return 1;
        }
        if (out.len > 0 && fwrite(out.data, 1, out.len, f) != out.len) {
            fprintf(stderr, "minigunzip: %s: write error\n", out_path);
            fclose(f);
            free(in);
            buffer_free(&out);
            return 1;
        }
        fclose(f);
    } else {
        if (out.len > 0 && fwrite(out.data, 1, out.len, stdout) != out.len) {
            fprintf(stderr, "minigunzip: write error\n");
            free(in);
            buffer_free(&out);
            return 1;
        }
    }

    free(in);
    buffer_free(&out);
    return 0;
}
