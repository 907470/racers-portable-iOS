// [library:input] In-app settings panel (see internal/settings.h). Everything is vertex-colour geometry plus one
// glyph atlas baked from the hi-res font; it is drawn through the backend's overlay path in drawable pixels.

#include "settings.h"

#include "miniwin/hirefont.h"
#include "renderbackend.h"

#include <SDL3/SDL.h>
#include <mutex>
#include <string>
#include <vector>

namespace
{
struct Option {
	const char* m_key;
	const char* m_label;
	int m_count;
	const char* m_shown[5];
	const char* m_env[5];
	int m_default;
	bool m_restart; // takes effect after the next launch
};

const Option c_options[] = {
	{"RACERS_MSAA", "Anti-aliasing", 3, {"Off", "2x", "4x"}, {"0", "2", "4"}, 2, true},
	{"RACERS_TEX_FILTER", "Texture filtering", 3, {"Original", "Smooth", "Smooth + sharp"}, {"0", "1", "2"}, 0, false},
	{"RACERS_FONT", "Menu font", 2, {"Hi-res", "Original"}, {"1", "0"}, 0, true},
	{"RACERS_TOUCH_SCALE",
	 "Button size",
	 4,
	 {"Small", "Normal", "Large", "Largest"},
	 {"0.8", "1.0", "1.2", "1.4"},
	 1,
	 false},
	{"RACERS_TOUCH_OPACITY", "Button opacity", 4, {"40%", "60%", "80%", "100%"}, {"0.4", "0.6", "0.8", "1.0"}, 3, false
	},
	{"RACERS_TOUCH_LEFT", "Left-handed", 2, {"Off", "On"}, {"0", "1"}, 0, false},
	{"RACERS_TILT", "Tilt steering", 2, {"Off", "On"}, {"0", "1"}, 0, false},
	{"RACERS_TILT_SENS",
	 "Tilt sensitivity",
	 5,
	 {"0.5", "0.75", "1.0", "1.5", "2.0"},
	 {"0.5", "0.75", "1.0", "1.5", "2.0"},
	 2,
	 false},
	{"RACERS_TILT_INVERT", "Invert tilt", 2, {"Off", "On"}, {"0", "1"}, 0, false},
	{"RACERS_TOUCH_AUTOHIDE", "Hide with gamepad", 2, {"Off", "On"}, {"0", "1"}, 1, false},
};
const int c_optionCount = (int) SDL_arraysize(c_options);

std::mutex g_mutex;
bool g_open = false;
bool g_gearVisible = false;
bool g_fontTried = false;
bool g_fontReady = false;
MiniwinBakedFont g_font;
Uint32 g_fontTexture = 0;
MiniwinRenderBackend* g_fontBackend = nullptr;

// Layout of the last drawn frame, shared with hit testing (drawable pixels).
struct Layout {
	float m_gearX = 0, m_gearY = 0, m_gearR = 0;
	float m_panelX0 = 0, m_panelY0 = 0, m_panelX1 = 0, m_panelY1 = 0;
	float m_rowY0 = 0, m_rowH = 0;
	float m_closeX0 = 0, m_closeY0 = 0, m_closeX1 = 0, m_closeY1 = 0;
	float m_textPx = 0;
};
Layout g_layout;

D3DTLVERTEX g_shapeVertices[6144];
Uint16 g_shapeIndices[18432];
Uint32 g_shapeVertexCount, g_shapeIndexCount;
D3DTLVERTEX g_textVertices[4096];
Uint16 g_textIndices[6144];
Uint32 g_textVertexCount, g_textIndexCount;

Uint32 Argb(float p_a, Uint32 p_rgb)
{
	p_a = p_a < 0.0f ? 0.0f : (p_a > 1.0f ? 1.0f : p_a);
	return ((Uint32) (p_a * 255.0f + 0.5f) << 24) | (p_rgb & 0xFFFFFF);
}

void SetVertex(D3DTLVERTEX& p_v, float p_x, float p_y, Uint32 p_color, float p_u, float p_t)
{
	p_v.sx = p_x;
	p_v.sy = p_y;
	p_v.sz = 0.0f;
	p_v.rhw = 1.0f;
	p_v.color = p_color;
	p_v.specular = 0;
	p_v.tu = p_u;
	p_v.tv = p_t;
}

void ShapeQuad(float p_x0, float p_y0, float p_x1, float p_y1, Uint32 p_color)
{
	if (g_shapeVertexCount + 4 > SDL_arraysize(g_shapeVertices) ||
		g_shapeIndexCount + 6 > SDL_arraysize(g_shapeIndices)) {
		return;
	}
	Uint16 base = (Uint16) g_shapeVertexCount;
	SetVertex(g_shapeVertices[g_shapeVertexCount++], p_x0, p_y0, p_color, 0, 0);
	SetVertex(g_shapeVertices[g_shapeVertexCount++], p_x1, p_y0, p_color, 0, 0);
	SetVertex(g_shapeVertices[g_shapeVertexCount++], p_x1, p_y1, p_color, 0, 0);
	SetVertex(g_shapeVertices[g_shapeVertexCount++], p_x0, p_y1, p_color, 0, 0);
	static const Uint16 order[6] = {0, 1, 2, 0, 2, 3};
	for (Uint16 index : order) {
		g_shapeIndices[g_shapeIndexCount++] = (Uint16) (base + index);
	}
}

// Circular sector (a fan) from angle p_a0 to p_a1 (radians).
void ShapeFan(float p_cx, float p_cy, float p_r, float p_a0, float p_a1, int p_segments, Uint32 p_color)
{
	if (g_shapeVertexCount + (Uint32) p_segments + 2 > SDL_arraysize(g_shapeVertices) ||
		g_shapeIndexCount + (Uint32) p_segments * 3 > SDL_arraysize(g_shapeIndices)) {
		return;
	}
	Uint16 base = (Uint16) g_shapeVertexCount;
	SetVertex(g_shapeVertices[g_shapeVertexCount++], p_cx, p_cy, p_color, 0, 0);
	for (int i = 0; i <= p_segments; i++) {
		float angle = p_a0 + (p_a1 - p_a0) * (float) i / (float) p_segments;
		SetVertex(
			g_shapeVertices[g_shapeVertexCount++],
			p_cx + SDL_cosf(angle) * p_r,
			p_cy + SDL_sinf(angle) * p_r,
			p_color,
			0,
			0
		);
	}
	for (int i = 0; i < p_segments; i++) {
		g_shapeIndices[g_shapeIndexCount++] = base;
		g_shapeIndices[g_shapeIndexCount++] = (Uint16) (base + 1 + i);
		g_shapeIndices[g_shapeIndexCount++] = (Uint16) (base + 2 + i);
	}
}

// Ring between two radii.
void ShapeRing(float p_cx, float p_cy, float p_r0, float p_r1, int p_segments, Uint32 p_color)
{
	if (g_shapeVertexCount + (Uint32) p_segments * 2 + 2 > SDL_arraysize(g_shapeVertices) ||
		g_shapeIndexCount + (Uint32) p_segments * 6 > SDL_arraysize(g_shapeIndices)) {
		return;
	}
	Uint16 base = (Uint16) g_shapeVertexCount;
	for (int i = 0; i <= p_segments; i++) {
		float angle = 2.0f * SDL_PI_F * (float) i / (float) p_segments;
		float c = SDL_cosf(angle), s = SDL_sinf(angle);
		SetVertex(g_shapeVertices[g_shapeVertexCount++], p_cx + c * p_r0, p_cy + s * p_r0, p_color, 0, 0);
		SetVertex(g_shapeVertices[g_shapeVertexCount++], p_cx + c * p_r1, p_cy + s * p_r1, p_color, 0, 0);
	}
	for (int i = 0; i < p_segments; i++) {
		Uint16 a = (Uint16) (base + i * 2);
		const Uint16 order[6] = {a, (Uint16) (a + 1), (Uint16) (a + 3), a, (Uint16) (a + 3), (Uint16) (a + 2)};
		for (Uint16 index : order) {
			g_shapeIndices[g_shapeIndexCount++] = index;
		}
	}
}

void ShapeRoundRect(float p_x0, float p_y0, float p_x1, float p_y1, float p_r, Uint32 p_color)
{
	const int seg = 8;
	const float pi = SDL_PI_F;
	ShapeQuad(p_x0 + p_r, p_y0, p_x1 - p_r, p_y1, p_color);
	ShapeQuad(p_x0, p_y0 + p_r, p_x0 + p_r, p_y1 - p_r, p_color);
	ShapeQuad(p_x1 - p_r, p_y0 + p_r, p_x1, p_y1 - p_r, p_color);
	ShapeFan(p_x0 + p_r, p_y0 + p_r, p_r, pi, 1.5f * pi, seg, p_color);
	ShapeFan(p_x1 - p_r, p_y0 + p_r, p_r, 1.5f * pi, 2.0f * pi, seg, p_color);
	ShapeFan(p_x1 - p_r, p_y1 - p_r, p_r, 0.0f, 0.5f * pi, seg, p_color);
	ShapeFan(p_x0 + p_r, p_y1 - p_r, p_r, 0.5f * pi, pi, seg, p_color);
}

// --- Text ---

float TextWidth(const std::string& p_text, float p_px)
{
	float scale = p_px / (float) g_font.m_pixelHeight;
	float width = 0.0f;
	for (char c : p_text) {
		if (c >= 32 && c <= 126) {
			width += g_font.m_glyphs[c - 32].m_advance * scale;
		}
	}
	return width;
}

// Draws with the baseline centred on p_cy so a line looks vertically centred in its row.
void Text(const std::string& p_text, float p_x, float p_cy, float p_px, Uint32 p_color)
{
	float scale = p_px / (float) g_font.m_pixelHeight;
	float baseline = p_cy + p_px * 0.35f;
	float pen = p_x;
	float inv = 1.0f / (float) g_font.m_width;
	for (char c : p_text) {
		if (c < 32 || c > 126) {
			continue;
		}
		const MiniwinBakedGlyph& glyph = g_font.m_glyphs[c - 32];
		float x0 = pen + glyph.m_xoff * scale;
		float y0 = baseline + glyph.m_yoff * scale;
		float x1 = x0 + (float) (glyph.m_x1 - glyph.m_x0) * scale;
		float y1 = y0 + (float) (glyph.m_y1 - glyph.m_y0) * scale;
		pen += glyph.m_advance * scale;
		if (glyph.m_x1 <= glyph.m_x0 || g_textVertexCount + 4 > SDL_arraysize(g_textVertices) ||
			g_textIndexCount + 6 > SDL_arraysize(g_textIndices)) {
			continue;
		}
		float u0 = (float) glyph.m_x0 * inv, u1 = (float) glyph.m_x1 * inv;
		float v0 = (float) glyph.m_y0 * inv, v1 = (float) glyph.m_y1 * inv;
		Uint16 base = (Uint16) g_textVertexCount;
		SetVertex(g_textVertices[g_textVertexCount++], x0, y0, p_color, u0, v0);
		SetVertex(g_textVertices[g_textVertexCount++], x1, y0, p_color, u1, v0);
		SetVertex(g_textVertices[g_textVertexCount++], x1, y1, p_color, u1, v1);
		SetVertex(g_textVertices[g_textVertexCount++], x0, y1, p_color, u0, v1);
		static const Uint16 order[6] = {0, 1, 2, 0, 2, 3};
		for (Uint16 index : order) {
			g_textIndices[g_textIndexCount++] = (Uint16) (base + index);
		}
	}
}

// --- Values and persistence ---

int CurrentIndex(const Option& p_option)
{
	const char* env = SDL_getenv(p_option.m_key);
	if (!env || !env[0]) {
		return p_option.m_default;
	}
	double value = SDL_atof(env);
	for (int i = 0; i < p_option.m_count; i++) {
		double candidate = SDL_atof(p_option.m_env[i]);
		if (SDL_fabs(candidate - value) < 0.001) {
			return i;
		}
	}
	return p_option.m_default;
}

// Rewrites (or adds) KEY=VALUE in env.txt in the working directory, keeping every other line.
void PersistValue(const char* p_key, const char* p_value)
{
	std::string content;
	size_t size = 0;
	if (void* data = SDL_LoadFile("env.txt", &size)) {
		content.assign((const char*) data, size);
		SDL_free(data);
	}
	std::string output;
	bool replaced = false;
	size_t pos = 0;
	size_t keyLength = SDL_strlen(p_key);
	while (pos < content.size()) {
		size_t end = content.find('\n', pos);
		std::string line = content.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
		pos = end == std::string::npos ? content.size() : end + 1;
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		size_t start = line.find_first_not_of(" \t");
		if (start != std::string::npos && line.compare(start, keyLength, p_key) == 0 &&
			line.find_first_not_of(" \t", start + keyLength) != std::string::npos &&
			line[line.find_first_not_of(" \t", start + keyLength)] == '=') {
			if (!replaced) {
				output += std::string(p_key) + "=" + p_value + "\n";
				replaced = true;
			}
			continue;
		}
		output += line + "\n";
	}
	if (!replaced) {
		output += std::string(p_key) + "=" + p_value + "\n";
	}
	if (!SDL_SaveFile("env.txt", output.data(), output.size())) {
		SDL_Log("Settings: cannot write env.txt: %s", SDL_GetError());
	}
}

void Cycle(int p_index)
{
	const Option& option = c_options[p_index];
	int next = (CurrentIndex(option) + 1) % option.m_count;
	const char* value = option.m_env[next];
	SDL_setenv_unsafe(option.m_key, value, 1);
	PersistValue(option.m_key, value);
	if (SDL_strcmp(option.m_key, "RACERS_TEX_FILTER") == 0) {
		if (g_fontBackend) {
			g_fontBackend->SetTextureFilterMode(next);
		}
	}
	else if (!option.m_restart) {
		MiniwinTouch_ReloadSettings();
	}
}

bool EnsureFont(MiniwinRenderBackend* p_backend)
{
	if (g_fontTried) {
		return g_fontReady && g_fontBackend == p_backend;
	}
	g_fontTried = true;
	if (!p_backend->SupportsOverlayText() || !MiniwinHiResFont_BakeAtlas(64, &g_font)) {
		return false;
	}
	g_fontTexture = p_backend->CreateTexture(g_font.m_width, g_font.m_height, g_font.m_rgba.data(), false);
	g_fontBackend = p_backend;
	g_fontReady = g_fontTexture != 0;
	g_font.m_rgba.clear();
	g_font.m_rgba.shrink_to_fit();
	return g_fontReady;
}

std::string Label(const Option& p_option)
{
	return std::string(p_option.m_label) + (p_option.m_restart ? " *" : "");
}
} // namespace

