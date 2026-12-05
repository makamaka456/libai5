/* Copyright (C) 2026 ai5-sdl2 contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "nulib.h"
#include "nulib/little_endian.h"
#include "ai5/cg.h"
#include "ai5/lzss.h"

/*
 * MMO: picture format of the 2008 Windows release of Kakyuusei.
 *
 *   0x00 "MMO "
 *   0x04 u32 0, u32 0
 *   0x0c u32 width, u32 height            (color data)
 *   0x14 u32 0, u32 0
 *   0x1c u32 rect width, u32 rect height  (equal to the above except in the
 *                                          files that have an alpha plane)
 *   0x24 u32 compressed size of the color data (0: no alpha plane)
 *   0x28 LZSS-compressed color data, then (if 0x24 != 0) a second LZSS stream
 *        with an 8-bit alpha plane of rect width x rect height.
 *
 * Color data: BGR24, rows stored bottom to top. Each byte is a difference:
 * the first row accumulates left to right, every other row adds the row
 * above (AI5WIN.exe 0x432bb0). Some pictures store fewer rows than their
 * header says (CALFACE.MMO is 3 rows short): the missing rows stay black.
 */
struct cg *mmo_decode(uint8_t *data, size_t size)
{
	if (size < 0x28 || memcmp(data, "MMO ", 4)) {
		WARNING("Invalid MMO header");
		return NULL;
	}
	unsigned w = le_get32(data, 0x0c);
	unsigned h = le_get32(data, 0x10);
	unsigned rw = le_get32(data, 0x1c);
	unsigned rh = le_get32(data, 0x20);
	uint32_t color_size = le_get32(data, 0x24);
	if (!w || !h || w > 4096 || h > 4096)
		return NULL;
	if (color_size > size - 0x28)
		color_size = 0;
	bool has_alpha = color_size != 0;
	if (!has_alpha) {
		rw = w;
		rh = h;
	}

	size_t px_size;
	uint8_t *px = lzss_decompress(data + 0x28, has_alpha ? color_size : size - 0x28, &px_size);
	if (!px)
		return NULL;
	unsigned rows = px_size / (w * 3);
	if (rows > h)
		rows = h;

	// undo the differences
	for (unsigned x = 3; x < w * 3 && rows; x++)
		px[x] += px[x - 3];
	for (unsigned y = 1; y < rows; y++) {
		uint8_t *row = px + (size_t)y * w * 3;
		for (unsigned x = 0; x < w * 3; x++)
			row[x] += *(row + x - (ptrdiff_t)w * 3);
	}

	struct cg *cg = cg_alloc_direct(has_alpha ? rw : w, has_alpha ? rh : h);
	cg->metrics.has_alpha = has_alpha;
	if (has_alpha)
		cg->metrics.bpp = 32;
	unsigned cw = cg->metrics.w;
	// no alpha plane: opaque; with one: opaque where the plane says so
	for (unsigned y = 0; y < cg->metrics.h; y++) {
		uint8_t *dst = cg->pixels + (size_t)y * cw * 4;
		for (unsigned x = 0; x < cw; x++)
			dst[x * 4 + 3] = 255;
	}
	for (unsigned y = 0; y < rows && y < cg->metrics.h; y++) {
		// stored bottom to top
		uint8_t *src = px + (size_t)y * w * 3;
		uint8_t *dst = cg->pixels + (size_t)(h - 1 - y) * cw * 4;
		if (h - 1 - y >= cg->metrics.h)
			continue;
		for (unsigned x = 0; x < w && x < cw; x++) {
			dst[x * 4 + 0] = src[x * 3 + 2];
			dst[x * 4 + 1] = src[x * 3 + 1];
			dst[x * 4 + 2] = src[x * 3 + 0];
		}
	}
	free(px);

	if (has_alpha) {
		size_t a_size;
		uint8_t *a = lzss_decompress(data + 0x28 + color_size, size - 0x28 - color_size,
				&a_size);
		if (a) {
			// the plane is stored top to bottom as seen in the extracted data;
			// the row order is checked against the picture when it is drawn
			for (unsigned y = 0; y < rh && (size_t)(y + 1) * rw <= a_size; y++) {
				for (unsigned x = 0; x < rw; x++)
					cg->pixels[((size_t)(rh - 1 - y) * rw + x) * 4 + 3] = a[(size_t)y * rw + x];
			}
			free(a);
		}
	}
	return cg;
}
