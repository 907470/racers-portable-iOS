// [library:input] Touch-control overlay renderer: builds one alpha-blended,
// untextured triangle batch (button plates + geometric icons + steering feedback) in
// drawable-pixel space from the touch layer's draw list and hands it to the active
// backend's DrawOverlay. Pure vertex-color geometry — no textures, no fonts — so a
// single implementation serves every backend and nothing needs a lifecycle.

#include "overlay.h"

#include "renderbackend.h"
#include "settings.h"
#include "touchoverlay.h"

#include <SDL3/SDL.h>

// One frame's worth of overlay geometry (a handful of buttons; generously capped).
static D3DTLVERTEX g_vertices[4096];
static Uint16 g_indices[12288];
static Uint32 g_vertexCount;
static Uint32 g_indexCount;

// User opacity multiplier for the whole overlay (RACERS_TOUCH_OPACITY), set per frame.
static float g_opacity = 1.0f;

static Uint32 Color(float p_alpha, Uint8 p_r, Uint8 p_g, Uint8 p_b)
{
	float alpha = p_alpha * g_opacity;
	alpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
	Uint32 a = (Uint32) (alpha * 255.0f + 0.5f);
	return (a << 24) | ((Uint32) p_r << 16) | ((Uint32) p_g << 8) | (Uint32) p_b;
}

static void PushVertex(float p_x, float p_y, Uint32 p_color)
{
	D3DTLVERTEX& vertex = g_vertices[g_vertexCount++];
	vertex.sx = p_x;
	vertex.sy = p_y;
	vertex.sz = 0.0f;
	vertex.rhw = 1.0f;
	vertex.color = p_color;
	vertex.specular = 0;
	vertex.tu = 0.0f;
	vertex.tv = 0.0f;
}

static bool HasRoom(Uint32 p_vertices, Uint32 p_indices)
{
	return g_vertexCount + p_vertices <= SDL_arraysize(g_vertices) &&
		   g_indexCount + p_indices <= SDL_arraysize(g_indices);
}

static void PushTriangle(float p_ax, float p_ay, float p_bx, float p_by, float p_cx, float p_cy, Uint32 p_color)
{
	if (!HasRoom(3, 3)) {
		return;
	}
	Uint16 base = (Uint16) g_vertexCount;
	PushVertex(p_ax, p_ay, p_color);
	PushVertex(p_bx, p_by, p_color);
	PushVertex(p_cx, p_cy, p_color);
	g_indices[g_indexCount++] = base;
	g_indices[g_indexCount++] = (Uint16) (base + 1);
	g_indices[g_indexCount++] = (Uint16) (base + 2);
}

static void PushQuad(float p_x0, float p_y0, float p_x1, float p_y1, Uint32 p_color)
{
	if (!HasRoom(4, 6)) {
		return;
	}
	Uint16 base = (Uint16) g_vertexCount;
	PushVertex(p_x0, p_y0, p_color);
	PushVertex(p_x1, p_y0, p_color);
	PushVertex(p_x1, p_y1, p_color);
	PushVertex(p_x0, p_y1, p_color);
	static const Uint16 order[6] = {0, 1, 2, 0, 2, 3};
	for (int i = 0; i < 6; i++) {
		g_indices[g_indexCount++] = (Uint16) (base + order[i]);
	}
}

// A thick line segment as a quad (icons are strokes: arrows, skid marks, checkmark).
static void PushLine(float p_x0, float p_y0, float p_x1, float p_y1, float p_thickness, Uint32 p_color)
{
	if (!HasRoom(4, 6)) {
		return;
	}
	float dx = p_x1 - p_x0;
	float dy = p_y1 - p_y0;
	float length = SDL_sqrtf(dx * dx + dy * dy);
	if (length <= 0.0001f) {
		return;
	}
	float nx = -dy / length * p_thickness * 0.5f;
	float ny = dx / length * p_thickness * 0.5f;
	Uint16 base = (Uint16) g_vertexCount;
	PushVertex(p_x0 + nx, p_y0 + ny, p_color);
	PushVertex(p_x1 + nx, p_y1 + ny, p_color);
	PushVertex(p_x1 - nx, p_y1 - ny, p_color);
	PushVertex(p_x0 - nx, p_y0 - ny, p_color);
	static const Uint16 order[6] = {0, 1, 2, 0, 2, 3};
	for (int i = 0; i < 6; i++) {
		g_indices[g_indexCount++] = (Uint16) (base + order[i]);
	}
}

