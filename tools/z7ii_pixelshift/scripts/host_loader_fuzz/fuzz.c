/* SPDX-License-Identifier: MIT */
/*
 * Host fuzz harness for the module loader's file checks (host/host.c: valid_header and
 * read_module, extracted by run.sh with the firmware calls routed to the stubs below).
 *
 * Every input is a Z72APP.BIN as the card would hold it. After read_module returns, the
 * harness checks what the camera relies on:
 *   - status 0 only for a file whose header passes the rules of the module format, whose
 *     CRC-32 (header word 8 zeroed) matches, whose relocations are strictly increasing,
 *     word aligned, inside the image, and whose relocated words pointed inside the module's
 *     memory before relocation;
 *   - on status 0 every relocated word equals its original plus the image address;
 *   - no read or write outside the buffers (AddressSanitizer, when built with it).
 * The stubs read the file in the chunks the loader asks for, like the firmware's file call.
 *
 * Build and run: run.sh [ITERATIONS] [SEED]. With -DLIBFUZZER the same checks run as a
 * libFuzzer target (Homebrew llvm: clang -fsanitize=fuzzer,address).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "loader_extract.h"

/* ---- firmware stubs ------------------------------------------------------------------- */
static const unsigned char *in_data;
static u32 in_size, in_pos;
static uintptr_t module_aligned;   /* the module image, as aligned_buffer returns it */
static void *live[4];
static unsigned live_count;

static u32 crc_table[256];
static void crc_init(void)
{
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}
static u32 crc32_z(u32 crc, const void *data, u32 size)
{
    const unsigned char *p = data;
    crc = ~crc;
    while (size--) crc = crc_table[(crc ^ *p++) & 255] ^ (crc >> 8);
    return ~crc;
}

static void *st_alloc(u32 size, u32 pool)
{
    (void)pool;
    void *p = malloc(size ? size : 1);
    if (p && live_count < 4) live[live_count++] = p;
    return p;
}
static void st_free(void *p) { free(p); }
static void st_invalidate(void *p, u32 n) { (void)p; (void)n; }
static u32 st_tick(void) { return 0; }
static u32 st_read(u32 *file, void *request, u32 capacity, u32 *actual)
{
    (void)file;
    struct { u32 kind; u8 *buffer; u32 capacity; } r;
    memcpy(&r, request, sizeof r);
    u32 left = in_size - in_pos, n = capacity < left ? capacity : left;
    if (r.capacity != capacity) abort();
    memcpy(r.buffer, in_data + in_pos, n);
    in_pos += n;
    *actual = n;
    return FS_OK;
}
static u32 st_crc(u32 crc, const void *data, u32 size) { return crc32_z(crc, data, size); }

void *host_fn(unsigned long address)
{
    switch (address) {
    case 0x1034fe31u: return (void *)st_alloc;
    case 0x1034fe7fu: return (void *)st_free;
    case 0x1062e59du: return (void *)st_tick;
    case 0x1034fa29u: return (void *)st_invalidate;
    case 0x104d3d83u: return (void *)st_read;
    case 0x105ad2d3u: return (void *)st_crc;
    }
    fprintf(stderr, "host_loader_fuzz: unexpected firmware call %#lx\n", address);
    abort();
}

/* The camera's image addresses are 32 bits; the host's pointers are not. The image is given
 * a fixed 64-byte aligned camera address, the one the loader adds to its relocations. */
#define FAKE_IMAGE 0xb2d40000u
u32 host_u32(const void *p)
{
    if (!module_aligned) module_aligned = (uintptr_t)p;
    return FAKE_IMAGE + (u32)((uintptr_t)p - module_aligned);
}

/* ---- oracle --------------------------------------------------------------------------- */
static u32 rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static int oracle_ok(const unsigned char *f, u32 size)
{
    if (size < HEADER + 2 || size > MAX_FILE) return 0;
    u32 h[16];
    for (int i = 0; i < 16; ++i) h[i] = rd32(f + 4 * i);
    u32 image = h[4], bss = h[5], entry = h[6], relocs = h[7];
    if (h[0] != 0x4d32375a || h[1] != Z72_ABI || h[2] != Z72_TARGET || h[3] != size) return 0;
    if (!image || image % 64 || image > size - HEADER || bss > MAX_MEMORY - image) return 0;
    if (entry % 2 || entry >= image) return 0;
    if ((uint64_t)HEADER + image + 4ull * relocs != size) return 0;
    for (int i = 9; i < 16; ++i) if (h[i]) return 0;
    unsigned char head[HEADER];
    memcpy(head, f, HEADER);
    memset(head + 32, 0, 4);
    u32 crc = crc32_z(crc32_z(0, head, HEADER), f + HEADER, size - HEADER);
    if (crc != h[8]) return 0;
    u32 previous = 0, memory = image + bss;
    for (u32 i = 0; i < relocs; ++i) {
        u32 off = rd32(f + HEADER + image + 4 * i);
        if (off % 4 || off > image - 4 || (i && off <= previous)) return 0;
        if (rd32(f + HEADER + off) >= memory) return 0;
        previous = off;
    }
    return 1;
}

static unsigned long runs, accepted;

