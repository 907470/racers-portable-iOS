// [library:2d] See miniwin/hirefont.h.

#include "miniwin/hirefont.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace
{
struct GlyphCell {
	int m_cellW = 0;
	int m_cellH = 0;
	std::vector<uint32_t> m_argb; // 0xAARRGGBB, straight alpha
};

struct Strip {
	std::map<uint16_t, GlyphCell> m_cells;
};

struct State {
	std::mutex m_mutex;
	int m_scopeDepth = 0;
	bool m_scopeAll = false;
	bool m_initialized = false;
	bool m_available = false;
	bool m_disabled = false; // RACERS_FONT=0: no replacement, but the font still serves the settings panel
	std::vector<unsigned char> m_ttf;
	stbtt_fontinfo m_info;
	int m_scale = 0;
	std::map<const void*, Strip> m_strips;
};

State& GetState()
{
	static State state;
	return state;
}

bool ReadFile(const char* p_path, std::vector<unsigned char>& p_out)
{
	size_t size = 0;
	void* data = SDL_LoadFile(p_path, &size);
	if (!data) {
		return false;
	}
	p_out.assign((unsigned char*) data, (unsigned char*) data + size);
	SDL_free(data);
	return size > 0;
}

// Reads the settings and the font file once.
void Initialize(State& p_state)
{
	if (p_state.m_initialized) {
		return;
	}
	p_state.m_initialized = true;

	const char* disable = SDL_getenv("RACERS_FONT");
	p_state.m_disabled = disable && SDL_strcmp(disable, "0") == 0;
	const char* scope = SDL_getenv("RACERS_FONT_SCOPE");
	p_state.m_scopeAll = scope && SDL_strcasecmp(scope, "all") == 0;

	// Search order: RACERS_FONT_FILE, RacersFont.otf in the game folder (the working directory), then next to
	// the executable / in the app bundle.
	std::vector<std::string> candidates;
	if (const char* env = SDL_getenv("RACERS_FONT_FILE")) {
		if (*env) {
			candidates.push_back(env);
		}
	}
	candidates.push_back("RacersFont.otf");
	if (const char* base = SDL_GetBasePath()) {
		candidates.push_back(std::string(base) + "RacersFont.otf");
	}

	const char* path = nullptr;
	for (const std::string& candidate : candidates) {
		if (ReadFile(candidate.c_str(), p_state.m_ttf)) {
			path = candidate.c_str();
			break;
		}
	}
	if (!path) {
		// Absent is the normal case: stay silent unless a file was asked for.
		if (SDL_getenv("RACERS_FONT_FILE")) {
			SDL_Log("Hi-res font: cannot read '%s'", SDL_getenv("RACERS_FONT_FILE"));
		}
		return;
	}
	int offset = stbtt_GetFontOffsetForIndex(p_state.m_ttf.data(), 0);
	if (offset < 0 || !stbtt_InitFont(&p_state.m_info, p_state.m_ttf.data(), offset)) {
		SDL_Log("Hi-res font: '%s' is not a usable TrueType font", path);
		return;
	}
	SDL_Log("Hi-res font: using '%s'", path);
	p_state.m_available = true;
}

int ComputeScale()
{
	const char* env = SDL_getenv("RACERS_FONT_SCALE");
	if (env && *env) {
		return std::clamp(SDL_atoi(env), 1, 8);
	}
	// The menus are shown 480 logical lines high; pick the atlas density that covers the display.
	int scale = 3;
	SDL_DisplayID display = SDL_GetPrimaryDisplay();
	const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr;
	if (mode && mode->h > 0 && mode->w > 0) {
		float perLine = std::min(mode->h / 480.0f, mode->w / 640.0f);
		scale = (int) std::ceil(perLine - 0.01f);
	}
	return std::clamp(scale, 2, 6);
}

uint32_t Pack(
	uint32_t p_a,
	uint32_t p_r,
	uint32_t p_g,
	uint32_t p_b,
	uint32_t p_alp,
	uint32_t p_red,
	uint32_t p_grn,
	uint32_t p_blu
)
{
	auto place = [](uint32_t p_value8, uint32_t p_mask) -> uint32_t {
		if (!p_mask) {
			return 0;
		}
		int shift = 0;
		uint32_t m = p_mask;
		while (!(m & 1)) {
			m >>= 1;
			shift++;
		}
		int bits = 0;
		while (m & 1) {
			m >>= 1;
			bits++;
		}
		uint32_t value = bits >= 8 ? p_value8 << (bits - 8) : p_value8 >> (8 - bits);
		return (value << shift) & p_mask;
	};
	return place(p_a, p_alp) | place(p_r, p_red) | place(p_g, p_grn) | place(p_b, p_blu);
}

// Squared-distance transform of one line (Felzenszwalb and Huttenlocher).
void DistanceLine(const float* p_in, int p_n, float* p_out, int* p_v, float* p_z)
{
	const float inf = 1e20f;
	int k = 0;
	p_v[0] = 0;
	p_z[0] = -inf;
	p_z[1] = inf;
	for (int q = 1; q < p_n; q++) {
		float s;
		for (;;) {
			const int v = p_v[k];
			s = ((p_in[q] + (float) q * q) - (p_in[v] + (float) v * v)) / (2.0f * q - 2.0f * v);
			if (s <= p_z[k] && k > 0) {
				k--;
			}
			else {
				break;
			}
		}
		k++;
		p_v[k] = q;
		p_z[k] = s;
		p_z[k + 1] = inf;
	}
	k = 0;
	for (int q = 0; q < p_n; q++) {
		while (p_z[k + 1] < q) {
			k++;
		}
		const float d = (float) (q - p_v[k]);
		p_out[q] = d * d + p_in[p_v[k]];
	}
}

// Distance in pixels from every pixel to the nearest "ink" pixel (0 inside the ink).
void DistanceToInk(const std::vector<unsigned char>& p_ink, int p_w, int p_h, std::vector<float>& p_dist)
{
	const float inf = 1e20f;
	const int n = std::max(p_w, p_h);
	std::vector<float> line(n), result(n), z(n + 1);
	std::vector<int> v(n);
	p_dist.assign((size_t) p_w * p_h, 0.0f);
	for (int i = 0; i < p_w * p_h; i++) {
		p_dist[i] = p_ink[i] ? 0.0f : inf;
	}
	for (int x = 0; x < p_w; x++) {
		for (int y = 0; y < p_h; y++) {
			line[y] = p_dist[(size_t) y * p_w + x];
		}
		DistanceLine(line.data(), p_h, result.data(), v.data(), z.data());
		for (int y = 0; y < p_h; y++) {
			p_dist[(size_t) y * p_w + x] = result[y];
		}
	}
	for (int y = 0; y < p_h; y++) {
		for (int x = 0; x < p_w; x++) {
			line[x] = p_dist[(size_t) y * p_w + x];
		}
		DistanceLine(line.data(), p_w, result.data(), v.data(), z.data());
		for (int x = 0; x < p_w; x++) {
			p_dist[(size_t) y * p_w + x] = std::sqrt(result[x]);
		}
	}
}
} // namespace

