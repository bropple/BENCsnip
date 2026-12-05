/*
 * BENCsnip GUI - a raylib Font from a TrueType file's embedded bitmaps
 *
 * The two tables are EBLC, which says where each strike's glyphs are, and
 * EBDT, which holds them. Only what TerminusTTF uses is read: index formats 1
 * and 2, image formats 2 and 5, one bit per pixel. That is FontForge's usual
 * output, and anything else is refused rather than half-drawn, so the caller
 * can fall back to the outlines.
 *
 * Codepoints are turned into glyph numbers by stb_truetype, which the core
 * already links for captions.
 */

#include "sn_bitfont.h"

#include "../../vendor/stb/stb_truetype.h"

#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

struct Reader {
    const unsigned char *d;
    long n;

    bool ok(long at, long len) const { return at >= 0 && len >= 0 && at + len <= n; }
    unsigned u8(long at) const { return d[at]; }
    int s8(long at) const { return (signed char)d[at]; }
    unsigned u16(long at) const { return (unsigned)d[at] << 8 | d[at + 1]; }
    unsigned long u32(long at) const
    {
        return (unsigned long)d[at] << 24 | (unsigned long)d[at + 1] << 16 |
               (unsigned long)d[at + 2] << 8 | d[at + 3];
    }
};

/* Where a table starts, or -1. */
long find_table(const Reader &r, const char *tag, long *len)
{
    if (!r.ok(0, 12)) return -1;
    const unsigned count = r.u16(4);
    for (unsigned i = 0; i < count; i++) {
        const long rec = 12 + 16 * (long)i;
        if (!r.ok(rec, 16)) return -1;
        if (memcmp(r.d + rec, tag, 4) == 0) {
            const long off = (long)r.u32(rec + 8);
            *len = (long)r.u32(rec + 12);
            return r.ok(off, *len) ? off : -1;
        }
    }
    return -1;
}

struct Metrics {
    int height, width, bearingX, bearingY, advance;
};

/* One glyph: its metrics and where its bits start in EBDT. */
struct Located {
    Metrics m;
    long bits;
};

/* A strike's glyph, or false if this strike does not have it. */
bool locate(const Reader &r, long eblc, long arr, unsigned subtables, long ebdt,
            unsigned glyph, Located *out)
{
    for (unsigned i = 0; i < subtables; i++) {
        const long e = arr + 8 * (long)i;
        if (!r.ok(e, 8)) return false;
        const unsigned first = r.u16(e), last = r.u16(e + 2);
        if (glyph < first || glyph > last) continue;

        const long h = arr + (long)r.u32(e + 4);
        if (!r.ok(h, 8)) return false;
        const unsigned indexFmt = r.u16(h), imageFmt = r.u16(h + 2);
        const long image = ebdt + (long)r.u32(h + 4);
        const unsigned k = glyph - first;

        if (indexFmt == 1 && imageFmt == 2) {
            /* Variable-length glyphs, each with its own small metrics. */
            const long o = h + 8 + 4 * (long)k;
            if (!r.ok(o, 8)) return false;
            const long at = image + (long)r.u32(o), end = image + (long)r.u32(o + 4);
            if (end - at < 5 || !r.ok(at, end - at)) return false;  /* no glyph */
            out->m = {(int)r.u8(at), (int)r.u8(at + 1), r.s8(at + 2), r.s8(at + 3),
                      (int)r.u8(at + 4)};
            out->bits = at + 5;
            return true;
        }
        if (indexFmt == 2 && imageFmt == 5) {
            /* Same size and metrics for every glyph in the range, given once. */
            if (!r.ok(h + 8, 12)) return false;
            const long size = (long)r.u32(h + 8);
            const long m = h + 12;
            out->m = {(int)r.u8(m), (int)r.u8(m + 1), r.s8(m + 2), r.s8(m + 3),
                      (int)r.u8(m + 4)};
            out->bits = image + size * (long)k;
            return r.ok(out->bits, size);
        }
        return false;  /* a format this does not read */
    }
    (void)eblc;
    return false;
}

} /* namespace */

int sn_bitfont_load(const unsigned char *ttf, int len, int ppem, const int *codepoints,
                    int count, Font *out)
{
    const Reader r{ttf, len};
    long eblcLen = 0, ebdtLen = 0;
    const long eblc = find_table(r, "EBLC", &eblcLen);
    const long ebdt = find_table(r, "EBDT", &ebdtLen);
    if (eblc < 0 || ebdt < 0 || !r.ok(eblc, 8)) return 0;

    /* The strike: one bit deep, exactly this size. */
    const unsigned long strikes = r.u32(eblc + 4);
    long size = -1;
    for (unsigned long i = 0; i < strikes; i++) {
        const long s = eblc + 8 + 48 * (long)i;
        if (!r.ok(s, 48)) return 0;
        if ((int)r.u8(s + 45) == ppem && r.u8(s + 46) == 1) { size = s; break; }
    }
    if (size < 0) return 0;

    const long arr = eblc + (long)r.u32(size);
    const unsigned subtables = (unsigned)r.u32(size + 8);
    const int ascender = r.s8(size + 16);

    stbtt_fontinfo info;
    if (!stbtt_InitFont(&info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0))) return 0;

    GlyphInfo *glyphs = (GlyphInfo *)RL_CALLOC(count, sizeof(GlyphInfo));
    int have = 0;
    for (int i = 0; i < count; i++) {
        GlyphInfo &g = glyphs[i];
        g.value = codepoints[i];

        Located at{};
        const int index = stbtt_FindGlyphIndex(&info, codepoints[i]);
        const bool found = index > 0 && locate(r, eblc, arr, subtables, ebdt,
                                                (unsigned)index, &at);

        /* A glyph this strike lacks is an empty one rather than a failure:
         * raylib draws its own fallback for a codepoint with no picture, and a
         * space has no picture anyway. */
        const int w = found ? at.m.width : 0, h = found ? at.m.height : 0;
        g.offsetX = found ? at.m.bearingX : 0;
        g.offsetY = found ? ascender - at.m.bearingY : 0;
        g.advanceX = found ? at.m.advance : ppem / 2;

        /* Grayscale, one byte a pixel, which is what raylib's atlas packer
         * reads. The bits are packed row after row with no padding between
         * rows, high bit first. */
        g.image.width = w > 0 ? w : 1;
        g.image.height = h > 0 ? h : 1;
        g.image.mipmaps = 1;
        g.image.format = PIXELFORMAT_UNCOMPRESSED_GRAYSCALE;
        unsigned char *px = (unsigned char *)RL_CALLOC(g.image.width * g.image.height, 1);
        g.image.data = px;
        if (found && w > 0 && h > 0) {
            const long bytes = ((long)w * h + 7) / 8;
            if (!r.ok(at.bits, bytes)) continue;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const long bit = (long)y * w + x;
                    if (r.u8(at.bits + bit / 8) & (0x80 >> (bit % 8))) px[y * w + x] = 255;
                }
            have++;
        }
    }

    /* Nothing found is a strike that only claimed to be there. */
    if (have == 0) {
        UnloadFontData(glyphs, count);
        return 0;
    }

    Font f{};
    f.baseSize = ppem;
    f.glyphCount = count;
    f.glyphPadding = 0;
    f.glyphs = glyphs;
    Image atlas = GenImageFontAtlas(glyphs, &f.recs, count, ppem, 2, 0);
    f.texture = LoadTextureFromImage(atlas);
    UnloadImage(atlas);
    if (f.texture.id == 0) {
        UnloadFontData(glyphs, count);
        RL_FREE(f.recs);
        return 0;
    }
    *out = f;
    return 1;
}