static int one(const unsigned char *data, size_t length)
{
    if (length > MAX_FILE + 4096) return 0;
    u32 size = (u32)length;
    in_data = data; in_size = size; in_pos = 0;
    module_aligned = 0; live_count = 0;
    struct load_diagnostics d = {0};
    struct module m = {0};
    u32 status = 3; /* BAD_SIZE, as load() does before reading */
    void *scratch = 0;
    if (size >= HEADER + 2 && size <= MAX_FILE) {
        scratch = st_alloc(Z72_READ_CHUNK + 64 + 63, 0);
        status = read_module(0, aligned_buffer(scratch), size, &m, &d);
    }
    int want = oracle_ok(data, size);
    ++runs;
    if ((status == 0) != want) {
        fprintf(stderr, "host_loader_fuzz: size %u: loader status %u, oracle %s\n", size, status,
                want ? "valid" : "invalid");
        abort();
    }
    if (status == 0) {
        ++accepted;
        u32 image = rd32(data + 16), relocs = rd32(data + 28);
        if (m.image_size != image || m.memory_size != image + rd32(data + 20) || m.entry != rd32(data + 24)) abort();
        if (in_pos != size) abort();
        for (u32 i = 0, r = 0; i < image; i += 4) {
            u32 off = r < relocs ? rd32(data + HEADER + image + 4 * r) : ~0u;
            u32 now = rd32(m.image + i), was = rd32(data + HEADER + i);
            if (i == off) { if (now != was + FAKE_IMAGE) abort(); ++r; }
            else if (now != was) abort();
        }
    }
    if (m.allocation) st_free(m.allocation);
    if (scratch) st_free(scratch);
    return 0;
}

#ifdef LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static int ready;
    if (!ready) { crc_init(); ready = 1; }
    one(data, size);
    return (int)(accepted & 0) + (int)(runs & 0);
}
#else
/* ---- deterministic mutation driver ---------------------------------------------------- */
static uint64_t rng;
static u32 next(void)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (u32)(rng >> 16);
}
static void wr32(unsigned char *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static u32 seed_module(unsigned char *f)
{
    u32 image = 64 * (1 + next() % 64), relocs = next() % 24, bss = next() % 3 ? next() % 8192 : 0;
    u32 size = HEADER + image + 4 * relocs;
    memset(f, 0, size);
    for (u32 i = 0; i < image; ++i) f[HEADER + i] = (unsigned char)next();
    u32 off = 0;
    for (u32 i = 0; i < relocs; ++i) {
        off += 4 * (1 + next() % 8);
        if (off > image - 4) { relocs = i; break; }
        wr32(f + HEADER + image + 4 * i, off);
        wr32(f + HEADER + off, next() % (image + bss));
    }
    size = HEADER + image + 4 * relocs;
    u32 h[16] = {0x4d32375a, Z72_ABI, Z72_TARGET, size, image, bss, 2 * (next() % (image / 2)), relocs};
    for (int i = 0; i < 16; ++i) wr32(f + 4 * i, h[i]);
    return size;
}
static void fix_crc(unsigned char *f, u32 size)
{
    if (size < HEADER) return;
    wr32(f + 32, 0);
    wr32(f + 32, crc32_z(0, f, size));
}
static u32 mutate(unsigned char *f, u32 size, u32 cap)
{
    static const u32 edges[] = {0, 1, 2, 3, 4, 63, 64, 65, 0x7fffffffu, 0x80000000u, 0xfffffffcu, 0xffffffffu,
                                MAX_FILE, MAX_MEMORY, MAX_MEMORY - 64, HEADER};
    unsigned ops = 1 + next() % 4;
    while (ops--) {
        switch (next() % 7) {
        case 0: if (size) f[next() % size] ^= (unsigned char)(1u << (next() % 8)); break;
        case 1: { u32 w = next() % 8; u32 v = next() % 2 ? edges[next() % 16] : rd32(f + 4 * w) + (next() % 9) - 4;
                  if (size >= HEADER) wr32(f + 4 * w, v); break; }
        case 2: if (size) size = next() % size; break;
        case 3: { u32 add = next() % 256; if (size + add <= cap) { for (u32 i = 0; i < add; ++i) f[size + i] = (unsigned char)next(); size += add; } break; }
        case 4: if (size >= HEADER) wr32(f + 12, size); break;
        case 5: if (size >= HEADER + 8) { u32 r = rd32(f + 28), img = rd32(f + 16);
                  if (r && img <= size && (size - HEADER - img) / 4 >= r) {
                      u32 i = next() % r; wr32(f + HEADER + img + 4 * i, edges[next() % 16]); } } break;
        case 6: if (size >= HEADER + 4) { u32 img = rd32(f + 16); if (img >= 4 && img <= size - HEADER)
                  wr32(f + HEADER + 4 * (next() % (img / 4)), edges[next() % 16]); } break;
        }
    }
    if (next() % 4) fix_crc(f, size);
    return size;
}

int main(int argc, char **argv)
{
    unsigned long iterations = argc > 1 ? strtoul(argv[1], 0, 0) : 200000;
    rng = argc > 2 ? strtoull(argv[2], 0, 0) : 0x5a37324dull;
    if (!rng) rng = 1;
    crc_init();
    enum { CAP = HEADER + 64 * 64 + 4 * 64 + 4096 };
    static unsigned char f[CAP];
    for (unsigned long i = 0; i < iterations; ++i) {
        u32 size = seed_module(f);
        if (i % 8) size = mutate(f, size, CAP);
        else fix_crc(f, size);
        one(f, size);
    }
    /* Size gates: one byte under, at and over the limits, without allocating 4 MiB each time. */
    static unsigned char big[MAX_FILE + 1];
    one(big, MAX_FILE + 1);
    one(big, HEADER + 1);
    printf("host_loader_fuzz: %lu inputs, %lu accepted, all checks held\n", runs, accepted);
    return accepted ? 0 : 1;
}
#endif
