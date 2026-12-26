/* SPDX-License-Identifier: MIT */
/* This product includes DNG technology under license by Adobe. */
/* Desktop NEF reader/writer for Nikon Z 7II (hosted C11).
 *
 * Metadata: TIFF walk of IFD0, the full-size raw SubIFD, the Exif IFD and the Nikon
 * MakerNote (offsets relative to MakerNote + 10), using the same tags and the same
 * validation rules as the camera merge (extensions/plugins/pixel_merge/output.c).
 *
 * Pixels:
 *   - packed 14-bit: rows of (w*14/8+15)&~15 bytes, 4 samples in 7 bytes, exactly as
 *     nx_unpack_packed() in extensions/sdk/core/nef_file.c;
 *   - Nikon 14-bit lossless: one Huffman table (dcraw/LibRaw nikon_tree[5]), prediction from
 *     the previous sample of the same Bayer phase, column 0/1 seeded from the first two
 *     samples of the previous row of the same parity, initial seeds from MakerNote 0x96.
 *     Sequential decoder with a ring of the last NEF_RING decoded rows; a request older than
 *     the ring restarts from the strip start.
 */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#define _FILE_OFFSET_BITS 64

#include "nef_io.h"
#include "ps_lens.h"
#include "safe_out.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

enum {
    NEF_RING = 256,                 /* lossless: decoded rows kept for backward requests */
    NEF_IO_CHUNK = 4 << 20,         /* large buffered reads                               */
    NEF_MAX_ENTRIES = 1024,
    NEF_CODE_BITS = 12,
};

/* ------------------------------------------------------------------ helpers */

static void nef_err(char *err, size_t len, const char *fmt, ...)
{
    if (!err || !len) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, len, fmt, ap);
    va_end(ap);
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (unsigned)p[1] << 8); }
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static int file_size(FILE *f, uint64_t *size)
{
    if (fseeko(f, 0, SEEK_END)) return -1;
    off_t s = ftello(f);
    if (s < 0) return -1;
    *size = (uint64_t)s;
    return 0;
}

/* Row with the same CFA parity, clamped into [0, h). */
static uint32_t clamp_row(int64_t y, uint32_t h)
{
    if (y >= 0 && y < (int64_t)h) return (uint32_t)y;
    uint32_t parity = (uint32_t)(y & 1);
    if (y < 0) return parity < h ? parity : h - 1;
    if (h == 1) return 0;
    return ((h - 1) & 1u) == parity ? h - 1 : h - 2;
}

/* --------------------------------------------------------------- TIFF walk */

typedef struct tiff_file {
    FILE *f;
    uint64_t size;
} tiff_file;

typedef struct tiff_entry {
    uint16_t tag, type;
    uint32_t count;
    uint64_t data;        /* absolute offset of the value data            */
    uint64_t entry;       /* absolute offset of the 12-byte entry         */
    uint32_t value;       /* raw value/offset field                       */
} tiff_entry;

typedef struct tiff_ifd {
    unsigned n;
    tiff_entry e[NEF_MAX_ENTRIES];
} tiff_ifd;

static unsigned type_size(unsigned type)
{
    static const unsigned char sizes[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};
    return type < sizeof(sizes) ? sizes[type] : 0;
}

static int tf_read(tiff_file *t, uint64_t off, void *buf, size_t n)
{
    if (off > t->size || n > t->size - off) return -1;
    if (fseeko(t->f, (off_t)off, SEEK_SET)) return -1;
    return fread(buf, 1, n, t->f) == n ? 0 : -1;
}

/* Read an IFD at absolute `off`; out-of-line data offsets are relative to `base`. */
static int tf_ifd(tiff_file *t, uint64_t off, uint64_t base, tiff_ifd *ifd)
{
    uint8_t b[12];
    ifd->n = 0;
    if (tf_read(t, off, b, 2)) return -1;
    unsigned n = le16(b);
    if (!n || n > NEF_MAX_ENTRIES) return -1;
    uint8_t *raw = malloc((size_t)n * 12);
    if (!raw) return -1;
    if (tf_read(t, off + 2, raw, (size_t)n * 12)) { free(raw); return -1; }
    for (unsigned i = 0; i < n; ++i) {
        const uint8_t *p = raw + 12 * i;
        tiff_entry *e = &ifd->e[ifd->n];
        e->tag = le16(p);
        e->type = le16(p + 2);
        e->count = le32(p + 4);
        e->value = le32(p + 8);
        e->entry = off + 2 + 12 * (uint64_t)i;
        unsigned sz = type_size(e->type);
        if (!sz) continue;                       /* unknown type: skip the entry */
        uint64_t bytes = (uint64_t)sz * e->count;
        e->data = bytes <= 4 ? e->entry + 8 : base + e->value;
        if (e->data > t->size || bytes > t->size - e->data) continue;
        ifd->n++;
    }
    free(raw);
    return 0;
}

static const tiff_entry *tf_find(const tiff_ifd *ifd, unsigned tag)
{
    for (unsigned i = 0; i < ifd->n; ++i)
        if (ifd->e[i].tag == tag) return &ifd->e[i];
    return 0;
}

/* Integer element `idx` of a BYTE/SHORT/LONG/IFD entry. */
static int tf_uint(tiff_file *t, const tiff_entry *e, uint32_t idx, uint32_t *v)
{
    if (!e || idx >= e->count) return -1;
    uint8_t b[4];
    switch (e->type) {
    case 1: case 7: case 6:
        if (tf_read(t, e->data + idx, b, 1)) return -1;
        *v = b[0];
        return 0;
    case 3: case 8:
        if (tf_read(t, e->data + 2 * (uint64_t)idx, b, 2)) return -1;
        *v = le16(b);
        return 0;
    case 4: case 9: case 13:
        if (tf_read(t, e->data + 4 * (uint64_t)idx, b, 4)) return -1;
        *v = le32(b);
        return 0;
    default:
        return -1;
    }
}

static int tf_tag_uint(tiff_file *t, const tiff_ifd *ifd, unsigned tag, uint32_t *v)
{
    return tf_uint(t, tf_find(ifd, tag), 0, v);
}

static int tf_rational(tiff_file *t, const tiff_entry *e, uint32_t idx, uint32_t *n, uint32_t *d)
{
    if (!e || (e->type != 5 && e->type != 10) || idx >= e->count) return -1;
    uint8_t b[8];
    if (tf_read(t, e->data + 8 * (uint64_t)idx, b, 8)) return -1;
    *n = le32(b);
    *d = le32(b + 4);
    return 0;
}

