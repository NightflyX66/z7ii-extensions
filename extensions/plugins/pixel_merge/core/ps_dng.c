/* SPDX-License-Identifier: MIT */
/* This product includes DNG technology under license by Adobe. */
/* This product includes DNG technology under license by Adobe. */
/*
 * ps_dng.c: streaming DNG (classic little-endian TIFF) writer for ps_core output.
 *
 * File layout (all offsets known before the first byte is written):
 *   0      TIFF header "II" 42 -> IFD0 at 8
 *   8      IFD0 entries (ascending tag order), next-IFD = 0
 *          IFD0 out-of-line values (each 4-byte aligned)
 *          Exif IFD entries, next-IFD = 0
 *          Exif out-of-line values
 *          zero padding to a multiple of 4      <- ps_dng_header_bytes() ends here
 *   H      pixel rows, contiguous, interleaved RGB u16 little-endian
 * Strip k starts at H + k * strip_rows * width * 6.
 *
 * The same builder runs twice: a counting pass (entry counts and value sizes) and a writing
 * pass, so ps_dng_header_bytes() always equals what ps_dng_begin() writes.
 */
#include "ps_core.h"
#include "ps_dng.h"
#include "ps_fixed.h"

/* TIFF field types */
enum {
    DNG_BYTE = 1, DNG_ASCII = 2, DNG_SHORT = 3, DNG_LONG = 4, DNG_RATIONAL = 5,
    DNG_UNDEFINED = 7, DNG_SRATIONAL = 10, DNG_DOUBLE = 12
};

enum { DNG_MAX_STRING = 4096 };

typedef struct dng_ctx {
    uint8_t *buf;          /* 0 in the counting pass                          */
    uint32_t ifd_off;      /* absolute offset of the IFD (write pass)         */
    uint32_t data_off;     /* absolute cursor of out-of-line values           */
    uint32_t entries;      /* entries emitted so far                          */
    uint32_t data_bytes;   /* out-of-line bytes emitted so far                */
    uint32_t prev_tag;
    int err;
} dng_ctx;

typedef struct dng_geom {
    uint32_t strip_rows, strips;
    uint32_t strip_bytes, last_strip_bytes;
    uint32_t data_start;   /* = header bytes (write pass)                     */
    uint32_t exif_off;     /* absolute offset of the Exif IFD (write pass)    */
} dng_geom;

static void dng_put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void dng_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t dng_type_size(uint32_t type)
{
    switch (type) {
    case DNG_SHORT: return 2;
    case DNG_LONG: return 4;
    case DNG_RATIONAL: case DNG_SRATIONAL: case DNG_DOUBLE: return 8;
    default: return 1;  /* BYTE, ASCII, UNDEFINED */
    }
}

static uint32_t dng_strlen(const char *s)
{
    uint32_t n = 0;
    if (!s) return 0;
    while (n < DNG_MAX_STRING - 1u && s[n]) ++n;
    return n;
}

/* Start an entry: returns the pointer where its value bytes go (inline field or data area),
 * or 0 in the counting pass / on error. */
static uint8_t *dng_entry(dng_ctx *c, uint32_t tag, uint32_t type, uint32_t count)
{
    if (c->err) return 0;
    if (tag <= c->prev_tag || !count) { c->err = 1; return 0; }
    c->prev_tag = tag;
    uint64_t bytes = (uint64_t)dng_type_size(type) * count;
    uint32_t idx = c->entries++;
    uint32_t data = 0;
    if (bytes > 4u) {
        /* 64-bit sums: strip arrays of a tall image with few rows per strip would wrap the
         * 32-bit data cursor and make the header smaller than what the write pass writes. */
        uint64_t end = (uint64_t)c->data_off + c->data_bytes + ((bytes + 3u) & ~(uint64_t)3u);
        if (end > 0xffffffffull) { c->err = 1; return 0; }
        data = c->data_off + c->data_bytes;
        c->data_bytes = (uint32_t)(end - c->data_off);
    }
    if (!c->buf) return 0;
    uint8_t *e = c->buf + c->ifd_off + 2u + 12u * idx;
    dng_put16(e, tag);
    dng_put16(e + 2, type);
    dng_put32(e + 4, count);
    if (bytes > 4u) {
        dng_put32(e + 8, data);
        return c->buf + data;
    }
    return e + 8;          /* left-justified inline value; the rest stays zero */
}