// A filled regular polygon (button plates, the brake octagon, the steering thumb).
static void PushNgon(float p_cx, float p_cy, float p_radius, int p_sides, float p_rotation, Uint32 p_color)
{
	if (p_sides < 3 || !HasRoom((Uint32) p_sides + 1, (Uint32) p_sides * 3)) {
		return;
	}
	Uint16 center = (Uint16) g_vertexCount;
	PushVertex(p_cx, p_cy, p_color);
	for (int i = 0; i < p_sides; i++) {
		float angle = p_rotation + (float) i * (2.0f * SDL_PI_F / (float) p_sides);
		PushVertex(p_cx + SDL_cosf(angle) * p_radius, p_cy + SDL_sinf(angle) * p_radius, p_color);
	}
	for (int i = 0; i < p_sides; i++) {
		g_indices[g_indexCount++] = center;
		g_indices[g_indexCount++] = (Uint16) (center + 1 + i);
		g_indices[g_indexCount++] = (Uint16) (center + 1 + (i + 1) % p_sides);
	}
}

static void PushDisc(float p_cx, float p_cy, float p_radius, int p_sides, Uint32 p_centerColor, Uint32 p_edgeColor)
{
	if (p_sides < 3 || !HasRoom((Uint32) p_sides + 1, (Uint32) p_sides * 3)) {
		return;
	}
	Uint16 center = (Uint16) g_vertexCount;
	PushVertex(p_cx, p_cy, p_centerColor);
	for (int i = 0; i < p_sides; i++) {
		float angle = (float) i * (2.0f * SDL_PI_F / (float) p_sides);
		PushVertex(p_cx + SDL_cosf(angle) * p_radius, p_cy + SDL_sinf(angle) * p_radius, p_edgeColor);
	}
	for (int i = 0; i < p_sides; i++) {
		g_indices[g_indexCount++] = center;
		g_indices[g_indexCount++] = (Uint16) (center + 1 + i);
		g_indices[g_indexCount++] = (Uint16) (center + 1 + (i + 1) % p_sides);
	}
}

// A ring (annulus) as one triangle strip: two vertices per segment, much cheaper than
// building it from line quads.
static void PushAnnulus(float p_cx, float p_cy, float p_outer, float p_inner, int p_segments, Uint32 p_color)
{
	if (p_segments < 3 || !HasRoom((Uint32) p_segments * 2, (Uint32) p_segments * 6)) {
		return;
	}
	Uint16 base = (Uint16) g_vertexCount;
	for (int i = 0; i < p_segments; i++) {
		float angle = (float) i * (2.0f * SDL_PI_F / (float) p_segments);
		float c = SDL_cosf(angle);
		float s = SDL_sinf(angle);
		PushVertex(p_cx + c * p_outer, p_cy + s * p_outer, p_color);
		PushVertex(p_cx + c * p_inner, p_cy + s * p_inner, p_color);
	}
	for (int i = 0; i < p_segments; i++) {
		Uint16 a = (Uint16) (base + i * 2);
		Uint16 b = (Uint16) (base + ((i + 1) % p_segments) * 2);
		g_indices[g_indexCount++] = a;
		g_indices[g_indexCount++] = (Uint16) (a + 1);
		g_indices[g_indexCount++] = b;
		g_indices[g_indexCount++] = b;
		g_indices[g_indexCount++] = (Uint16) (a + 1);
		g_indices[g_indexCount++] = (Uint16) (b + 1);
	}
}