static void tf_string(tiff_file *t, const tiff_entry *e, char *out, size_t len)
{
    out[0] = 0;
    if (!e || !len || (e->type != 2 && e->type != 7 && e->type != 1)) return;
    size_t n = e->count < len - 1 ? e->count : len - 1;
    if (tf_read(t, e->data, out, n)) { out[0] = 0; return; }
    out[n] = 0;
    /* trim trailing spaces (Exif pads some ASCII fields) */
    size_t l = strlen(out);
    while (l && out[l - 1] == ' ') out[--l] = 0;
}

/* ASCII text for copying: tf_string plus leading spaces removed and NULs inside the count
 * ending the string; an all-space field (Nikon pads unset Artist/Copyright) becomes "". */
static void tf_text(tiff_file *t, const tiff_entry *e, char *out, size_t len)
{
    if (e && e->type != 2) { out[0] = 0; return; }
    tf_string(t, e, out, len);
    size_t l = strlen(out), s = 0;
    while (s < l && out[s] == ' ') ++s;
    if (s) memmove(out, out + s, l - s + 1);
    for (size_t i = 0; out[i]; ++i)
        if ((unsigned char)out[i] < 0x20 && out[i] != '\t') { out[i] = 0; break; }
}

static int32_t round_div_s64(int64_t num, int64_t den)
{
    /* den > 0; symmetric rounding (half away from zero). */
    int64_t q = num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
    return (int32_t)q;
}

/* One axis of the 0x54 payload: int32 value, uint32 units per pixel (output.c rules). */
static int position_axis(const uint8_t *p, int32_t *q8, int32_t *x16)
{
    int32_t value = (int32_t)le32(p);
    uint32_t units = le32(p + 4);
    if (!units || units > 16384 || value < -(int64_t)8 * units || value > (int64_t)8 * units) return 0;
    *q8 = round_div_s64((int64_t)value * 256, units);
    *x16 = round_div_s64((int64_t)value * 16, units);   /* merge_position_axis (output.c) */
    return 1;
}

/* ------------------------------------------------------------- metadata */