/* SHORT / LONG / BYTE values from a u32 array. */
static void dng_ent_u(dng_ctx *c, uint32_t tag, uint32_t type, uint32_t count, const uint32_t *v)
{
    uint8_t *p = dng_entry(c, tag, type, count);
    if (!p) return;
    for (uint32_t i = 0; i < count; ++i) {
        if (type == DNG_SHORT) dng_put16(p + 2u * i, v[i]);
        else if (type == DNG_LONG) dng_put32(p + 4u * i, v[i]);
        else p[i] = (uint8_t)v[i];
    }
}

static void dng_ent_u1(dng_ctx *c, uint32_t tag, uint32_t type, uint32_t v)
{
    dng_ent_u(c, tag, type, 1, &v);
}

/* RATIONAL / SRATIONAL from (n, d) pairs stored as u32 bit patterns. */
static void dng_ent_rat(dng_ctx *c, uint32_t tag, uint32_t type, uint32_t count, const uint32_t *nd)
{
    uint8_t *p = dng_entry(c, tag, type, count);
    if (!p) return;
    for (uint32_t i = 0; i < count; ++i) {
        dng_put32(p + 8u * i, nd[2u * i]);
        dng_put32(p + 8u * i + 4u, nd[2u * i + 1u]);
    }
}

static void dng_ent_ascii(dng_ctx *c, uint32_t tag, const char *s)
{
    uint32_t n = dng_strlen(s);
    uint8_t *p = dng_entry(c, tag, DNG_ASCII, n + 1u);
    if (!p) return;
    for (uint32_t i = 0; i < n; ++i) p[i] = (uint8_t)s[i];
    p[n] = 0;
}

static void dng_ent_double(dng_ctx *c, uint32_t tag, uint32_t count, const uint64_t *bits)
{
    uint8_t *p = dng_entry(c, tag, DNG_DOUBLE, count);
    if (!p) return;
    for (uint32_t i = 0; i < count; ++i) {
        dng_put32(p + 8u * i, (uint32_t)bits[i]);
        dng_put32(p + 8u * i + 4u, (uint32_t)(bits[i] >> 32));
    }
}

/* Strip arrays: v_i = a + i*b for i < n-1, v_{n-1} = last. */
static void dng_ent_strips(dng_ctx *c, uint32_t tag, uint32_t n, uint32_t a, uint32_t b, uint32_t last)
{
    uint8_t *p = dng_entry(c, tag, DNG_LONG, n);
    if (!p) return;
    uint32_t v = a;
    for (uint32_t i = 0; i + 1u < n; ++i) {
        dng_put32(p + 4u * i, v);
        v += b;
    }
    dng_put32(p + 4u * (n - 1u), last);
}

/* Unsigned rational with a fallback when the denominator is 0. */
static void dng_urat(uint32_t *nd, ps_urational r, uint32_t fn, uint32_t fd)
{
    if (r.d) { nd[0] = r.n; nd[1] = r.d; }
    else { nd[0] = fn; nd[1] = fd; }
}

static void dng_srat(uint32_t *nd, ps_srational r, int32_t fn, int32_t fd)
{
    if (r.d) { nd[0] = (uint32_t)r.n; nd[1] = (uint32_t)r.d; }
    else { nd[0] = (uint32_t)fn; nd[1] = (uint32_t)fd; }
}

static void dng_ent_matrix(dng_ctx *c, uint32_t tag, const ps_srational *m)
{
    uint32_t nd[18];
    for (unsigned i = 0; i < 9u; ++i) dng_srat(nd + 2u * i, m[i], 0, 1);
    dng_ent_rat(c, tag, DNG_SRATIONAL, 9, nd);
}