int MiniwinHiResFont_Padding(int p_scale)
{
	return std::max(2, (int) std::lround(p_scale * 1.4f));
}

void MiniwinHiResFont_BeginScope()
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	state.m_scopeDepth++;
}

void MiniwinHiResFont_EndScope()
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	if (state.m_scopeDepth > 0) {
		state.m_scopeDepth--;
	}
}

bool MiniwinHiResFont_Wanted()
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	Initialize(state);
	return state.m_available && !state.m_disabled && (state.m_scopeDepth > 0 || state.m_scopeAll);
}

int MiniwinHiResFont_Scale()
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	if (!state.m_scale) {
		state.m_scale = ComputeScale();
	}
	return state.m_scale;
}

bool MiniwinHiResFont_Render(
	const void* p_owner,
	const uint16_t* p_chars,
	int p_count,
	int p_fontHeight,
	int p_scale,
	uint16_t* p_widths
)
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	Initialize(state);
	if (!state.m_available || p_count < 1 || p_fontHeight < 4 || p_scale < 1) {
		return false;
	}

	const stbtt_fontinfo* info = &state.m_info;
	const int innerH = p_fontHeight * p_scale;
	const int radius = MiniwinHiResFont_Padding(p_scale);

	// Glyph size relative to the line box (RACERS_FONT_SIZE, 1 = ascent plus descent fill the line).
	float sizeFactor = 1.0f;
	if (const char* env = SDL_getenv("RACERS_FONT_SIZE")) {
		sizeFactor = std::clamp((float) SDL_atof(env), 0.5f, 1.6f);
	}
	const float scale = stbtt_ScaleForPixelHeight(info, innerH * sizeFactor);

	int ascent, descent, lineGap;
	stbtt_GetFontVMetrics(info, &ascent, &descent, &lineGap);
	// Baseline inside the padded cell, centring the glyph box on the line box.
	const float baseline = radius + (innerH - (ascent - descent) * scale) * 0.5f + ascent * scale;

	Strip strip;
	for (int i = 0; i < p_count; i++) {
		const uint16_t ch = p_chars[i];
		int glyph = stbtt_FindGlyphIndex(info, ch);
		if (!glyph && ch != ' ') {
			glyph = stbtt_FindGlyphIndex(info, '?');
		}

		int advance, lsb;
		stbtt_GetGlyphHMetrics(info, glyph, &advance, &lsb);
		const float advancePx = advance * scale;
		const bool blank = (i == 0) || ch == ' ' || !glyph || stbtt_IsGlyphEmpty(info, glyph);

		const int logicalW = std::max(1, (int) std::ceil(advancePx / p_scale));
		p_widths[i] = (uint16_t) logicalW;

		GlyphCell cell;
		cell.m_cellW = logicalW * p_scale + 2 * radius;
		cell.m_cellH = innerH + 2 * radius;
		cell.m_argb.assign((size_t) cell.m_cellW * cell.m_cellH, 0);

		if (!blank) {
			// Anti-aliased coverage from the font's own rasteriser (robust to overlapping contours), then a
			// distance transform of the ink for the outline.
			int bx0, by0, bx1, by1;
			stbtt_GetGlyphBitmapBox(info, glyph, scale, scale, &bx0, &by0, &bx1, &by1);
			const int margin = radius + 2;
			const int w = bx1 - bx0 + 2 * margin;
			const int h = by1 - by0 + 2 * margin;
			if (w > 0 && h > 0 && bx1 > bx0 && by1 > by0) {
				std::vector<unsigned char> coverage((size_t) w * h, 0);
				stbtt_MakeGlyphBitmap(
					info,
					coverage.data() + (size_t) margin * w + margin,
					bx1 - bx0,
					by1 - by0,
					w,
					scale,
					scale,
					glyph
				);
				std::vector<unsigned char> ink((size_t) w * h, 0);
				for (size_t k = 0; k < ink.size(); k++) {
					ink[k] = coverage[k] >= 128 ? 1 : 0;
				}
				std::vector<float> distance;
				DistanceToInk(ink, w, h, distance);

				const float originX = radius + (logicalW * p_scale - advancePx) * 0.5f;
				const int left = (int) std::lround(originX) + bx0 - margin;
				const int top = (int) std::lround(baseline) + by0 - margin;
				for (int y = 0; y < h; y++) {
					const int dy = top + y;
					if (dy < 0 || dy >= cell.m_cellH) {
						continue;
					}
					for (int x = 0; x < w; x++) {
						const int dx = left + x;
						if (dx < 0 || dx >= cell.m_cellW) {
							continue;
						}
						const size_t at = (size_t) y * w + x;
						const float fill = coverage[at] / 255.0f;
						// Full outline strength within `radius` pixels of the ink, one pixel of falloff.
						const float outline = ink[at] ? 1.0f : std::clamp(radius + 1.0f - distance[at], 0.0f, 1.0f);
						// White fill over a black outline, straight alpha.
						const float a = fill + outline * (1.0f - fill);
						if (a <= 0.0f) {
							continue;
						}
						const uint32_t a8 = (uint32_t) std::lround(a * 255.0f);
						const uint32_t c8 = (uint32_t) std::lround(fill / a * 255.0f);
						cell.m_argb[(size_t) dy * cell.m_cellW + dx] = (a8 << 24) | (c8 << 16) | (c8 << 8) | c8;
					}
				}
			}
		}
		strip.m_cells[ch] = std::move(cell);
	}

	state.m_strips[p_owner] = std::move(strip);
	return true;
}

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
)
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	auto strip = state.m_strips.find(p_owner);
	if (strip == state.m_strips.end()) {
		return;
	}
	auto cell = strip->second.m_cells.find(p_char);
	if (cell == strip->second.m_cells.end()) {
		return;
	}

	const GlyphCell& source = cell->second;
	for (int y = 0; y < source.m_cellH; y++) {
		uint8_t* row = p_dest + (size_t) y * p_destPitch;
		for (int x = 0; x < source.m_cellW; x++) {
			const uint32_t argb = source.m_argb[(size_t) y * source.m_cellW + x];
			const uint32_t packed = Pack(
				(argb >> 24) & 0xff,
				(argb >> 16) & 0xff,
				(argb >> 8) & 0xff,
				argb & 0xff,
				p_alpMask,
				p_redMask,
				p_grnMask,
				p_bluMask
			);
			if (p_bitsPerPixel == 32) {
				((uint32_t*) row)[x] = packed;
			}
			else {
				((uint16_t*) row)[x] = (uint16_t) packed;
			}
		}
	}
}

