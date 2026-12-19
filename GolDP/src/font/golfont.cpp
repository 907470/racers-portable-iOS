#include "font/golfont.h"

#include "decomp.h"
#include "device/golpalettebase.h"
#include "golbmpfile.h"
#include "golerror.h"
#include "golimgfile.h"
#include "golsurface.h"
#include "goltgafile.h"
#include "material/golsoftwarematerial.h"
#include "render/gold3drenderdevice.h"
#include "render/rectangle.h"
#include "surface/gold3dtexture.h"

#include <miniwin/hirefont.h> // [library:2d]
#include <stdlib.h>
#include <string.h>

DECOMP_SIZE_ASSERT(GolFont, 0xa0)

// GLOBAL: GOLDP 0x10062568
static GolImgFile g_fontImgFile;

extern GolTexture* g_fontSourceImage;

extern GolTgaFile g_tgaFile;

extern GolBmpFile g_bmpFile;

extern const ColorRGBA g_transparentBlack;

// [library:2d] Hi-res atlases carry real alpha: blend smoothly and filter linearly instead of colour-keying.
static void ApplyHiResMaterial(GolMaterialParams& p_params, LegoU32 p_fontFlags)
{
	if (p_fontFlags & GolFontBase::c_flagHiRes) {
		p_params.m_flags &= ~(GolMaterial::c_flagNoAlphaBlend | GolMaterial::c_flagPointFilter);
		p_params.m_flags |= GolMaterial::c_flagAlphaBlend | GolMaterial::c_flagLinearFilter;
		p_params.m_srcBlend = 6;  // source alpha
		p_params.m_destBlend = 8; // inverse source alpha
	}
}

// FUNCTION: GOLDP 0x100043d0
GolFont::GolFont()
{
	m_textures = NULL;
	m_materials = NULL;
	m_renderer = NULL;
}

// FUNCTION: GOLDP 0x10004480
GolFont::~GolFont()
{
	Clear();
}

// FUNCTION: GOLDP 0x10004520
void GolFont::Clear()
{
	MiniwinHiResFont_Release(this); // [library:2d]
	m_sourceImage.Destroy();
	ReleaseSurfaces();
	GolFontBase::Clear();
}

// FUNCTION: GOLDP 0x10004570
void GolFont::Load(const LegoChar* p_name, GolD3DRenderDevice* p_renderer)
{
	GolSurfaceFormat sourceFormat;

	GolImgFile* imageFile = &g_tgaFile;
	if (!(m_flags & c_flagTgaSource)) {
		imageFile = &g_bmpFile;
	}

	imageFile->Open(p_name);
	LegoU32 sourceHeight = imageFile->GetHeight();
	sourceFormat = imageFile->GetTextureFormat();
	m_fontHeight = sourceHeight;

	if (sourceFormat.m_paletteMask && sourceFormat.m_bitsPerPixel == 4) {
		::memset(&sourceFormat, 0, sizeof(sourceFormat));
		sourceFormat.m_bitsPerPixel = 8;
		sourceFormat.m_paletteMask = 0x00ff;
	}

	LegoU32 sourceWidth = imageFile->GetWidth();
	g_fontSourceImage = &m_sourceImage;
	m_sourceImage.Allocate(*p_renderer, sourceFormat, sourceWidth, m_fontHeight);
	imageFile->LoadSurface(&m_sourceImage, m_flags & c_flagBit2, NULL);
	imageFile->Destroy();

	ScanGlyphs(p_name);

	// [library:2d] Replace the bitmap with a runtime-rendered hi-res atlas when one is configured.
	if (MiniwinHiResFont_Wanted() && BuildHiRes(p_renderer)) {
		LayoutHiRes(p_renderer);
		::qsort(m_glyphs, m_glyphCount, sizeof(Glyph), GolFontBase::CompareGlyphChars);
		return;
	}

	GolSurfaceFormat textureFormat;
	g_fontSourceImage = &m_sourceImage;
	GolSurfaceFormat surfaceFormat = m_sourceImage.GetTextureFormat();
	LegoU32 selectFlags = m_flags & c_flagColorKeyed;
	p_renderer->SelectTextureFormat(surfaceFormat, &textureFormat, selectFlags);
	PackGlyphTextures(p_renderer, &textureFormat);
	CreateSurfaces(p_renderer, &textureFormat);
	CopyGlyphsToTextures(p_renderer, &surfaceFormat, &textureFormat);

	::qsort(m_glyphs, m_glyphCount, sizeof(Glyph), GolFontBase::CompareGlyphChars);
}