/* LensSpecification / LensInfo: 4 RATIONAL. A zero value (0/d, as some lenses record an
 * unknown f-number) is written as 0/0, the Exif and DNG "unknown" form: the DNG SDK warns
 * "Zero entry in LensInfo tag--should be undefined" for 0/1 (PRIOR_ART.md F10). */
static void dng_ent_lens_spec(dng_ctx *c, uint32_t tag, const ps_dng_meta *m)
{
    uint32_t nd[8];
    for (unsigned i = 0; i < 4u; ++i) {
        nd[2u * i] = m->lens_spec[i].n;
        nd[2u * i + 1u] = m->lens_spec[i].n ? m->lens_spec[i].d : 0u;
    }
    dng_ent_rat(c, tag, DNG_RATIONAL, 4, nd);
}

static void dng_ifd0(dng_ctx *c, const ps_dng_meta *m, const dng_geom *g)
{
    uint32_t v[4];
    uint32_t nd[6];
    uint32_t data_start = g->data_start;

    dng_ent_u1(c, 254, DNG_LONG, 0);                          /* NewSubFileType: main image */
    dng_ent_u1(c, 256, DNG_LONG, m->width);
    dng_ent_u1(c, 257, DNG_LONG, m->height);
    v[0] = v[1] = v[2] = 16;
    dng_ent_u(c, 258, DNG_SHORT, 3, v);                       /* BitsPerSample */
    dng_ent_u1(c, 259, DNG_SHORT, 1);                         /* Compression: none */
    dng_ent_u1(c, 262, DNG_SHORT, 34892);                     /* LinearRaw */
    if (m->image_description) dng_ent_ascii(c, 270, m->image_description);
    if (m->make) dng_ent_ascii(c, 271, m->make);
    if (m->model) dng_ent_ascii(c, 272, m->model);
    dng_ent_strips(c, 273, g->strips, data_start, g->strip_bytes,
                   data_start + (g->strips - 1u) * g->strip_bytes);
    dng_ent_u1(c, 274, DNG_SHORT, (m->orientation >= 1u && m->orientation <= 8u) ? m->orientation : 1u);
    dng_ent_u1(c, 277, DNG_SHORT, 3);                         /* SamplesPerPixel */
    dng_ent_u1(c, 278, DNG_LONG, g->strip_rows);              /* RowsPerStrip */
    dng_ent_strips(c, 279, g->strips, g->strip_bytes, 0, g->last_strip_bytes);
    dng_ent_u1(c, 284, DNG_SHORT, 1);                         /* PlanarConfiguration: chunky */
    if (m->software) dng_ent_ascii(c, 305, m->software);
    if (m->datetime) dng_ent_ascii(c, 306, m->datetime);
    if (m->artist) dng_ent_ascii(c, 315, m->artist);
    if (m->copyright) dng_ent_ascii(c, 33432, m->copyright);
    dng_ent_u1(c, 34665, DNG_LONG, g->exif_off);              /* Exif IFD */
    v[0] = 1; v[1] = 4; v[2] = 0; v[3] = 0;
    dng_ent_u(c, 50706, DNG_BYTE, 4, v);                      /* DNGVersion 1.4.0.0 */
    v[1] = 3;
    dng_ent_u(c, 50707, DNG_BYTE, 4, v);                      /* DNGBackwardVersion 1.3.0.0 */
    dng_ent_ascii(c, 50708, m->unique_model ? m->unique_model
                            : (m->model ? m->model : "Unknown camera"));
    v[0] = v[1] = v[2] = 0;
    dng_ent_u(c, 50714, DNG_SHORT, 3, v);                     /* BlackLevel per sample */
    /* The sink maps the raw clip level to 65535 and ps_merge writes exactly 65535 where every
     * sample of a channel was clipped (unclipped samples stay below it), so WhiteLevel 65535
     * marks clipped highlights as clipped. The raw response is linear within 0.3 % up to the
     * clip level (RESULTS.md, "Clip level"), hence LinearResponseLimit 1 below. */
    v[0] = v[1] = v[2] = 65535;
    dng_ent_u(c, 50717, DNG_SHORT, 3, v);                     /* WhiteLevel per sample */
    nd[0] = 1; nd[1] = 1; nd[2] = 1; nd[3] = 1;
    dng_ent_rat(c, 50718, DNG_RATIONAL, 2, nd);               /* DefaultScale 1, 1 */
    uint32_t cl = 0, ct = 0, cw = m->width, ch = m->height;
    if (m->crop_width && m->crop_height) {
        cl = m->crop_left; ct = m->crop_top; cw = m->crop_width; ch = m->crop_height;
    }
    v[0] = cl; v[1] = ct;
    dng_ent_u(c, 50719, DNG_LONG, 2, v);                      /* DefaultCropOrigin */
    v[0] = cw; v[1] = ch;
    dng_ent_u(c, 50720, DNG_LONG, 2, v);                      /* DefaultCropSize */
    dng_ent_matrix(c, 50721, m->color_matrix1);
    if (m->has_matrix2) dng_ent_matrix(c, 50722, m->color_matrix2);
    for (unsigned i = 0; i < 3u; ++i) dng_urat(nd + 2u * i, m->as_shot_neutral[i], 1, 1);
    dng_ent_rat(c, 50728, DNG_RATIONAL, 3, nd);               /* AsShotNeutral */
    dng_srat(nd, m->baseline_exposure, 0, 1);
    dng_ent_rat(c, 50730, DNG_SRATIONAL, 1, nd);              /* BaselineExposure */
    dng_urat(nd, m->baseline_noise, 1, 1);
    dng_ent_rat(c, 50731, DNG_RATIONAL, 1, nd);               /* BaselineNoise */
    dng_urat(nd, m->baseline_sharpness, 1, 1);
    dng_ent_rat(c, 50732, DNG_RATIONAL, 1, nd);               /* BaselineSharpness */
    nd[0] = 1; nd[1] = 1;
    dng_ent_rat(c, 50734, DNG_RATIONAL, 1, nd);               /* LinearResponseLimit */
    if (m->body_serial) dng_ent_ascii(c, 50735, m->body_serial); /* CameraSerialNumber */
    if (m->has_lens_spec) dng_ent_lens_spec(c, 50736, m);     /* LensInfo */
    dng_ent_u1(c, 50778, DNG_SHORT, m->illuminant1 ? m->illuminant1 : 21u);
    if (m->has_matrix2) dng_ent_u1(c, 50779, DNG_SHORT, m->illuminant2 ? m->illuminant2 : 17u);
    if (m->profile_name) dng_ent_ascii(c, 50936, m->profile_name);
    if (m->opcode_list3_bytes) {                              /* OpcodeList3 */
        if (m->opcode_list3_bytes > PS_DNG_OPCODE_LIST3_MAX) { c->err = 1; return; }
        uint8_t *p = dng_entry(c, 51022, DNG_UNDEFINED, m->opcode_list3_bytes);
        if (p) for (uint32_t i = 0; i < m->opcode_list3_bytes; ++i) p[i] = m->opcode_list3[i];
    }
    if (m->has_noise_profile) dng_ent_double(c, 51041, 6, m->noise_profile_bits);
}