int nef_read_meta(const char *path, nef_meta *m, char *err, size_t err_len)
{
    memset(m, 0, sizeof(*m));
    m->info.orientation = 1;
    for (int c = 0; c < 4; ++c) m->info.wb_q10[c] = 1024;
    FILE *f = fopen(path, "rb");
    if (!f) { nef_err(err, err_len, "%s: %s", path, strerror(errno)); return -1; }
    tiff_file t = {f, 0};
    tiff_ifd *ifd = malloc(sizeof(*ifd));
    tiff_ifd *sub = malloc(sizeof(*sub));
    int rc = -1;
    if (!ifd || !sub) { nef_err(err, err_len, "out of memory"); goto done; }
    uint8_t h[16];
    if (file_size(f, &t.size) || tf_read(&t, 0, h, 8) || memcmp(h, "II*\0", 4)) {
        nef_err(err, err_len, "%s: not a little-endian TIFF/NEF", path);
        goto done;
    }
    uint32_t ifd0 = le32(h + 4);
    if (tf_ifd(&t, ifd0, 0, ifd)) { nef_err(err, err_len, "%s: bad IFD0", path); goto done; }

    tf_string(&t, tf_find(ifd, 0x10f), m->make, sizeof(m->make));
    tf_string(&t, tf_find(ifd, 0x110), m->model, sizeof(m->model));
    /* Nikon Z 7II only: every constant below (geometry, CFA, colour matrix, lens table) is
     * for this body. */
    if (strcmp(m->make, NEF_Z7II_MAKE) || strcmp(m->model, NEF_Z7II_MODEL)) {
        nef_err(err, err_len, "%s: camera '%s %s' is not supported; this tool reads Nikon Z 7II NEFs only "
                "(Exif Model \"" NEF_Z7II_MODEL "\")", path, m->make, m->model);
        goto done;
    }
    tf_text(&t, tf_find(ifd, 0x10e), m->image_description, sizeof(m->image_description));
    tf_text(&t, tf_find(ifd, 0x13b), m->artist, sizeof(m->artist));
    {
        const tiff_entry *a = tf_find(ifd, 0x13b);
        if (a && a->type == 2 && a->count > 1) { m->artist_offset = a->data; m->artist_bytes = a->count; }
    }
    tf_text(&t, tf_find(ifd, 0x8298), m->copyright, sizeof(m->copyright));
    uint32_t v;
    if (!tf_tag_uint(&t, ifd, 0x112, &v) && v >= 1 && v <= 8) m->info.orientation = (uint8_t)v;
    uint32_t exif_off = 0;
    if (tf_tag_uint(&t, ifd, 0x8769, &exif_off)) exif_off = 0;

    /* ---- full-size raw SubIFD */
    const tiff_entry *subs = tf_find(ifd, 0x14a);
    if (!subs) { nef_err(err, err_len, "%s: no SubIFDs", path); goto done; }
    uint64_t best_area = 0;
    uint32_t best_off = 0;
    for (uint32_t i = 0; i < subs->count && i < 16; ++i) {
        uint32_t off;
        if (tf_uint(&t, subs, i, &off) || tf_ifd(&t, off, 0, sub)) continue;
        uint32_t nst = 0, photo = 0, w = 0, hh = 0;
        tf_tag_uint(&t, sub, 0xfe, &nst);
        tf_tag_uint(&t, sub, 0x106, &photo);
        tf_tag_uint(&t, sub, 0x100, &w);
        tf_tag_uint(&t, sub, 0x101, &hh);
        if (nst != 0 || photo != 32803) continue;
        if ((uint64_t)w * hh > best_area) { best_area = (uint64_t)w * hh; best_off = off; }
    }
    if (!best_area || tf_ifd(&t, best_off, 0, sub)) {
        nef_err(err, err_len, "%s: no full-size CFA raw SubIFD", path);
        goto done;
    }
    uint32_t w = 0, hh = 0, bps = 0, spp = 1, strip = 0, sbytes = 0;
    tf_tag_uint(&t, sub, 0x100, &w);
    tf_tag_uint(&t, sub, 0x101, &hh);
    tf_tag_uint(&t, sub, 0x102, &bps);
    tf_tag_uint(&t, sub, 0x115, &spp);
    const tiff_entry *so = tf_find(sub, 0x111), *sb = tf_find(sub, 0x117);
    if (!so || !sb || so->count != 1 || sb->count != 1 || tf_uint(&t, so, 0, &strip) ||
        tf_uint(&t, sb, 0, &sbytes)) {
        nef_err(err, err_len, "%s: raw IFD must have exactly one strip", path);
        goto done;
    }
    if (!w || !hh || w > 65536 || hh > 65536 || spp != 1 || bps < 8 || bps > 16) {
        nef_err(err, err_len, "%s: unexpected raw geometry %ux%u bps %u spp %u", path, w, hh, bps, spp);
        goto done;
    }
    if (strip < 8 || strip > t.size || sbytes > t.size - strip || !sbytes) {
        nef_err(err, err_len, "%s: raw strip outside the file", path);
        goto done;
    }
    const tiff_entry *cfa = tf_find(sub, 0x828e);
    uint8_t cfab[4] = {9, 9, 9, 9};
    if (!cfa || cfa->count != 4 || tf_read(&t, cfa->data, cfab, 4)) {
        nef_err(err, err_len, "%s: no CFA pattern", path);
        goto done;
    }
    memcpy(m->cfa, cfab, 4);
    m->info.raw_width = w;
    m->info.raw_height = hh;
    m->info.left = 0; m->info.top = 0; m->info.width = w; m->info.height = hh;
    m->info.white = (uint16_t)((1u << bps) - 1u);
    m->strip_offset = strip;
    m->strip_bytes = sbytes;
    /* NikonNEFInfo (0xc7d5, UNDEFINED) in the raw SubIFD: the lens's own correction data.
     * The camera glue reads the same tag from the same IFD, up to the same 2048 bytes
     * (pixel_merge/output.c). */
    ps_lens_shot_parse(0, 0, &m->lens_shot);
    const tiff_entry *nefinfo = tf_find(sub, 0xc7d5);
    if (nefinfo && nefinfo->type == 7 && nefinfo->count >= 20 && nefinfo->count <= 2048) {
        uint8_t *blob = malloc(nefinfo->count);
        if (blob && !tf_read(&t, nefinfo->data, blob, nefinfo->count))
            ps_lens_shot_parse(blob, nefinfo->count, &m->lens_shot);
        free(blob);
    }

    /* ---- Exif IFD */
    uint32_t note = 0, note_bytes = 0;
    if (exif_off && !tf_ifd(&t, exif_off, 0, sub)) {
        const tiff_entry *e;
        uint32_t n, d;
        if (!tf_rational(&t, tf_find(sub, 0x829a), 0, &n, &d)) {
            m->exposure_time = (ps_urational){n, d};
            m->info.exposure_num = n; m->info.exposure_den = d;
        }
        if (!tf_rational(&t, tf_find(sub, 0x829d), 0, &n, &d)) m->fnumber = (ps_urational){n, d};
        if (!tf_rational(&t, tf_find(sub, 0x920a), 0, &n, &d)) m->focal_length = (ps_urational){n, d};
        if (!tf_rational(&t, tf_find(sub, 0x9204), 0, &n, &d))
            m->exposure_bias = (ps_srational){(int32_t)n, (int32_t)d};
        if (!tf_tag_uint(&t, sub, 0x8822, &v)) m->exposure_program = (uint16_t)v;
        if (!tf_tag_uint(&t, sub, 0x8827, &v)) m->info.iso = v;
        if ((e = tf_find(sub, 0x8827)) && e->type == 3 && e->count == 1) m->iso_offset = e->data;
        if ((e = tf_find(sub, 0x8832)) && e->type == 4 && e->count == 1) m->rei_offset = e->data;
        tf_string(&t, tf_find(sub, 0x9003), m->datetime, sizeof(m->datetime));
        tf_string(&t, tf_find(sub, 0x9291), m->subsec, sizeof(m->subsec));
        tf_string(&t, tf_find(sub, 0x9011), m->offset_time, sizeof(m->offset_time));
        tf_string(&t, tf_find(sub, 0xa433), m->lens_make, sizeof(m->lens_make));
        tf_string(&t, tf_find(sub, 0xa434), m->lens_model, sizeof(m->lens_model));
        tf_text(&t, tf_find(sub, 0xa431), m->body_serial, sizeof(m->body_serial));
        tf_text(&t, tf_find(sub, 0xa435), m->lens_serial, sizeof(m->lens_serial));
        if ((e = tf_find(sub, 0xa432)) && e->type == 5 && e->count == 4) {
            int ok = 1;
            for (uint32_t i = 0; i < 4 && ok; ++i)
                ok = !tf_rational(&t, e, i, &m->lens_spec[i].n, &m->lens_spec[i].d);
            m->has_lens_spec = (uint8_t)ok;
        }
        if ((e = tf_find(sub, 0x927c)) && e->type == 7 && e->count >= 24) {
            note = (uint32_t)e->data;
            note_bytes = e->count;
        }
    }
    if (!note) { nef_err(err, err_len, "%s: no Nikon MakerNote", path); goto done; }
    m->makernote_offset = note;
    m->makernote_bytes = note_bytes;

    /* ---- MakerNote: "Nikon\0" + version, then a little-endian TIFF at note+10. */
    uint8_t nh[18];
    if (tf_read(&t, note, nh, 18) || memcmp(nh, "Nikon\0", 6) || memcmp(nh + 10, "II*\0", 4)) {
        nef_err(err, err_len, "%s: unsupported MakerNote header", path);
        goto done;
    }
    uint64_t base = (uint64_t)note + 10;
    uint32_t mn_ifd = le32(nh + 14);
    if (mn_ifd < 8 || mn_ifd >= note_bytes || tf_ifd(&t, base + mn_ifd, base, sub)) {
        nef_err(err, err_len, "%s: bad MakerNote IFD", path);
        goto done;
    }
    /* Keep every MakerNote reference inside the MakerNote. */
    uint64_t note_end = (uint64_t)note + note_bytes;
    const tiff_entry *e;
    uint8_t buf[48];

    if ((e = tf_find(sub, 0x45)) && e->type == 3 && e->count == 4 && e->data + 8 <= note_end &&
        !tf_read(&t, e->data, buf, 8)) {
        uint32_t l = le16(buf), tp = le16(buf + 2), cw = le16(buf + 4), ch = le16(buf + 6);
        if (cw && ch && l + cw <= w && tp + ch <= hh) {
            m->info.left = l; m->info.top = tp; m->info.width = cw; m->info.height = ch;
        }
    }
    int have_black = 0;
    if ((e = tf_find(sub, 0x3d)) && e->type == 3 && e->count == 4 && e->data + 8 <= note_end &&
        !tf_read(&t, e->data, buf, 8)) {
        for (int c = 0; c < 4; ++c) m->info.black[c] = le16(buf + 2 * c);
        have_black = 1;
        m->black_offset = e->data;
    }
    if ((e = tf_find(sub, 0x0c)) && e->type == 5 && e->count >= 4 && e->data + 32 <= note_end &&
        !tf_read(&t, e->data, buf, 32)) {
        /* Rationals in order R, B, G1, G2. */
        double g[4];
        int ok = 1;
        for (int i = 0; i < 4; ++i) {
            uint32_t n = le32(buf + 8 * i), d = le32(buf + 8 * i + 4);
            if (!n || !d) { ok = 0; break; }
            g[i] = (double)n / (double)d;
        }
        if (ok) m->wb_offset = e->data;
        if (ok) {
            double green = 0.5 * (g[2] + g[3]);
            const double rggb[4] = {g[0], g[2], g[3], g[1]};
            /* The camera glue's range (output.c merge_read_note): each level within 1/8..8 and
             * R, B at most 4 x green; anything else refuses the file there and here. It also
             * keeps the Q10 conversion below in range. */
            for (int c = 0; c < 4; ++c)
                if (!(g[c] >= 0.125 && g[c] <= 8.0 && rggb[c] <= 4.0 * green)) {
                    nef_err(err, err_len, "%s: MakerNote white balance (0x0c) out of range", path);
                    goto done;
                }
            for (int c = 0; c < 4; ++c)
                m->info.wb_q10[c] = (uint32_t)(rggb[c] * 1024.0 / green + 0.5);
        }
    }
    if ((e = tf_find(sub, 0x54)) && e->type == 7 && e->count >= 20 && e->data + 20 <= note_end &&
        !tf_read(&t, e->data, buf, 20) && !memcmp(buf, "0100", 4)) {
        m->position_tag_offset = (uint32_t)e->data;
        int32_t dx, dy, x16, y16;
        if (position_axis(buf + 4, &dx, &x16) && position_axis(buf + 12, &dy, &y16)) {
            m->info.recorded_dx_q8 = dx;
            m->info.recorded_dy_q8 = dy;
            m->recorded_x16 = x16;
            m->recorded_y16 = y16;
            m->info.recorded_valid = 1;
        }
    }
    if (!m->body_serial[0] && (e = tf_find(sub, 0x1d)) && e->type == 2 && e->data + e->count <= note_end)
        tf_text(&t, e, m->body_serial, sizeof(m->body_serial));
    uint32_t comp = 0;
    if ((e = tf_find(sub, 0x93)) && e->type == 3 && e->count >= 1) tf_uint(&t, e, 0, &comp);
    uint32_t row_bytes = (uint32_t)(((uint64_t)w * 14 / 8 + 15) & ~(uint64_t)15);
    if (!comp && bps == 14 && (uint64_t)row_bytes * hh == sbytes) comp = NEF_PACKED14;
    if ((e = tf_find(sub, 0x96)) && e->type == 7 && e->count >= 10 && e->data + 10 <= note_end &&
        !tf_read(&t, e->data, buf, 10)) {
        m->lossless_version = le16(buf);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x) m->lossless_seed[y][x] = (int16_t)le16(buf + 2 + 4 * y + 2 * x);
    }

    /* ---- validation */
    if (memcmp(m->cfa, "\0\1\1\2", 4)) {
        nef_err(err, err_len, "%s: CFA pattern %u%u%u%u, expected RGGB (0112)", path,
                m->cfa[0], m->cfa[1], m->cfa[2], m->cfa[3]);
        goto done;
    }
    if (!have_black) { nef_err(err, err_len, "%s: no MakerNote black level (0x3d)", path); goto done; }
    if ((m->info.left | m->info.top) & 1u) {
        nef_err(err, err_len, "%s: crop origin %u,%u is not on the RGGB phase", path, m->info.left,
                m->info.top);
        goto done;
    }
    if (w != NEF_Z7II_RAW_WIDTH || hh != NEF_Z7II_RAW_HEIGHT || m->info.left != NEF_Z7II_LEFT ||
        m->info.top != NEF_Z7II_TOP || m->info.width != NEF_Z7II_WIDTH || m->info.height != NEF_Z7II_HEIGHT) {
        nef_err(err, err_len, "%s: raw %ux%u, image %ux%u at %u,%u; a Z 7II NEF with the FX (36x24) image "
                "area has raw %ux%u and image %ux%u at %u,%u (DX, 1:1, 5:4 and 16:9 are not supported)",
                path, w, hh, m->info.width, m->info.height, m->info.left, m->info.top, NEF_Z7II_RAW_WIDTH,
                NEF_Z7II_RAW_HEIGHT, NEF_Z7II_WIDTH, NEF_Z7II_HEIGHT, NEF_Z7II_LEFT, NEF_Z7II_TOP);
        goto done;
    }
    if (bps != 14) {
        nef_err(err, err_len, "%s: %u-bit NEF; set NEF (RAW) bit depth to 14-bit on the Z 7II", path, bps);
        goto done;
    }
    if (comp == NEF_PACKED14) {
        /* exactly rows x padded row bytes, as LibRaw and the camera glue require (F14) */
        if (bps != 14 || (w & 3u) || (uint64_t)row_bytes * hh != sbytes) {
            nef_err(err, err_len, "%s: packed 14-bit strip has an unexpected layout", path);
            goto done;
        }
        m->compression = NEF_PACKED14;
    } else if (comp == NEF_LOSSLESS) {
        if (bps != 14 || (m->lossless_version & 0xff) != 0x46 || (m->lossless_version >> 8) != 0x30) {
            nef_err(err, err_len, "%s: lossless NEF needs 14 bits and MakerNote 0x96 version 0x3046 (got %u bits, 0x%04x)",
                    path, bps, m->lossless_version);
            goto done;
        }
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x)
                if (m->lossless_seed[y][x] < 0 || m->lossless_seed[y][x] > 16383) {
                    nef_err(err, err_len, "%s: bad lossless seed", path);
                    goto done;
                }
        m->compression = NEF_LOSSLESS;
    } else {
        m->compression = NEF_UNSUPPORTED;
        nef_err(err, err_len, "%s: unsupported NEF compression %u; set NEF (RAW) compression to \"Lossless "
                "compressed\" or \"Uncompressed\" on the Z 7II (\"Compressed\" is lossy)", path, comp);
        goto done;
    }
    for (int c = 0; c < 4; ++c)
        if (m->info.black[c] >= m->info.white) {
            nef_err(err, err_len, "%s: black level %u above white", path, m->info.black[c]);
            goto done;
        }
    rc = 0;