static void PushIcon(const MiniwinTouchOverlayButton& p_button, Uint32 p_color)
{
	// Icon strokes live in a content box inset from the button plate.
	float inset = p_button.m_w * 0.28f;
	float x = p_button.m_x + inset;
	float y = p_button.m_y + inset;
	float w = p_button.m_w - inset * 2.0f;
	float h = p_button.m_h - inset * 2.0f;
	float stroke = p_button.m_w * 0.07f;

	switch (p_button.m_icon) {
	case MINIWIN_TOUCH_ICON_PAUSE:
		PushQuad(x + w * 0.18f, y, x + w * 0.42f, y + h, p_color);
		PushQuad(x + w * 0.58f, y, x + w * 0.82f, y + h, p_color);
		break;
	case MINIWIN_TOUCH_ICON_LOOKBACK:
		// U-turn arrow: up the right side, across the top, down-left into an arrowhead.
		PushLine(x + w * 0.82f, y + h, x + w * 0.82f, y + h * 0.22f, stroke, p_color);
		PushLine(x + w * 0.86f, y + h * 0.18f, x + w * 0.14f, y + h * 0.18f, stroke, p_color);
		PushLine(x + w * 0.18f, y + h * 0.14f, x + w * 0.18f, y + h * 0.62f, stroke, p_color);
		PushTriangle(x, y + h * 0.60f, x + w * 0.36f, y + h * 0.60f, x + w * 0.18f, y + h, p_color);
		break;
	case MINIWIN_TOUCH_ICON_POWERUP:
		// A power-up brick: two studs on a body.
		PushQuad(x + w * 0.12f, y + h * 0.06f, x + w * 0.38f, y + h * 0.34f, p_color);
		PushQuad(x + w * 0.62f, y + h * 0.06f, x + w * 0.88f, y + h * 0.34f, p_color);
		PushQuad(x, y + h * 0.34f, x + w, y + h, p_color);
		break;
	case MINIWIN_TOUCH_ICON_SLIDE:
		// Skid marks.
		PushLine(x + w * 0.30f, y + h, x + w * 0.55f, y, stroke * 1.4f, p_color);
		PushLine(x + w * 0.65f, y + h, x + w * 0.90f, y, stroke * 1.4f, p_color);
		break;
	case MINIWIN_TOUCH_ICON_BRAKE:
		// A stop-sign octagon, flat edge up.
		PushNgon(
			p_button.m_x + p_button.m_w * 0.5f,
			p_button.m_y + p_button.m_h * 0.5f,
			w * 0.62f,
			8,
			SDL_PI_F / 8.0f,
			p_color
		);
		break;
	case MINIWIN_TOUCH_ICON_DIALOG_UP:
		PushTriangle(x + w * 0.5f, y, x + w, y + h, x, y + h, p_color);
		break;
	case MINIWIN_TOUCH_ICON_DIALOG_DOWN:
		PushTriangle(x, y, x + w, y, x + w * 0.5f, y + h, p_color);
		break;
	case MINIWIN_TOUCH_ICON_DIALOG_CONFIRM:
		PushLine(x, y + h * 0.55f, x + w * 0.38f, y + h * 0.92f, stroke * 1.3f, p_color);
		PushLine(x + w * 0.38f, y + h * 0.92f, x + w, y + h * 0.10f, stroke * 1.3f, p_color);
		break;
	default:
		break;
	}
}

struct OverlayAccent {
	Uint8 m_r;
	Uint8 m_g;
	Uint8 m_b;
	bool m_tintIcon;
};

static OverlayAccent AccentFor(int p_icon)
{
	switch (p_icon) {
	case MINIWIN_TOUCH_ICON_BRAKE:
		return {0xFF, 0x5C, 0x4F, true}; // stop red
	case MINIWIN_TOUCH_ICON_POWERUP:
		return {0x5E, 0xE0, 0x6E, true}; // boost green
	case MINIWIN_TOUCH_ICON_SLIDE:
		return {0xFF, 0xC4, 0x4F, true}; // skid amber
	default:
		return {0xFF, 0xFF, 0xFF, false};
	}
}

// One round "glass" button: soft shadow, dark translucent plate, top sheen, an accent rim
// and a press tint. `p_press` (0..1, eased by the caller) also shrinks it slightly.
static void PushGlassButton(const MiniwinTouchOverlayButton& p_button, float p_press)
{
	OverlayAccent accent = AccentFor(p_button.m_icon);
	float scale = 1.0f - 0.08f * p_press;
	float radius = p_button.m_w * 0.5f * scale;
	float cx = p_button.m_x + p_button.m_w * 0.5f;
	float cy = p_button.m_y + p_button.m_h * 0.5f;

	PushDisc(cx, cy + radius * 0.07f, radius * 1.22f, 48, Color(0.30f, 0, 0, 0), Color(0.0f, 0, 0, 0));
	PushDisc(cx, cy, radius, 48, Color(0.46f + 0.10f * p_press, 0x12, 0x16, 0x24), Color(0.60f, 0x0A, 0x0D, 0x18));
	if (p_press > 0.01f) {
		PushDisc(
			cx,
			cy,
			radius * 0.98f,
			48,
			Color(0.30f * p_press, accent.m_r, accent.m_g, accent.m_b),
			Color(0.12f * p_press, accent.m_r, accent.m_g, accent.m_b)
		);
	}
	PushDisc(
		cx,
		cy - radius * 0.32f,
		radius * 0.58f,
		32,
		Color(0.16f, 0xFF, 0xFF, 0xFF),
		Color(0.0f, 0xFF, 0xFF, 0xFF)
	);
	PushAnnulus(
		cx,
		cy,
		radius,
		radius * 0.93f,
		64,
		Color(accent.m_tintIcon ? 0.60f + 0.35f * p_press : 0.34f + 0.40f * p_press, accent.m_r, accent.m_g, accent.m_b)
	);

	// The glyph, scaled with the plate.
	MiniwinTouchOverlayButton scaled = p_button;
	scaled.m_x = cx - p_button.m_w * 0.5f * scale;
	scaled.m_y = cy - p_button.m_h * 0.5f * scale;
	scaled.m_w = p_button.m_w * scale;
	scaled.m_h = p_button.m_h * scale;
	float iconAlpha = 0.80f + 0.18f * p_press;
	Uint32 iconColor =
		accent.m_tintIcon ? Color(iconAlpha, accent.m_r, accent.m_g, accent.m_b) : Color(iconAlpha, 0xFF, 0xFF, 0xFF);
	PushIcon(scaled, iconColor);
}