static void dng_exif(dng_ctx *c, const ps_dng_meta *m)
{
    uint32_t nd[2];
    if (m->exposure_time.d) { dng_urat(nd, m->exposure_time, 0, 1); dng_ent_rat(c, 33434, DNG_RATIONAL, 1, nd); }
    if (m->fnumber.d) { dng_urat(nd, m->fnumber, 0, 1); dng_ent_rat(c, 33437, DNG_RATIONAL, 1, nd); }
    dng_ent_u1(c, 34850, DNG_SHORT, m->exposure_program);
    if (m->iso) dng_ent_u1(c, 34855, DNG_SHORT, m->iso);
    {
        uint8_t *p = dng_entry(c, 36864, DNG_UNDEFINED, 4);      /* ExifVersion "0231" */
        if (p) { p[0] = '0'; p[1] = '2'; p[2] = '3'; p[3] = '1'; }
    }
    if (m->datetime) {
        dng_ent_ascii(c, 36867, m->datetime);                    /* DateTimeOriginal */
        dng_ent_ascii(c, 36868, m->datetime);                    /* DateTimeDigitized (CreateDate) */
    }
    if (m->offset_time) {
        dng_ent_ascii(c, 36880, m->offset_time);
        dng_ent_ascii(c, 36881, m->offset_time);
        dng_ent_ascii(c, 36882, m->offset_time);
    }
    dng_srat(nd, m->exposure_bias, 0, 1);
    dng_ent_rat(c, 37380, DNG_SRATIONAL, 1, nd);
    if (m->focal_length.d) { dng_urat(nd, m->focal_length, 0, 1); dng_ent_rat(c, 37386, DNG_RATIONAL, 1, nd); }
    if (m->subsec) {
        dng_ent_ascii(c, 37520, m->subsec);
        dng_ent_ascii(c, 37521, m->subsec);
        dng_ent_ascii(c, 37522, m->subsec);
    }
    if (m->body_serial) dng_ent_ascii(c, 42033, m->body_serial);          /* BodySerialNumber */
    if (m->has_lens_spec) dng_ent_lens_spec(c, 42034, m);                  /* LensSpecification */
    if (m->lens_make) dng_ent_ascii(c, 42035, m->lens_make);
    if (m->lens_model) dng_ent_ascii(c, 42036, m->lens_model);
    if (m->lens_serial) dng_ent_ascii(c, 42037, m->lens_serial);          /* LensSerialNumber */
}