done:
    free(ifd);
    free(sub);
    fclose(f);
    return rc;
}

/* ---------------------------------------------------------------- reader */

typedef struct nef_codes {
    uint8_t prefix[256];                  /* (code length << 4) | diff length    */
    int16_t fast[1u << NEF_CODE_BITS];    /* 16*diff + total bits, 0 = slow path */
} nef_codes;

struct nef_reader {
    FILE *f;
    nef_meta m;
    uint32_t w, h, row_bytes;
    uint64_t bytes_read;
    uint64_t file_pos;          /* current OS file position (to skip redundant seeks) */
    uint8_t *in;                /* NEF_IO_CHUNK + 16 bytes slack                       */
    /* lossless state */
    nef_codes *codes;
    uint16_t *ring;             /* NEF_RING rows                                       */
    uint32_t next_row;          /* next row the decoder will produce                   */
    uint64_t next_in;           /* file offset of the next byte to load into `in`      */
    uint64_t strip_end;
    size_t in_pos, in_len;
    int at_end;                 /* in[] holds the last strip bytes + zero padding      */
    uint64_t bitbuf;
    unsigned bits;
    int vpred[2][2];
    int failed;
};

static int jpeg_extend(uint32_t v, unsigned len)
{
    if (!len) return 0;
    int d = (int)v;
    if (!(v & (1u << (len - 1)))) d -= (int)((1u << len) - 1u);
    return d;
}