void MiniwinHiResFont_Release(const void* p_owner)
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	state.m_strips.erase(p_owner);
}

// [library:2d] Bakes printable ASCII at `p_pixelHeight` into a coverage atlas (white, alpha = coverage) for the
// settings panel.
bool MiniwinHiResFont_BakeAtlas(int p_pixelHeight, MiniwinBakedFont* p_out)
{
	State& state = GetState();
	std::lock_guard<std::mutex> lock(state.m_mutex);
	Initialize(state);
	if (!state.m_available || !p_out || p_pixelHeight < 8) {
		return false;
	}
	const int size = 1024;
	std::vector<unsigned char> coverage((size_t) size * size);
	stbtt_bakedchar baked[95];
	int result = stbtt_BakeFontBitmap(
		state.m_ttf.data(),
		stbtt_GetFontOffsetForIndex(state.m_ttf.data(), 0),
		(float) p_pixelHeight,
		coverage.data(),
		size,
		size,
		32,
		95,
		baked
	);
	if (result <= 0) {
		return false;
	}
	p_out->m_width = size;
	p_out->m_height = size;
	p_out->m_pixelHeight = p_pixelHeight;
	p_out->m_rgba.resize((size_t) size * size * 4);
	for (size_t i = 0; i < coverage.size(); i++) {
		p_out->m_rgba[i * 4 + 0] = 255;
		p_out->m_rgba[i * 4 + 1] = 255;
		p_out->m_rgba[i * 4 + 2] = 255;
		p_out->m_rgba[i * 4 + 3] = coverage[i];
	}
	for (int i = 0; i < 95; i++) {
		MiniwinBakedGlyph& glyph = p_out->m_glyphs[i];
		glyph.m_x0 = baked[i].x0;
		glyph.m_y0 = baked[i].y0;
		glyph.m_x1 = baked[i].x1;
		glyph.m_y1 = baked[i].y1;
		glyph.m_xoff = baked[i].xoff;
		glyph.m_yoff = baked[i].yoff;
		glyph.m_advance = baked[i].xadvance;
	}
	return true;
}