/* Lay out (buf == 0) or write (buf != 0, header_bytes zeroed bytes) the header.
 * Returns the header size, or 0 when the metadata is invalid or the file exceeds 4 GiB. */
static uint32_t dng_build(const ps_dng_meta *m, uint8_t *buf)
{
    if (!m || !m->width || !m->height) return 0;
    if (m->crop_width && m->crop_height) {
        if (m->crop_left > m->width || m->crop_width > m->width - m->crop_left) return 0;
        if (m->crop_top > m->height || m->crop_height > m->height - m->crop_top) return 0;
    }
    uint64_t row_bytes = (uint64_t)m->width * 6u;
    uint64_t pixel_bytes = row_bytes * m->height;
    if (pixel_bytes > 0xffffffffull) return 0;

    dng_geom g;
    g.strip_rows = m->strip_rows ? m->strip_rows : 64u;
    if (g.strip_rows > m->height) g.strip_rows = m->height;
    g.strips = ps_udiv32(m->height + g.strip_rows - 1u, g.strip_rows);
    g.strip_bytes = (uint32_t)row_bytes * g.strip_rows;
    g.last_strip_bytes = (uint32_t)row_bytes * (m->height - (g.strips - 1u) * g.strip_rows);
    g.data_start = 0;
    g.exif_off = 0;

    /* Counting pass. */
    dng_ctx c0, c1;
    ps_zero(&c0, sizeof(c0));
    ps_zero(&c1, sizeof(c1));
    dng_ifd0(&c0, m, &g);
    dng_exif(&c1, m);
    if (c0.err || c1.err) return 0;

    uint64_t ifd0_data = 8u + 2u + 12u * (uint64_t)c0.entries + 4u;
    uint64_t exif_off = (ifd0_data + c0.data_bytes + 3u) & ~(uint64_t)3u;
    uint64_t exif_data = exif_off + 2u + 12u * (uint64_t)c1.entries + 4u;
    uint64_t total = (exif_data + c1.data_bytes + 3u) & ~(uint64_t)3u;
    if (total + pixel_bytes > 0xffffffffull) return 0;
    if (!buf) return (uint32_t)total;

    g.data_start = (uint32_t)total;
    g.exif_off = (uint32_t)exif_off;

    ps_zero(buf, (size_t)total);
    buf[0] = 'I'; buf[1] = 'I';
    dng_put16(buf + 2, 42);
    dng_put32(buf + 4, 8);

    ps_zero(&c0, sizeof(c0));
    c0.buf = buf;
    c0.ifd_off = 8;
    c0.data_off = (uint32_t)ifd0_data;
    dng_ifd0(&c0, m, &g);
    dng_put16(buf + 8, c0.entries);
    dng_put32(buf + 8 + 2 + 12u * c0.entries, 0);             /* no next IFD */

    uint32_t n1 = c1.entries;
    ps_zero(&c1, sizeof(c1));
    c1.buf = buf;
    c1.ifd_off = (uint32_t)exif_off;
    c1.data_off = (uint32_t)exif_data;
    dng_exif(&c1, m);
    if (c0.err || c1.err || c1.entries != n1) return 0;
    dng_put16(buf + exif_off, c1.entries);
    dng_put32(buf + exif_off + 2u + 12u * c1.entries, 0);
    return (uint32_t)total;
}