static void build_codes(nef_codes *c)
{
    /* Nikon 14-bit lossless (dcraw/LibRaw nikon_tree[5]), same as output.c merge_huffman. */
    static const uint8_t counts[8] = {0, 1, 4, 2, 2, 3, 1, 2};
    static const uint8_t symbols[15] = {7, 6, 8, 5, 9, 4, 10, 3, 11, 12, 2, 0, 1, 13, 14};
    unsigned idx = 0, at = 0;
    for (unsigned len = 1; len <= 8; ++len)
        for (unsigned i = 0; i < counts[len - 1]; ++i) {
            uint8_t entry = (uint8_t)(len << 4 | symbols[idx++]);
            for (unsigned span = 1u << (8 - len); span--;) c->prefix[at++] = entry;
        }
    for (unsigned i = 0; i < (1u << NEF_CODE_BITS); ++i) {
        unsigned sym = c->prefix[i >> (NEF_CODE_BITS - 8)];
        unsigned len = sym & 15u, total = (sym >> 4) + len;
        if (total > NEF_CODE_BITS) { c->fast[i] = 0; continue; }
        uint32_t bitsv = (i >> (NEF_CODE_BITS - total)) & ((1u << len) - 1u);
        c->fast[i] = (int16_t)(16 * jpeg_extend(bitsv, len) + (int)total);
    }
}

static int rd_seek(nef_reader *r, uint64_t off)
{
    if (r->file_pos == off) return 0;
    if (fseeko(r->f, (off_t)off, SEEK_SET)) return -1;
    r->file_pos = off;
    return 0;
}

static size_t rd_read(nef_reader *r, void *dst, size_t n)
{
    size_t got = fread(dst, 1, n, r->f);
    r->bytes_read += got;
    r->file_pos += got;
    return got;
}

static void unpack_packed14(uint16_t *px, const uint8_t *in, uint32_t w, uint32_t rows, uint32_t row_bytes)
{
    for (uint32_t y = 0; y < rows; ++y) {
        const uint8_t *p = in + (size_t)y * row_bytes;
        for (uint32_t x = 0; x < w; x += 4, p += 7, px += 4) {
            px[0] = (uint16_t)((p[0] | (unsigned)p[1] << 8) & 0x3fffu);
            px[1] = (uint16_t)(((p[1] >> 6) | (unsigned)p[2] << 2 | (unsigned)p[3] << 10) & 0x3fffu);
            px[2] = (uint16_t)(((p[3] >> 4) | (unsigned)p[4] << 4 | (unsigned)p[5] << 12) & 0x3fffu);
            px[3] = (uint16_t)((p[5] >> 2) | (unsigned)p[6] << 6);
        }
    }
}

static void pack_packed14(uint8_t *out, const uint16_t *px, uint32_t w)
{
    for (uint32_t x = 0; x < w; x += 4, out += 7, px += 4) {
        unsigned a = px[0] > 16383 ? 16383 : px[0], b = px[1] > 16383 ? 16383 : px[1];
        unsigned c = px[2] > 16383 ? 16383 : px[2], d = px[3] > 16383 ? 16383 : px[3];
        out[0] = (uint8_t)a;
        out[1] = (uint8_t)((a >> 8) | (b << 6));
        out[2] = (uint8_t)(b >> 2);
        out[3] = (uint8_t)((b >> 10) | (c << 4));
        out[4] = (uint8_t)(c >> 4);
        out[5] = (uint8_t)((c >> 12) | (d << 2));
        out[6] = (uint8_t)(d >> 6);
    }
}

/* Packed: contiguous valid rows [s0, s0+n) into dst. */
static int packed_rows(nef_reader *r, uint32_t s0, uint32_t n, uint16_t *dst)
{
    uint32_t per = NEF_IO_CHUNK / r->row_bytes;
    if (!per) per = 1;
    while (n) {
        uint32_t k = n < per ? n : per;
        size_t bytes = (size_t)k * r->row_bytes;
        if (rd_seek(r, r->m.strip_offset + (uint64_t)s0 * r->row_bytes) || rd_read(r, r->in, bytes) != bytes)
            return -1;
        unpack_packed14(dst, r->in, r->w, k, r->row_bytes);
        dst += (size_t)k * r->w;
        s0 += k;
        n -= k;
    }
    return 0;
}

static void ll_restart(nef_reader *r)
{
    r->next_row = 0;
    r->next_in = r->m.strip_offset;
    r->in_pos = r->in_len = 0;
    r->at_end = 0;
    r->bitbuf = 0;
    r->bits = 0;
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) r->vpred[y][x] = r->m.lossless_seed[y][x];
}

/* Make at least 8 loadable bytes available at in[in_pos] (zero padding past the strip end). */
static int ll_fill(nef_reader *r)
{
    if (r->at_end) return 0;
    size_t tail = r->in_len - r->in_pos;
    if (tail) memmove(r->in, r->in + r->in_pos, tail);
    r->in_pos = 0;
    r->in_len = tail;
    uint64_t left = r->strip_end - r->next_in;
    size_t want = NEF_IO_CHUNK - tail;
    if (want > left) want = (size_t)left;
    if (want) {
        if (rd_seek(r, r->next_in) || rd_read(r, r->in + tail, want) != want) return -1;
        r->next_in += want;
        r->in_len += want;
    }
    if (r->next_in >= r->strip_end) {
        memset(r->in + r->in_len, 0, 16);
        r->at_end = 1;
    }
    return 0;
}

