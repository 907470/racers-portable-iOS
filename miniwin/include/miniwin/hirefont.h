#pragma once

// [library:2d] Optional high-resolution menu fonts. When a TrueType file is present (RACERS_FONT_FILE, or
// StartlingFont.ttf in the game folder), the menus' bitmap fonts are re-rendered from it at load time with a
// fill and an outline, into an atlas several times denser than the logical 480-line frame, so the text stays
// sharp at native display resolutions. Without the file nothing changes.

#include <stdint.h>
#include <vector>

// Brackets the load of one font table. Only fonts loaded inside a scope are replaced, unless
// RACERS_FONT_SCOPE=all is set (then every table is, race HUD included). Scopes may nest.
void MiniwinHiResFont_BeginScope();
void MiniwinHiResFont_EndScope();

// True when a font being loaded now should be replaced (a scope is open, the font file loaded, not disabled).
bool MiniwinHiResFont_Wanted();

// Atlas pixels per logical pixel for this display (2..6, RACERS_FONT_SCALE overrides).
int MiniwinHiResFont_Scale();

// Outline padding in atlas pixels around every glyph cell for this atlas scale. The cell the game lays out is
// width*scale by height*scale; the stored cell carries this many extra pixels on each side so the outline
// can spill over the advance box (the draw call widens its quad to match).
int MiniwinHiResFont_Padding(int p_scale);

// Renders the glyphs for `p_chars` (index 0 is the space) for a font `p_fontHeight` logical pixels tall.
// Fills `p_widths` (logical advance in pixels, one per char). The pixels stay owned by the module under
// `p_owner` until Release.
bool MiniwinHiResFont_Render(
	const void* p_owner,
	const uint16_t* p_chars,
	int p_count,
	int p_fontHeight,
	int p_scale,
	uint16_t* p_widths
);

// Writes glyph `p_char` (padded cell: (width * scale + 2 * padding) by (fontHeight * scale + 2 * padding)) into a
// texture through its channel masks (16 or 32 bits per pixel). `p_destPitch` is in bytes.
void MiniwinHiResFont_CopyGlyph(
	const void* p_owner,
	uint16_t p_char,
	uint8_t* p_dest,
	uint32_t p_destPitch,
	uint32_t p_bitsPerPixel,
	uint32_t p_redMask,
	uint32_t p_grnMask,
	uint32_t p_bluMask,
	uint32_t p_alpMask
);

void MiniwinHiResFont_Release(const void* p_owner);

// A printable-ASCII (32..126) glyph atlas baked from the font for the settings panel: RGBA, white with
// coverage in alpha. Glyph rectangles are in atlas pixels; offsets are relative to the pen on the baseline.
struct MiniwinBakedGlyph {
	int m_x0, m_y0, m_x1, m_y1;
	float m_xoff, m_yoff, m_advance;
};

struct MiniwinBakedFont {
	int m_width = 0;
	int m_height = 0;
	int m_pixelHeight = 0;
	std::vector<uint8_t> m_rgba;
	MiniwinBakedGlyph m_glyphs[95];
};

// False when no font file is available (the settings panel then stays hidden).
bool MiniwinHiResFont_BakeAtlas(int p_pixelHeight, MiniwinBakedFont* p_out);