// FUNCTION: GOLDP 0x100046e0
void GolFont::ReleaseSurfaces()
{
	if (m_materials != NULL) {
		delete[] m_materials;
		m_materials = NULL;
	}

	if (m_textures != NULL) {
		delete[] m_textures;
		m_textures = NULL;
	}
}

// FUNCTION: GOLDP 0x10004720
void GolFont::RefreshSurfaces(GolD3DRenderDevice* p_renderer)
{
	// [library:2d]
	if (m_flags & c_flagHiRes) {
		LayoutHiRes(p_renderer);
		return;
	}

	GolSurfaceFormat textureFormat;

	g_fontSourceImage = &m_sourceImage;
	GolSurfaceFormat sourceFormat = m_sourceImage.GetTextureFormat();
	p_renderer->SelectTextureFormat(sourceFormat, &textureFormat, m_flags & c_flagColorKeyed);
	PackGlyphTextures(p_renderer, &textureFormat);
	CreateSurfaces(p_renderer, &textureFormat);
	CopyGlyphsToTextures(p_renderer, &sourceFormat, &textureFormat);
}

// FUNCTION: GOLDP 0x100047b0
void GolFont::CreateSurfaces(GolD3DRenderDevice* p_renderer, GolSurfaceFormat* p_textureFormat)
{
	m_textures = new GolD3DTexture[m_surfaceCount];
	if (m_textures == NULL) {
		GOL_FATALERROR(c_golErrorOutOfMemory);
	}

	m_materials = new GolSoftwareMaterial[m_surfaceCount];
	if (m_materials == NULL) {
		GOL_FATALERROR(c_golErrorOutOfMemory);
	}

	LegoU32 i;
	for (i = 0; i < m_surfaceCount - 1; i++) {
		if (m_flags & c_flagColorKeyed) {
			m_textures[i].SetTextureFlags(GolTexture::c_textureFlagColorKeyed);
			m_textures[i].SetColorKey(m_colorKey);
		}

		m_textures[i].AllocateDeviceOnly(*p_renderer, *p_textureFormat, m_maxTextureWidth, m_maxTextureHeight);

		GolSoftwareMaterial* material = &m_materials[i];
		GolMaterialParams params;
		params.m_flags = c_fontMaterialFlags;
		params.m_texture = &m_textures[i];
		params.m_ambient.m_red = 0xff;
		params.m_ambient.m_grn = 0xff;
		params.m_ambient.m_blu = 0xff;
		params.m_ambient.m_alp = 0xff;
		params.m_diffuse.m_red = 0xff;
		params.m_diffuse.m_grn = 0xff;
		params.m_diffuse.m_blu = 0xff;
		params.m_diffuse.m_alp = 0xff;
		params.m_alphaFunc = 2;
		params.m_alphaRef = 0;
		params.m_srcBlend = 1;
		params.m_destBlend = 0;
		ApplyHiResMaterial(params, m_flags); // [library:2d]

		material->SetParams(p_renderer, params);
		material->Create(*p_renderer);
	}

	if (m_flags & c_flagColorKeyed) {
		m_textures[m_surfaceCount - 1].SetTextureFlags(GolTexture::c_textureFlagColorKeyed);
		m_textures[m_surfaceCount - 1].SetColorKey(m_colorKey);
	}

	m_textures[m_surfaceCount - 1].AllocateDeviceOnly(*p_renderer, *p_textureFormat, m_textureWidth, m_textureHeight);
	m_textures[m_surfaceCount - 1].SetName(m_name);

	{
		GolMaterialParams params;
		params.m_flags = c_fontMaterialFlags;
		params.m_ambient.m_red = 0xff;
		params.m_ambient.m_grn = 0xff;
		params.m_ambient.m_blu = 0xff;
		params.m_ambient.m_alp = 0xff;
		params.m_diffuse.m_red = 0xff;
		params.m_diffuse.m_grn = 0xff;
		params.m_diffuse.m_blu = 0xff;
		params.m_diffuse.m_alp = 0xff;
		params.m_alphaFunc = 2;
		params.m_alphaRef = 0;
		params.m_srcBlend = 1;
		params.m_destBlend = 0;
		ApplyHiResMaterial(params, m_flags); // [library:2d]

		GolSoftwareMaterial* material = &m_materials[m_surfaceCount - 1];
		params.m_texture = &m_textures[m_surfaceCount - 1];

		material->SetParams(p_renderer, params);
		material->Create(*p_renderer);
	}
}