void MiniwinSettings_Emit(MiniwinRenderBackend* p_backend)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_gearVisible = false;
	if (!p_backend || p_backend->m_drawableW <= 0 || p_backend->m_drawableH <= 0) {
		return;
	}
	bool menu = MiniwinTouch_MenuActive();
	if (!menu) {
		g_open = false;
		return;
	}
	if (!EnsureFont(p_backend)) {
		return;
	}

	const float w = (float) p_backend->m_drawableW;
	const float h = (float) p_backend->m_drawableH;
	const float unit = SDL_min(w, h);
	g_shapeVertexCount = g_shapeIndexCount = 0;
	g_textVertexCount = g_textIndexCount = 0;

	// Gear: in the right-hand black bar when the bars are wide enough, otherwise the screen corner.
	Layout& layout = g_layout;
	layout.m_gearR = unit * 0.052f;
	float margin = unit * 0.03f;
	float rightBar = w - (float) (p_backend->m_vpX + p_backend->m_vpW);
	layout.m_gearX = rightBar >= layout.m_gearR * 2.6f ? w - rightBar * 0.5f : w - margin - layout.m_gearR;
	layout.m_gearY = margin + layout.m_gearR;
	g_gearVisible = true;

	const float gx = layout.m_gearX, gy = layout.m_gearY, gr = layout.m_gearR;
	ShapeFan(gx, gy, gr, 0.0f, 2.0f * SDL_PI_F, 32, Argb(0.45f, 0x101828));
	ShapeRing(gx, gy, gr * 0.94f, gr, 32, Argb(0.55f, 0xFFFFFF));
	// Gear glyph: eight teeth around a ring with a hub.
	for (int i = 0; i < 8; i++) {
		float angle = (float) i * SDL_PI_F / 4.0f;
		ShapeFan(
			gx + SDL_cosf(angle) * gr * 0.60f,
			gy + SDL_sinf(angle) * gr * 0.60f,
			gr * 0.17f,
			0.0f,
			2.0f * SDL_PI_F,
			8,
			Argb(0.9f, 0xFFFFFF)
		);
	}
	ShapeRing(gx, gy, gr * 0.28f, gr * 0.58f, 24, Argb(0.9f, 0xFFFFFF));

	if (g_open) {
		// Dim the whole frame, then the panel.
		ShapeQuad(0, 0, w, h, Argb(0.55f, 0x000000));
		const float rowH = unit * (w > h ? 0.085f : 0.075f);
		const float panelW = SDL_min(w * 0.92f, SDL_max(unit * 1.25f, w * 0.55f));
		const float titleH = rowH * 1.25f;
		const float footH = rowH * 1.9f;
		float panelH = titleH + rowH * (float) c_optionCount + footH;
		float scale = panelH > h * 0.96f ? h * 0.96f / panelH : 1.0f;
		const float rh = rowH * scale;
		panelH *= scale;
		const float x0 = (w - panelW) * 0.5f, y0 = (h - panelH) * 0.5f, x1 = x0 + panelW, y1 = y0 + panelH;
		layout.m_panelX0 = x0;
		layout.m_panelY0 = y0;
		layout.m_panelX1 = x1;
		layout.m_panelY1 = y1;
		layout.m_rowH = rh;
		layout.m_rowY0 = y0 + titleH * scale;
		layout.m_textPx = rh * 0.52f;

		ShapeRoundRect(x0, y0, x1, y1, rh * 0.35f, Argb(0.94f, 0x0E1626));
		const float pad = rh * 0.45f;
		Text("Settings", x0 + pad, y0 + titleH * scale * 0.5f, layout.m_textPx * 1.25f, Argb(1.0f, 0xFFD23F));

		bool anyRestart = false;
		for (int i = 0; i < c_optionCount; i++) {
			const Option& option = c_options[i];
			float top = layout.m_rowY0 + rh * (float) i;
			float cy = top + rh * 0.5f;
			if (i % 2 == 0) {
				ShapeQuad(x0 + pad * 0.5f, top, x1 - pad * 0.5f, top + rh, Argb(0.07f, 0xFFFFFF));
			}
			anyRestart |= option.m_restart;
			Text(Label(option), x0 + pad, cy, layout.m_textPx, Argb(1.0f, 0xFFFFFF));
			std::string value = option.m_shown[CurrentIndex(option)];
			float vw = TextWidth(value, layout.m_textPx);
			// Value pill.
			float pillPad = rh * 0.22f;
			ShapeRoundRect(
				x1 - pad - vw - pillPad * 2.0f,
				cy - rh * 0.34f,
				x1 - pad,
				cy + rh * 0.34f,
				rh * 0.34f,
				Argb(0.9f, 0x2B6CDE)
			);
			Text(value, x1 - pad - vw - pillPad, cy, layout.m_textPx, Argb(1.0f, 0xFFFFFF));
		}

		float footTop = layout.m_rowY0 + rh * (float) c_optionCount;
		if (anyRestart) {
			Text(
				"* applies after restarting the app",
				x0 + pad,
				footTop + rh * 0.4f,
				layout.m_textPx * 0.72f,
				Argb(0.7f, 0xFFFFFF)
			);
		}
		float bw = rh * 2.6f;
		layout.m_closeX0 = (x0 + x1) * 0.5f - bw * 0.5f;
		layout.m_closeX1 = layout.m_closeX0 + bw;
		layout.m_closeY0 = footTop + rh * 0.75f;
		layout.m_closeY1 = layout.m_closeY0 + rh * 0.9f;
		ShapeRoundRect(
			layout.m_closeX0,
			layout.m_closeY0,
			layout.m_closeX1,
			layout.m_closeY1,
			rh * 0.3f,
			Argb(0.95f, 0xD92B2B)
		);
		float cw = TextWidth("Close", layout.m_textPx);
		Text(
			"Close",
			(x0 + x1) * 0.5f - cw * 0.5f,
			(layout.m_closeY0 + layout.m_closeY1) * 0.5f,
			layout.m_textPx,
			Argb(1.0f, 0xFFFFFF)
		);
	}

	if (g_shapeVertexCount && g_shapeIndexCount) {
		p_backend->DrawOverlay(g_shapeVertices, g_shapeVertexCount, g_shapeIndices, g_shapeIndexCount);
	}
	if (g_textVertexCount && g_textIndexCount) {
		p_backend
			->DrawOverlayTextured(g_textVertices, g_textVertexCount, g_textIndices, g_textIndexCount, g_fontTexture);
	}
}

bool MiniwinSettings_HandleDown(float p_x, float p_y, bool p_menuMode)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (!p_menuMode) {
		g_open = false;
		return false;
	}
	const Layout& layout = g_layout;
	if (g_open) {
		if (p_x < layout.m_panelX0 || p_x > layout.m_panelX1 || p_y < layout.m_panelY0 || p_y > layout.m_panelY1) {
			g_open = false;
		}
		else if (p_x >= layout.m_closeX0 && p_x <= layout.m_closeX1 && p_y >= layout.m_closeY0 &&
				 p_y <= layout.m_closeY1) {
			g_open = false;
		}
		else if (p_y >= layout.m_rowY0 && layout.m_rowH > 0.0f) {
			int row = (int) ((p_y - layout.m_rowY0) / layout.m_rowH);
			if (row >= 0 && row < c_optionCount) {
				Cycle(row);
			}
		}
		return true;
	}
	if (g_gearVisible) {
		float dx = p_x - layout.m_gearX, dy = p_y - layout.m_gearY;
		float reach = layout.m_gearR * 1.5f; // generous: it is a thumb target
		if (dx * dx + dy * dy <= reach * reach) {
			g_open = true;
			return true;
		}
	}
	return false;
}