uint32_t ps_dng_header_bytes(const ps_dng_meta *m)
{
    return dng_build(m, 0);
}

int ps_dng_begin(ps_dng_writer *w, const ps_dng_meta *m, uint8_t *scratch)
{
    if (!w || !m || !scratch || !w->write) return PS_ERR_ARGS;
    uint32_t bytes = dng_build(m, 0);
    if (!bytes) return PS_ERR_ARGS;
    if (dng_build(m, scratch) != bytes) return PS_ERR_ARGS;
    w->width = m->width;
    w->height = m->height;
    w->rows_written = 0;
    w->bytes_written = 0;
    if (w->write(w->ctx, scratch, bytes)) return PS_ERR_WRITE;
    w->bytes_written = bytes;
    return PS_OK;
}

static int dng_host_little_endian(void)
{
#if defined(PS_DNG_TEST_FORCE_SWAP)
    return 0;
#elif defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
    return __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__;
#else
    const uint16_t one = 1;
    return *(const uint8_t *)&one == 1u;
#endif
}

int ps_dng_rows(ps_dng_writer *w, const uint16_t *rgb, uint32_t rows)
{
    if (!w || !w->write || (!rgb && rows)) return PS_ERR_ARGS;
    if (!rows) return PS_OK;
    if (rows > w->height || w->rows_written > w->height - rows) return PS_ERR_ARGS;
    uint64_t bytes = (uint64_t)w->width * 6u * rows;
    if (bytes > 0xffffffffull) return PS_ERR_ARGS;

    if (dng_host_little_endian()) {
        if (w->write(w->ctx, rgb, (uint32_t)bytes)) return PS_ERR_WRITE;
    } else {
        /* Byte-swap through a small stack buffer, written in sequential chunks. */
        uint8_t tmp[768];
        uint64_t samples = bytes >> 1;
        uint64_t i = 0;
        while (i < samples) {
            uint32_t n = (samples - i) > 384u ? 384u : (uint32_t)(samples - i);
            for (uint32_t k = 0; k < n; ++k) {
                uint16_t s = rgb[i + k];
                tmp[2u * k] = (uint8_t)s;
                tmp[2u * k + 1u] = (uint8_t)(s >> 8);
            }
            if (w->write(w->ctx, tmp, 2u * n)) return PS_ERR_WRITE;
            i += n;
        }
    }
    w->rows_written += rows;
    w->bytes_written += bytes;
    return PS_OK;
}

int ps_dng_end(ps_dng_writer *w)
{
    if (!w) return PS_ERR_ARGS;
    return w->rows_written == w->height ? PS_OK : PS_ERR_WRITE;
}