// FUNCTION: GOLDP 0x10004b60
GolD3DTexture* GolFont::GetTexture(LegoU32 p_index)
{
	return &m_textures[p_index];
}

// FUNCTION: GOLDP 0x10004b80
void GolFont::BeginDrawing(GolRenderDevice* p_renderer, LegoU32)
{
	m_renderer = static_cast<GolD3DRenderDevice*>(p_renderer);
}

// FUNCTION: GOLDP 0x10004b90
void GolFont::SelectSurface(LegoU32 p_index)
{
	LegoU32 index = p_index;
	GolSoftwareMaterial* material = &m_materials[index];
	(m_renderer->*m_renderer->m_applyMaterialFn)(material);

	GolTexture* texture = &m_textures[index];
	m_renderer->SetCurrentTexture(texture);
	m_inverseTextureWidth = 1.0f / static_cast<LegoFloat>(m_textures[index].GetWidth());
	m_inverseTextureHeight = 1.0f / static_cast<LegoFloat>(m_textures[index].GetHeight());
}

// FUNCTION: GOLDP 0x10004c20
void GolFont::DrawGlyph(Rect* p_sourceRect, Rect* p_destRect)
{
	// [library:2d] A hi-res glyph cell carries outline padding around the advance box: sample it and widen
	// the quad by the same amount.
	Rect paddedSource;
	LegoFloat padX = 0.0f;
	LegoFloat padY = 0.0f;
	if (m_flags & c_flagHiRes) {
		LegoS32 pad = MiniwinHiResFont_Padding(AtlasScale());
		LegoS32 sourceWidth = p_sourceRect->m_right - p_sourceRect->m_left;
		LegoS32 sourceHeight = p_sourceRect->m_bottom - p_sourceRect->m_top;
		if (sourceWidth > 0 && sourceHeight > 0) {
			padX = static_cast<LegoFloat>(pad) * static_cast<LegoFloat>(p_destRect->m_right - p_destRect->m_left) /
				   static_cast<LegoFloat>(sourceWidth);
			padY = static_cast<LegoFloat>(pad) * static_cast<LegoFloat>(p_destRect->m_bottom - p_destRect->m_top) /
				   static_cast<LegoFloat>(sourceHeight);
		}
		paddedSource.m_left = p_sourceRect->m_left - pad;
		paddedSource.m_top = p_sourceRect->m_top - pad;
		paddedSource.m_right = p_sourceRect->m_right + pad;
		paddedSource.m_bottom = p_sourceRect->m_bottom + pad;
		p_sourceRect = &paddedSource;
	}

	LegoS32 sourceBottom = p_sourceRect->m_bottom - 1;
	D3DTLVERTEX vertices[4];

	vertices[0].sz = 0.0f;
	vertices[1].sz = 0.0f;
	vertices[2].sz = 0.0f;

	vertices[0].sx = (static_cast<LegoFloat>(p_destRect->m_left)) - padX;
	vertices[3].sz = 0.0f;
	vertices[0].rhw = 1.0f;
	vertices[0].sy = (static_cast<LegoFloat>(p_destRect->m_top)) - padY;
	vertices[1].rhw = 1.0f;
	vertices[2].rhw = 1.0f;
	vertices[1].sx = vertices[0].sx;
	vertices[1].sy = (static_cast<LegoFloat>(p_destRect->m_bottom)) + padY;
	vertices[2].sx = (static_cast<LegoFloat>(p_destRect->m_right)) + padX;
	vertices[3].sx = vertices[2].sx;
	vertices[2].sy = vertices[0].sy;
	vertices[3].rhw = 1.0f;
	vertices[3].sy = vertices[1].sy;

	LegoFloat quarter = m_inverseTextureWidth;
	quarter = (quarter * 0.25f);
	vertices[0].tu = (((static_cast<LegoFloat>(p_sourceRect->m_left))) * m_inverseTextureWidth) + quarter;
	vertices[0].tv = (((((static_cast<LegoFloat>(p_sourceRect->m_top))) * m_inverseTextureHeight)));
	vertices[1].tu = vertices[0].tu;
	vertices[1].tv = ((((static_cast<LegoFloat>(sourceBottom))) * m_inverseTextureHeight));
	vertices[2].tu = (((static_cast<LegoFloat>(p_sourceRect->m_right))) * GetInverseTextureWidth()) + quarter;
	vertices[2].tv = vertices[0].tv;
	vertices[3].tu = vertices[2].tu;
	vertices[3].tv = vertices[1].tv;

	LegoU32 color =
		(m_color.m_alp << 24) | (m_color.m_red << 16) | (m_color.m_grn << 8) | static_cast<LegoU32>(m_color.m_blu);
	vertices[0].color = color;
	vertices[1].color = color;
	vertices[2].color = color;
	vertices[3].color = color;

	vertices[0].specular = 0xffffffff;
	vertices[1].specular = 0xffffffff;
	vertices[2].specular = 0xffffffff;
	vertices[3].specular = 0xffffffff;

	m_renderer->DrawTriangleStrip(vertices, sizeOfArray(vertices));
}

