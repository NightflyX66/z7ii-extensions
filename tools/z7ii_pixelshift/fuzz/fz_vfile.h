/* SPDX-License-Identifier: MIT */
/* Virtual NEF file for the fuzz targets (host only, not camera code).
 *
 * A fuzz input is the head of a NEF (fuzz/make_seeds.py keeps the metadata and drops the
 * image blobs). The virtual file has FZ_VSIZE bytes: offsets inside the input read the input,
 * offsets past it read the input again from its start (offset modulo length), so raw strip
 * offsets of a real NEF stay valid and the decoders see bytes the fuzzer controls.
 * FZ_VSIZE is above the size of every Z 7II NEF (largest: packed 14-bit, 85,241,088 bytes).
 *
 * fz_fopen: compiled into nef_io.c through `-include fz_fopen.h`; the path "fuzz:" opens the
 * virtual file read-only through funopen (BSD and macOS libc), any other path uses fopen. */
#ifndef FZ_VFILE_H
#define FZ_VFILE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FZ_VSIZE 0x5200000u

extern const uint8_t *fz_data;
extern size_t fz_len;

/* Copy `n` virtual bytes from `off`; returns the count (short at FZ_VSIZE). */
static inline size_t fz_read_at(uint64_t off, void *dst, size_t n)
{
    if (!fz_len || off >= FZ_VSIZE) return 0;
    if (n > FZ_VSIZE - off) n = (size_t)(FZ_VSIZE - off);
    uint8_t *d = dst;
    size_t done = 0;
    while (done < n) {
        size_t at = (size_t)((off + done) % fz_len), k = fz_len - at;
        if (k > n - done) k = n - done;
        memcpy(d + done, fz_data + at, k);
        done += k;
    }
    return n;
}

#endif