static inline uint64_t load_be64(const uint8_t *p)
{
    uint64_t v;
    memcpy(&v, p, 8);
#if defined(__GNUC__) || defined(__clang__)
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = __builtin_bswap64(v);
#endif
#else
    const uint8_t *b = p;
    v = 0;
    for (int i = 0; i < 8; ++i) v = v << 8 | b[i];
#endif
    return v;
}

/* One Huffman-coded difference (bit buffer MSB-aligned, at least 32 valid bits on return). */
#define LL_DECODE(diff)                                                                     \
    do {                                                                                    \
        if (bits < 32) {                                                                    \
            if (in_pos + 8 > r->in_len) { /* not in_len - in_pos: in_pos may pass in_len */ \
                if (!r->at_end) {                                                           \
                    r->in_pos = in_pos;                                                     \
                    if (ll_fill(r)) return -1;                                              \
                    in_pos = r->in_pos;                                                     \
                }                                                                           \
                if (r->at_end && in_pos > r->in_len + 8) return -1; /* ran off the strip */ \
            }                                                                               \
            /* Branchless refill: a partially loaded byte is reloaded identically later. */ \
            bitbuf |= load_be64(r->in + in_pos) >> bits;                                    \
            unsigned nbytes_ = (63u - bits) >> 3;                                           \
            in_pos += nbytes_;                                                              \
            bits += nbytes_ << 3;                                                           \
        }                                                                                   \
        int e_ = c->fast[bitbuf >> (64 - NEF_CODE_BITS)];                                   \
        unsigned used_;                                                                     \
        if (__builtin_expect(e_ != 0, 1)) {                                                 \
            used_ = (unsigned)e_ & 15u;                                                     \
            (diff) = e_ >> 4;                                                               \
        } else {                                                                            \
            unsigned sym_ = c->prefix[bitbuf >> 56];                                        \
            unsigned len_ = sym_ & 15u, cl_ = sym_ >> 4;                                    \
            used_ = cl_ + len_;                                                             \
            uint32_t v_ = len_ ? (uint32_t)((bitbuf << cl_) >> (64 - len_)) : 0;            \
            (diff) = jpeg_extend(v_, len_);                                                 \
        }                                                                                   \
        bitbuf <<= used_;                                                                   \
        bits -= used_;                                                                      \
    } while (0)

static int ll_decode_row(nef_reader *r, uint16_t *out, uint32_t y)
{
    const nef_codes *c = r->codes;
    uint64_t bitbuf = r->bitbuf;
    unsigned bits = r->bits;
    size_t in_pos = r->in_pos;
    const uint32_t w = r->w;
    int *vp = r->vpred[y & 1u];
    int diff, p0, p1;
    /* Columns 0 and 1 predict from the first samples of the previous row of this parity. */
    LL_DECODE(diff);
    p0 = vp[0] += diff;
    LL_DECODE(diff);
    p1 = vp[1] += diff;
    if ((unsigned)p0 >= 16384u || (unsigned)p1 >= 16384u) return -1;
    out[0] = (uint16_t)p0;
    out[1] = (uint16_t)p1;
    unsigned bad = 0;
    for (uint32_t x = 2; x + 1 < w; x += 2) {
        LL_DECODE(diff);
        p0 += diff;
        LL_DECODE(diff);
        p1 += diff;
        bad |= (unsigned)p0 | (unsigned)p1;
        out[x] = (uint16_t)p0;
        out[x + 1] = (uint16_t)p1;
    }
    if (w & 1u) {
        LL_DECODE(diff);
        p0 += diff;
        bad |= (unsigned)p0;
        out[w - 1] = (uint16_t)p0;
    }
    /* Any negative or >= 16384 intermediate sets a bit >= 14 (all values stay within int range). */
    if (bad >> 14) return -1;
    r->bitbuf = bitbuf;
    r->bits = bits;
    r->in_pos = in_pos;
    /* Consumed more than 32 bits of the zero padding past the real strip data: corrupt. */
    if (r->at_end && in_pos > r->in_len && (in_pos - r->in_len) * 8 > (uint64_t)bits + 32) return -1;
    return 0;
}

static const uint16_t *ll_row(nef_reader *r, uint32_t s)
{
    if (r->failed) return 0;
    if ((uint64_t)s + NEF_RING < r->next_row) ll_restart(r);
    while (r->next_row <= s) {
        uint16_t *dst = r->ring + (size_t)(r->next_row % NEF_RING) * r->w;
        if (ll_decode_row(r, dst, r->next_row)) { r->failed = 1; return 0; }
        r->next_row++;
    }
    return r->ring + (size_t)(s % NEF_RING) * r->w;
}

static int fetch_rows(nef_reader *r, uint32_t s0, uint32_t n, uint16_t *dst)
{
    if (r->m.compression == NEF_PACKED14) return packed_rows(r, s0, n, dst);
    for (uint32_t i = 0; i < n; ++i) {
        const uint16_t *row = ll_row(r, s0 + i);
        if (!row) return -1;
        memcpy(dst + (size_t)i * r->w, row, (size_t)r->w * 2);
    }
    return 0;
}

nef_reader *nef_open(const char *path, const nef_meta *meta, char *err, size_t err_len)
{
    if (!meta || (meta->compression != NEF_PACKED14 && meta->compression != NEF_LOSSLESS)) {
        nef_err(err, err_len, "%s: unsupported compression", path);
        return 0;
    }
    nef_reader *r = calloc(1, sizeof(*r));
    if (!r) { nef_err(err, err_len, "out of memory"); return 0; }
    r->m = *meta;
    r->w = meta->info.raw_width;
    r->h = meta->info.raw_height;
    r->row_bytes = (uint32_t)(((uint64_t)r->w * 14 / 8 + 15) & ~(uint64_t)15);
    r->strip_end = meta->strip_offset + meta->strip_bytes;
    r->f = fopen(path, "rb");
    if (!r->f) {
        nef_err(err, err_len, "%s: %s", path, strerror(errno));
        free(r);
        return 0;
    }
    /* Unbuffered stdio: every read is one large read() straight into the caller buffer. */
    setvbuf(r->f, 0, _IONBF, 0);
    r->file_pos = 0;
    r->in = malloc((size_t)NEF_IO_CHUNK + 16);
    if (!r->in) goto oom;
    if (meta->compression == NEF_LOSSLESS) {
        r->codes = malloc(sizeof(*r->codes));
        r->ring = malloc((size_t)NEF_RING * r->w * 2);
        if (!r->codes || !r->ring) goto oom;
        build_codes(r->codes);
        ll_restart(r);
    }
    return r;
oom:
    nef_err(err, err_len, "out of memory");
    nef_close(r);
    return 0;
}