// FUNCTION: GOLDP 0x10004d70
void GolFont::CopyGlyphsToTextures(
	GolD3DRenderDevice* p_renderer,
	const GolSurfaceFormat* p_sourceFormat,
	GolSurfaceFormat* p_textureFormat
)
{
	GolFont* font = this;
	LegoU32 currentSurface = 0;
	GolD3DTexture* texture = font->GetTexture(currentSurface);

	ColorRGBA* paletteEntries;
	LegoU32 paletteSize;
	if (p_sourceFormat->m_paletteMask) {
		paletteEntries = font->m_sourceImage.GetPaletteEntries();
		paletteSize = font->m_sourceImage.GetPaletteSize();
	}
	else {
		paletteEntries = NULL;
		paletteSize = 0;
	}

	ColorRGBA* colorKey;
	if (font->m_flags & c_flagColorKeyed) {
		if (p_renderer->GetFlags() & GolRenderDevice::c_flagBlackColorKey) {
			g_fontImgFile.SetColorKeyReplacement(g_transparentBlack);
		}
		else {
			g_fontImgFile.SetColorKeyReplacement(font->m_colorKey);
		}
		colorKey = &font->m_colorKey;
	}
	else {
		colorKey = NULL;
	}

	LegoU8* sourcePixels;
	LegoU32 sourcePitch;
	font->m_sourceImage.LockPixels(&sourcePixels, &sourcePitch, GolSurface::c_lockRequestRead);

	LegoU8* destPixels;
	LegoU32 destPitch;
	texture->LockPixels(&destPixels, &destPitch, GolSurface::c_lockRequestWrite);

	for (LegoU32 i = 0; i < static_cast<LegoU32>(font->m_glyphCount); i++) {
		if (font->m_glyphs[i].m_surfaceIndex != currentSurface) {
			texture->UnlockPixels();
			currentSurface = font->m_glyphs[i].m_surfaceIndex;
			texture = font->GetTexture(currentSurface);
			texture->LockPixels(&destPixels, &destPitch, GolSurface::c_lockRequestWrite);
		}

		g_fontImgFile.SetImageInfo(
			*p_sourceFormat,
			font->m_glyphs[i].m_width,
			font->m_fontHeight,
			sourcePitch,
			paletteEntries,
			paletteSize
		);

		LegoU8* source =
			sourcePixels +
			((static_cast<LegoU32>(p_sourceFormat->m_bitsPerPixel) * font->m_glyphs[i].m_sourceX + 7) >> 3);
		LegoU8* dest =
			destPixels + destPitch * font->m_glyphs[i].m_textureY +
			((static_cast<LegoU32>(p_textureFormat->m_bitsPerPixel) * font->m_glyphs[i].m_textureX + 7) >> 3);

		GolPaletteBase* palette = p_textureFormat->m_paletteMask ? texture->GetPalette() : NULL;
		g_fontImgFile.ConvertImage(
			source,
			dest,
			font->m_glyphs[i].m_width,
			font->m_fontHeight,
			destPitch,
			*p_textureFormat,
			palette,
			0,
			colorKey
		);
	}

	texture->UnlockPixels();
	font->m_sourceImage.UnlockPixels();
}

