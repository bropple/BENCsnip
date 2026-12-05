/*
 * BENCsnip GUI - a raylib Font from a TrueType file's embedded bitmaps
 *
 * TerminusTTF carries the hand-drawn Terminus bitmaps for 12, 14, 16, 18, 20,
 * 22, 24, 28 and 32 pixels alongside its outlines. raylib reads only the
 * outlines, and rasterised outlines of a pixel font are not the pixel font:
 * at 12 pixels a slashed 0 and an 8 come out as the same grey block. This
 * reads the bitmaps instead.
 */

#ifndef SN_BITFONT_H
#define SN_BITFONT_H

#include "raylib.h"

/* The strike of exactly `ppem` pixels, for these codepoints. Returns 0 and
 * leaves `out` alone when the file has no such strike, or one in a format not
 * read here - the caller falls back to the outlines. */
int sn_bitfont_load(const unsigned char *ttf, int len, int ppem, const int *codepoints,
                    int count, Font *out);

#endif /* SN_BITFONT_H */