int nef_read_rows(nef_reader *r, int y0, unsigned rows, uint16_t *dst)
{
    if (!r || !dst) return -1;
    unsigned i = 0;
    while (i < rows) {
        int64_t y = (int64_t)y0 + i;
        if (y >= 0 && y < (int64_t)r->h) {
            uint32_t k = (uint32_t)((int64_t)r->h - y);
            if (k > rows - i) k = rows - i;
            if (fetch_rows(r, (uint32_t)y, k, dst + (size_t)i * r->w)) return -1;
            i += k;
        } else {
            if (fetch_rows(r, clamp_row(y, r->h), 1, dst + (size_t)i * r->w)) return -1;
            ++i;
        }
    }
    return 0;
}

void nef_close(nef_reader *r)
{
    if (!r) return;
    if (r->f) fclose(r->f);
    free(r->in);
    free(r->codes);
    free(r->ring);
    free(r);
}

uint64_t nef_bytes_read(const nef_reader *r) { return r ? r->bytes_read : 0; }

uint16_t *nef_load_full(const char *path, nef_meta *meta, char *err, size_t err_len)
{
    if (nef_read_meta(path, meta, err, err_len)) return 0;
    nef_reader *r = nef_open(path, meta, err, err_len);
    if (!r) return 0;
    size_t n = (size_t)meta->info.raw_width * meta->info.raw_height;
    uint16_t *raw = malloc(n * 2);
    if (!raw) {
        nef_err(err, err_len, "out of memory");
    } else if (nef_read_rows(r, 0, meta->info.raw_height, raw)) {
        nef_err(err, err_len, "%s: raw decode failed", path);
        free(raw);
        raw = 0;
    }
    nef_close(r);
    return raw;
}

/* ---------------------------------------------------------------- writer */

static int copy_range(FILE *in, FILE *out, uint64_t from, uint64_t bytes, uint8_t *buf)
{
    if (fseeko(in, (off_t)from, SEEK_SET)) return -1;
    while (bytes) {
        size_t k = bytes > NEF_IO_CHUNK ? NEF_IO_CHUNK : (size_t)bytes;
        if (fread(buf, 1, k, in) != k || fwrite(buf, 1, k, out) != k) return -1;
        bytes -= k;
    }
    return 0;
}

static int write_at(FILE *f, uint64_t off, const void *p, size_t n)
{
    return fseeko(f, (off_t)off, SEEK_SET) || fwrite(p, 1, n, f) != n ? -1 : 0;
}

static int nef_write_frame(const char *template_path, const char *out_path, const uint16_t *raw,
                           int position_valid, int32_t pos_dx_q4, int32_t pos_dy_q4,
                           const nef_wrap_meta *wm, char *err, size_t err_len)
{
    nef_meta m;
    if (nef_read_meta(template_path, &m, err, err_len)) return -1;
    if (m.compression != NEF_PACKED14) {
        nef_err(err, err_len, "%s: template must be a packed 14-bit NEF", template_path);
        return -1;
    }
    const uint32_t w = m.info.raw_width, h = m.info.raw_height;
    const uint32_t row_bytes = (uint32_t)(((uint64_t)w * 14 / 8 + 15) & ~(uint64_t)15);
    const uint64_t pixel_bytes = (uint64_t)row_bytes * h;
    if (same_file(template_path, out_path)) {
        nef_err(err, err_len, "%s: the output would overwrite its template", out_path);
        return -1;
    }
    FILE *in = fopen(template_path, "rb"), *out = 0;
    safe_out so = {0, 0, 0};
    uint8_t *buf = malloc((size_t)NEF_IO_CHUNK);
    uint64_t size = 0;
    int rc = -1;
    if (!in || !buf || file_size(in, &size)) {
        nef_err(err, err_len, "%s: cannot read template", template_path);
        goto done;
    }
    if (!safe_out_open(&so, out_path, "w+b")) out = so.f;
    if (!out) { nef_err(err, err_len, "%s: %s", out_path, strerror(errno)); goto done; }

    /* 1. everything before the strip */
    if (copy_range(in, out, 0, m.strip_offset, buf)) goto io;
    /* 2. pixel rows: keep the template's row padding bytes, overwrite the samples */
    uint32_t per = NEF_IO_CHUNK / row_bytes;
    for (uint32_t y = 0; y < h;) {
        uint32_t k = h - y < per ? h - y : per;
        size_t bytes = (size_t)k * row_bytes;
        if (fseeko(in, (off_t)(m.strip_offset + (uint64_t)y * row_bytes), SEEK_SET) ||
            fread(buf, 1, bytes, in) != bytes) goto io;
        for (uint32_t i = 0; i < k; ++i)
            pack_packed14(buf + (size_t)i * row_bytes, raw + (size_t)(y + i) * w, w);
        if (fwrite(buf, 1, bytes, out) != bytes) goto io;
        y += k;
    }
    /* 3. the rest of the file (strip slack, trailing data) */
    if (copy_range(in, out, m.strip_offset + pixel_bytes, size - m.strip_offset - pixel_bytes, buf)) goto io;

    /* 4. MakerNote 0x54 recorded position, in place, keeping the units */
    if (position_valid && m.position_tag_offset) {
        uint8_t p[20];
        if (fseeko(out, (off_t)m.position_tag_offset, SEEK_SET) || fread(p, 1, 20, out) != 20) goto io;
        int32_t q4[2] = {pos_dx_q4, pos_dy_q4};
        for (int a = 0; a < 2; ++a) {
            uint32_t units = le32(p + 8 + 8 * a);
            if (!units || units > 16384) {
                nef_err(err, err_len, "%s: 0x54 units %u invalid", template_path, units);
                goto fail;
            }
            int64_t value = round_div_s64((int64_t)q4[a] * units, 16);
            if (value < -(int64_t)8 * units || value > (int64_t)8 * units) {
                nef_err(err, err_len, "position %d/16 px outside +-8 px", q4[a]);
                goto fail;
            }
            put32(p + 4 + 8 * a, (uint32_t)(int32_t)value);
        }
        if (fseeko(out, (off_t)m.position_tag_offset, SEEK_SET) || fwrite(p, 1, 20, out) != 20) goto io;
    }
    /* 5. wrapped-frame metadata, in place */
    if (wm) {
        if (!m.iso_offset || !m.black_offset || !m.wb_offset) {
            nef_err(err, err_len, "%s: template lacks the ISO, black level or WB field", template_path);
            goto fail;
        }
        uint8_t b[32];
        uint32_t iso = wm->iso > 65535u ? 65535u : wm->iso;
        b[0] = (uint8_t)iso; b[1] = (uint8_t)(iso >> 8);
        if (write_at(out, m.iso_offset, b, 2)) goto io;
        if (m.rei_offset) {
            put32(b, wm->iso);
            if (write_at(out, m.rei_offset, b, 4)) goto io;
        }
        for (int c = 0; c < 4; ++c) { b[2 * c] = (uint8_t)wm->black[c]; b[2 * c + 1] = (uint8_t)(wm->black[c] >> 8); }
        if (write_at(out, m.black_offset, b, 8)) goto io;
        const uint32_t lv[4] = {wm->wb_r_512, wm->wb_b_512, 512u, 512u};   /* R, B, G1, G2 */
        for (int i = 0; i < 4; ++i) { put32(b + 8 * i, lv[i]); put32(b + 8 * i + 4, 512u); }
        if (write_at(out, m.wb_offset, b, 32)) goto io;
        if (m.artist_offset && m.artist_bytes && wm->artist[0]) {
            char a[256];
            size_t n = m.artist_bytes < sizeof a ? m.artist_bytes : sizeof a;
            memset(a, 0, n);
            snprintf(a, n, "%s", wm->artist);
            if (write_at(out, m.artist_offset, a, n)) goto io;
        }
    }
    if (fflush(out)) goto io;
    rc = 0;
    goto done;
io:
    nef_err(err, err_len, "%s: I/O error", out_path);
fail:
    rc = -1;
done:
    if (in) fclose(in);
    if (out && safe_out_close(&so, !rc) && !rc) {
        nef_err(err, err_len, "%s: %s", out_path, strerror(errno));
        rc = -1;
    }
    free(buf);
    return rc;
}