// FUNCTION: GOLDP 0x10029920 FOLDED
void GolFont::EndDrawing()
{
	// empty
}

// [library:2d] Renders the glyph strip from the configured TrueType font and sets the layout to match.
LegoBool32 GolFont::BuildHiRes(GolD3DRenderDevice* p_renderer)
{
	GolSurfaceFormat requested;
	requested.m_redBitMask = 0x00ff0000;
	requested.m_grnBitMask = 0x0000ff00;
	requested.m_bluBitMask = 0x000000ff;
	requested.m_alpBitMask = 0xff000000;
	requested.m_bitsPerPixel = 32;

	GolSurfaceFormat actual;
	p_renderer->SelectTextureFormat(requested, &actual, FALSE);
	if (actual.GetAlphaBitCount() < 4 || actual.m_paletteMask || actual.m_intensityMask ||
		(actual.m_bitsPerPixel != 16 && actual.m_bitsPerPixel != 32)) {
		return FALSE;
	}

	LegoS32 scale = MiniwinHiResFont_Scale();
	LegoS32 count = m_glyphCount;
	LegoU16* chars = new LegoU16[count];
	LegoU16* widths = new LegoU16[count];
	for (LegoS32 i = 0; i < count; i++) {
		chars[i] = m_glyphs[i].m_char;
	}

	LegoBool32 ok = m_fontHeight * scale + 2 * MiniwinHiResFont_Padding(scale) <= c_hiResMaxAtlas &&
					MiniwinHiResFont_Render(this, chars, count, m_fontHeight, scale, widths);
	if (ok) {
		for (LegoS32 i = 0; i < count; i++) {
			if (widths[i] * scale + 2 * MiniwinHiResFont_Padding(scale) > c_hiResMaxAtlas) {
				ok = FALSE;
			}
		}
	}

	if (ok) {
		for (LegoS32 i = 0; i < count; i++) {
			m_glyphs[i].m_width = widths[i];
		}
		m_spaceWidth = widths[0];
		m_flags = (m_flags & ~(c_flagColorKeyed | (c_atlasScaleMask << c_atlasScaleShift))) | c_flagHiRes |
				  (static_cast<LegoU32>(scale) << c_atlasScaleShift);
	}
	else {
		MiniwinHiResFont_Release(this);
	}

	delete[] chars;
	delete[] widths;
	return ok;
}