// Slim tilt gauge at the bottom centre: a thin track, a centre tick and a glowing thumb.
static void PushTiltGauge(float p_drawableW, float p_drawableH, float p_tilt)
{
	float unit = p_drawableW < p_drawableH ? p_drawableW : p_drawableH;
	float half = unit * 0.30f;
	float cx = p_drawableW * 0.5f;
	float cy = p_drawableH - unit * 0.09f;
	float thick = unit * 0.006f;
	PushQuad(cx - half, cy - thick * 0.5f, cx + half, cy + thick * 0.5f, Color(0.22f, 0xFF, 0xFF, 0xFF));
	PushQuad(
		cx - thick * 0.5f,
		cy - unit * 0.016f,
		cx + thick * 0.5f,
		cy + unit * 0.016f,
		Color(0.45f, 0xFF, 0xFF, 0xFF)
	);
	float magnitude = p_tilt < 0.0f ? -p_tilt : p_tilt;
	float thumbX = cx - p_tilt * half; // positive steers left
	PushDisc(
		thumbX,
		cy,
		unit * 0.050f,
		32,
		Color(0.22f + 0.2f * magnitude, 0xFF, 0xFF, 0xFF),
		Color(0.0f, 0xFF, 0xFF, 0xFF)
	);
	PushDisc(thumbX, cy, unit * 0.020f, 32, Color(0.95f, 0xFF, 0xFF, 0xFF), Color(0.70f, 0xFF, 0xFF, 0xFF));
}

static void EmitTouchOverlay(MiniwinRenderBackend* p_backend)
{
	if (!p_backend || p_backend->m_drawableW <= 0 || p_backend->m_drawableH <= 0) {
		return;
	}

	MiniwinTouchOverlayState state;
	if (!MiniwinTouch_GetOverlay(&state, p_backend->m_drawableW, p_backend->m_drawableH)) {
		return;
	}

	g_vertexCount = 0;
	g_indexCount = 0;
	g_opacity = state.m_opacity > 0.0f ? state.m_opacity : 1.0f;

	// Eased press state per button slot (time based, ~50 ms), so a tap eases in and out
	// instead of snapping.
	static float press[8] = {};
	static Uint64 lastMs = 0;
	Uint64 now = SDL_GetTicks();
	float dt = lastMs ? (float) (now - lastMs) / 1000.0f : 0.016f;
	lastMs = now;
	if (dt > 0.1f) {
		dt = 0.1f;
	}
	float ease = 1.0f - SDL_expf(-dt / 0.05f);

	for (int i = 0; i < state.m_buttonCount; i++) {
		const MiniwinTouchOverlayButton& button = state.m_buttons[i];
		press[i] += ((button.m_pressed ? 1.0f : 0.0f) - press[i]) * ease;
		PushGlassButton(button, press[i]);
	}

	if (state.m_tiltActive) {
		PushTiltGauge((float) p_backend->m_drawableW, (float) p_backend->m_drawableH, state.m_tiltValue);
	}

	if (state.m_steerActive) {
		float r = state.m_steerRadius;
		PushAnnulus(state.m_steerOriginX, state.m_steerOriginY, r, r * 0.94f, 64, Color(0.26f, 0xFF, 0xFF, 0xFF));
		PushDisc(
			state.m_steerThumbX,
			state.m_steerThumbY,
			r * 0.62f,
			32,
			Color(0.22f, 0xFF, 0xFF, 0xFF),
			Color(0.0f, 0xFF, 0xFF, 0xFF)
		);
		PushDisc(
			state.m_steerThumbX,
			state.m_steerThumbY,
			r * 0.28f,
			32,
			Color(0.92f, 0xFF, 0xFF, 0xFF),
			Color(0.62f, 0xFF, 0xFF, 0xFF)
		);
	}

	if (g_vertexCount && g_indexCount) {
		p_backend->DrawOverlay(g_vertices, g_vertexCount, g_indices, g_indexCount);
	}
}

void MiniwinOverlay_Emit(MiniwinRenderBackend* p_backend)
{
	EmitTouchOverlay(p_backend);
	MiniwinSettings_Emit(p_backend);
}