int nef_write_synthetic(const char *template_path, const char *out_path, const uint16_t *raw,
                        int position_valid, int32_t pos_dx_q4, int32_t pos_dy_q4,
                        char *err, size_t err_len)
{
    return nef_write_frame(template_path, out_path, raw, position_valid, pos_dx_q4, pos_dy_q4, 0, err,
                           err_len);
}

int nef_write_wrapped(const char *template_path, const char *out_path, const uint16_t *raw,
                      int32_t pos_dx_q4, int32_t pos_dy_q4, const nef_wrap_meta *wm,
                      char *err, size_t err_len)
{
    if (!wm) { nef_err(err, err_len, "no metadata"); return -1; }
    return nef_write_frame(template_path, out_path, raw, 1, pos_dx_q4, pos_dy_q4, wm, err, err_len);
}

/* ------------------------------------------------------------ DNG metadata */

void nef_fill_dng_meta(const nef_meta *m, uint32_t out_w, uint32_t out_h, const char *software,
                       ps_dng_meta *dng)
{
    /* D65 matrix (XYZ -> camera, /10000) of LibRaw's adobe_coeff table (colordata.cpp), Nikon
     * entry with the model prefix "Z 7", which LibRaw applies to the Z 7 and to the Z 7II
     * ("Z 7_2"); same values as the legacy pixel_merge/dng.h. test_nef_io compares it with
     * LibRaw's cam_xyz for the Z 7II samples. No second illuminant is published there, so
     * only ColorMatrix1 is written. */
    static const int32_t cm[9] = {13705, -6004, -1400, -5464, 13568, 2062, -940, 1706, 7618};
    memset(dng, 0, sizeof(*dng));
    dng->width = out_w;
    dng->height = out_h;
    dng->orientation = m->info.orientation >= 1 && m->info.orientation <= 8 ? m->info.orientation : 1;
    dng->make = "NIKON CORPORATION";
    dng->model = m->model[0] ? m->model : NEF_Z7II_MODEL;
    dng->unique_model = "Nikon Z 7II";
    dng->software = software;
    dng->datetime = m->datetime[0] ? m->datetime : 0;
    dng->subsec = m->subsec[0] ? m->subsec : 0;
    dng->offset_time = m->offset_time[0] ? m->offset_time : 0;
    dng->lens_make = m->lens_make[0] ? m->lens_make : 0;
    dng->lens_model = m->lens_model[0] ? m->lens_model : 0;
    dng->profile_name = "z7ii-pixelshift linear";
    dng->exposure_time = m->exposure_time;
    dng->fnumber = m->fnumber;
    dng->focal_length = m->focal_length;
    dng->iso = (uint16_t)(m->info.iso > 65535 ? 65535 : m->info.iso);
    dng->exposure_program = m->exposure_program;
    dng->exposure_bias = m->exposure_bias.d ? m->exposure_bias : (ps_srational){0, 1};
    for (int i = 0; i < 9; ++i) dng->color_matrix1[i] = (ps_srational){cm[i], 10000};
    dng->has_matrix2 = 0;
    dng->illuminant1 = 21;
    dng->illuminant2 = 0;
    /* AsShotNeutral = 1 / (multiplier relative to green). */
    uint32_t r = m->info.wb_q10[0], g = (m->info.wb_q10[1] + m->info.wb_q10[2] + 1) / 2, b = m->info.wb_q10[3];
    if (!r || !g || !b) r = g = b = 1024;
    dng->as_shot_neutral[0] = (ps_urational){g, r};
    dng->as_shot_neutral[1] = (ps_urational){1, 1};
    dng->as_shot_neutral[2] = (ps_urational){g, b};
    dng->baseline_exposure = (ps_srational){0, 1};
    dng->baseline_noise = (ps_urational){1, 1};
    dng->baseline_sharpness = (ps_urational){1, 1};
    dng->has_noise_profile = 0;
    dng->crop_left = dng->crop_top = dng->crop_width = dng->crop_height = 0;   /* full */
    dng->strip_rows = 0;
    dng->image_description = m->image_description[0] ? m->image_description : 0;
    dng->artist = m->artist[0] ? m->artist : 0;
    dng->copyright = m->copyright[0] ? m->copyright : 0;
    dng->body_serial = m->body_serial[0] ? m->body_serial : 0;
    dng->lens_serial = m->lens_serial[0] ? m->lens_serial : 0;
    dng->has_lens_spec = m->has_lens_spec;
    for (int i = 0; i < 4; ++i) dng->lens_spec[i] = m->lens_spec[i];
    /* ExifIFD FNumber (0x829d), never the MakerNote LensData f-number: the latter is wrong for
     * at least the Viltrox AF 35mm f/1.2 LAB Z (LENS_METADATA.md). */
    const ps_lens_entry *lens = ps_lens_find(dng->lens_model, m->lens_id, m->focal_length, m->fnumber);
    ps_lens_apply_shot(lens, &m->lens_shot, dng);
}