// [library:2d] Packs the hi-res glyph cells into square atlases, creates the surfaces and fills them.
void GolFont::LayoutHiRes(GolD3DRenderDevice* p_renderer)
{
	GolSurfaceFormat requested;
	requested.m_redBitMask = 0x00ff0000;
	requested.m_grnBitMask = 0x0000ff00;
	requested.m_bluBitMask = 0x000000ff;
	requested.m_alpBitMask = 0xff000000;
	requested.m_bitsPerPixel = 32;

	GolSurfaceFormat textureFormat;
	p_renderer->SelectTextureFormat(requested, &textureFormat, FALSE);

	const LegoS32 scale = AtlasScale();
	const LegoS32 pad = MiniwinHiResFont_Padding(scale);
	const LegoS32 cellH = m_fontHeight * scale + 2 * pad;

	// Shelf packing into the smallest square atlas that holds everything (several atlases past the maximum).
	// A glyph's position is the origin of its unpadded cell.
	LegoU32 size = 256;
	LegoU32 surfaces = 0;
	for (;; size *= 2) {
		LegoBool32 fits = TRUE;
		LegoU32 x = 0;
		LegoU32 y = 0;
		LegoU32 surface = 0;
		for (LegoS32 i = 0; i < m_glyphCount; i++) {
			LegoU32 cellW = m_glyphs[i].m_width * scale + 2 * pad;
			if (cellW > size || cellH > static_cast<LegoS32>(size)) {
				fits = FALSE;
			}
			if (x + cellW > size) {
				x = 0;
				y += cellH;
			}
			if (y + cellH > size) {
				surface++;
				x = 0;
				y = 0;
			}
			m_glyphs[i].m_textureX = static_cast<undefined2>(x + pad);
			m_glyphs[i].m_textureY = static_cast<undefined2>(y + pad);
			m_glyphs[i].m_surfaceIndex = static_cast<undefined2>(surface);
			x += cellW;
		}
		surfaces = surface + 1;
		if ((surfaces == 1 && fits) || size >= c_hiResMaxAtlas) {
			break;
		}
	}

	m_surfaceCount = surfaces;
	m_maxTextureWidth = size;
	m_maxTextureHeight = size;
	m_textureWidth = size;
	m_textureHeight = size;

	CreateSurfaces(p_renderer, &textureFormat);
	CopyHiResGlyphs(&textureFormat);
}

// [library:2d]
void GolFont::CopyHiResGlyphs(const GolSurfaceFormat* p_textureFormat)
{
	const LegoS32 pad = MiniwinHiResFont_Padding(AtlasScale());

	for (LegoU32 surface = 0; surface < m_surfaceCount; surface++) {
		GolD3DTexture* texture = GetTexture(surface);

		LegoU8* destPixels;
		LegoU32 destPitch;
		texture->LockPixels(&destPixels, &destPitch, GolSurface::c_lockRequestWrite);
		::memset(destPixels, 0, static_cast<size_t>(destPitch) * texture->GetHeight());

		for (LegoS32 i = 0; i < m_glyphCount; i++) {
			if (m_glyphs[i].m_surfaceIndex != surface) {
				continue;
			}

			LegoU8* dest =
				destPixels + destPitch * (m_glyphs[i].m_textureY - pad) +
				((static_cast<LegoU32>(p_textureFormat->m_bitsPerPixel) * (m_glyphs[i].m_textureX - pad) + 7) >> 3);
			MiniwinHiResFont_CopyGlyph(
				this,
				m_glyphs[i].m_char,
				dest,
				destPitch,
				p_textureFormat->m_bitsPerPixel,
				p_textureFormat->m_redBitMask,
				p_textureFormat->m_grnBitMask,
				p_textureFormat->m_bluBitMask,
				p_textureFormat->m_alpBitMask
			);
		}

		texture->UnlockPixels();
	}
}
