/*
 * sdl_fake.c : faux SDL2 pour Hatari en bare metal (voir SDL.h)
 *
 * Étape « banc de mesure » : surfaces réelles en mémoire (la conversion vidéo de Hatari
 * travaille vraiment), fenêtre, rendu et textures factices, aucun événement, audio
 * appelé par hostglue.cpp à chaque image (SdlFake_AudioPump) au lieu d'une carte son.
 */
#include "SDL.h"
#include "../hostglue.h"

#include <arm_neon.h>

int BenchInfo_LinesHalved (void);	/* benchinfo.c */
int BenchInfo_UseVsync (void);
#include <stdio.h>
#include <strings.h>

/* --- initialisation ---------------------------------------------------------------- */

static Uint32 s_nInitFlags;

int SDL_Init (Uint32 flags)			{ s_nInitFlags |= flags; return 0; }
int SDL_InitSubSystem (Uint32 flags)		{ s_nInitFlags |= flags; return 0; }
void SDL_QuitSubSystem (Uint32 flags)		{ s_nInitFlags &= ~flags; }
Uint32 SDL_WasInit (Uint32 flags)		{ return flags ? (s_nInitFlags & flags) : s_nInitFlags; }
void SDL_Quit (void)				{ s_nInitFlags = 0; }
const char *SDL_GetError (void)			{ return "faux SDL (hatari-pi)"; }
char *SDL_getenv (const char *name)		{ return getenv (name); }

SDL_bool SDL_SetHintWithPriority (const char *name, const char *value, SDL_HintPriority priority)
{
	(void) name; (void) value; (void) priority;
	return SDL_TRUE;
}

SDL_bool SDL_GetWindowWMInfo (SDL_Window *window, SDL_SysWMinfo *info)
{
	(void) window; (void) info;
	return SDL_FALSE;
}

/* --- temps ------------------------------------------------------------------------------ */

Uint32 SDL_GetTicks (void)	{ return HostTime_TicksMs (); }
void SDL_Delay (Uint32 ms)	{ HOST_BEAT ("SDL_Delay"); HostTime_DelayMs (ms); }

/* --- surfaces ----------------------------------------------------------------------------- */

static void MaskInfo (Uint32 mask, Uint8 *shift, Uint8 *loss)
{
	Uint8 s = 0, bits = 0;
	if (mask != 0)
	{
		while (!(mask & 1)) { mask >>= 1; s++; }
		while (mask & 1) { mask >>= 1; bits++; }
	}
	*shift = s;
	*loss = (Uint8) (8 - (bits > 8 ? 8 : bits));
}

static SDL_PixelFormat *NewFormat (int depth, Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
	SDL_PixelFormat *fmt = calloc (1, sizeof *fmt);
	if (fmt == NULL)
		return NULL;

	fmt->BitsPerPixel = (Uint8) depth;
	fmt->BytesPerPixel = (Uint8) ((depth + 7) / 8);

	if (depth == 8)
	{
		fmt->format = SDL_PIXELFORMAT_INDEX8;
		fmt->palette = calloc (1, sizeof *fmt->palette);
		if (fmt->palette == NULL)
		{
			free (fmt);
			return NULL;
		}
		fmt->palette->ncolors = 256;
		fmt->palette->colors = calloc (256, sizeof (SDL_Color));
		fmt->palette->refcount = 1;
		return fmt;
	}

	/* masques absents : RGB565 en 16 bits, XRGB8888 en 32 bits */
	if (Rmask == 0 && Gmask == 0 && Bmask == 0)
	{
		if (depth == 16) { Rmask = 0xF800; Gmask = 0x07E0; Bmask = 0x001F; }
		else { Rmask = 0x00FF0000; Gmask = 0x0000FF00; Bmask = 0x000000FF; }
	}

	fmt->format = depth == 16 ? SDL_PIXELFORMAT_RGB565 : SDL_PIXELFORMAT_RGB888;
	fmt->Rmask = Rmask; fmt->Gmask = Gmask; fmt->Bmask = Bmask; fmt->Amask = Amask;
	MaskInfo (Rmask, &fmt->Rshift, &fmt->Rloss);
	MaskInfo (Gmask, &fmt->Gshift, &fmt->Gloss);
	MaskInfo (Bmask, &fmt->Bshift, &fmt->Bloss);
	MaskInfo (Amask, &fmt->Ashift, &fmt->Aloss);
	return fmt;
}

static void FreeFormat (SDL_PixelFormat *fmt)
{
	if (fmt == NULL)
		return;
	if (fmt->palette != NULL)
	{
		free (fmt->palette->colors);
		free (fmt->palette);
	}
	free (fmt);
}

static SDL_Surface *NewSurface (void *pixels, int width, int height, int depth, int pitch,
				Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
	if (depth != 8 && depth != 16 && depth != 32)
	{
		fprintf (stderr, "faux SDL : profondeur %d non prise en charge\n", depth);
		return NULL;
	}

	SDL_Surface *s = calloc (1, sizeof *s);
	if (s == NULL)
		return NULL;

	s->format = NewFormat (depth, Rmask, Gmask, Bmask, Amask);
	if (s->format == NULL)
	{
		free (s);
		return NULL;
	}

	s->w = width;
	s->h = height;
	s->refcount = 1;
	s->clip_rect.w = width;
	s->clip_rect.h = height;

	if (pixels != NULL)
	{
		s->pixels = pixels;
		s->pitch = pitch;
	}
	else
	{
		s->pitch = (width * s->format->BytesPerPixel + 3) & ~3;
		s->pixels = calloc (1, (size_t) s->pitch * (height > 0 ? height : 1));
		s->owns_pixels = 1;
		if (s->pixels == NULL)
		{
			FreeFormat (s->format);
			free (s);
			return NULL;
		}
	}

	return s;
}

SDL_Surface *SDL_CreateRGBSurface (Uint32 flags, int width, int height, int depth,
				   Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
	(void) flags;
	return NewSurface (NULL, width, height, depth, 0, Rmask, Gmask, Bmask, Amask);
}

SDL_Surface *SDL_CreateRGBSurfaceFrom (void *pixels, int width, int height, int depth,
				       int pitch, Uint32 Rmask, Uint32 Gmask, Uint32 Bmask,
				       Uint32 Amask)
{
	return NewSurface (pixels, width, height, depth, pitch, Rmask, Gmask, Bmask, Amask);
}

void SDL_FreeSurface (SDL_Surface *surface)
{
	if (surface == NULL || --surface->refcount > 0)
		return;
	if (surface->owns_pixels)
		free (surface->pixels);
	FreeFormat (surface->format);
	free (surface);
}

int SDL_LockSurface (SDL_Surface *surface)	{ surface->locked++; return 0; }
void SDL_UnlockSurface (SDL_Surface *surface)	{ if (surface->locked > 0) surface->locked--; }

Uint32 SDL_MapRGB (const SDL_PixelFormat *fmt, Uint8 r, Uint8 g, Uint8 b)
{
	if (fmt->palette != NULL)
	{
		/* couleur de palette la plus proche */
		int best = 0, bestDist = 1 << 30;
		for (int i = 0; i < fmt->palette->ncolors; i++)
		{
			const SDL_Color *c = &fmt->palette->colors[i];
			int dr = c->r - r, dg = c->g - g, db = c->b - b;
			int dist = dr * dr + dg * dg + db * db;
			if (dist < bestDist) { bestDist = dist; best = i; }
		}
		return (Uint32) best;
	}

	return ((Uint32) (r >> fmt->Rloss) << fmt->Rshift)
	     | ((Uint32) (g >> fmt->Gloss) << fmt->Gshift)
	     | ((Uint32) (b >> fmt->Bloss) << fmt->Bshift)
	     | fmt->Amask;
}

static inline Uint32 GetPixel (const SDL_Surface *s, int x, int y)
{
	const Uint8 *p = (const Uint8 *) s->pixels + y * s->pitch + x * s->format->BytesPerPixel;
	switch (s->format->BytesPerPixel)
	{
	case 1:	 return *p;
	case 2:	 return *(const Uint16 *) p;
	default: return *(const Uint32 *) p;
	}
}

static inline void PutPixel (SDL_Surface *s, int x, int y, Uint32 v)
{
	Uint8 *p = (Uint8 *) s->pixels + y * s->pitch + x * s->format->BytesPerPixel;
	switch (s->format->BytesPerPixel)
	{
	case 1:	 *p = (Uint8) v; break;
	case 2:	 *(Uint16 *) p = (Uint16) v; break;
	default: *(Uint32 *) p = v; break;
	}
}

static void PixelToRGB (const SDL_PixelFormat *fmt, Uint32 v, Uint8 *r, Uint8 *g, Uint8 *b)
{
	if (fmt->palette != NULL)
	{
		const SDL_Color *c = &fmt->palette->colors[v & 0xFF];
		*r = c->r; *g = c->g; *b = c->b;
		return;
	}
	*r = (Uint8) (((v & fmt->Rmask) >> fmt->Rshift) << fmt->Rloss);
	*g = (Uint8) (((v & fmt->Gmask) >> fmt->Gshift) << fmt->Gloss);
	*b = (Uint8) (((v & fmt->Bmask) >> fmt->Bshift) << fmt->Bloss);
}

/* intersection de *r avec le rectangle de découpe de s ; faux si vide */
static int ClipRect (const SDL_Surface *s, SDL_Rect *r)
{
	int x0 = r->x > s->clip_rect.x ? r->x : s->clip_rect.x;
	int y0 = r->y > s->clip_rect.y ? r->y : s->clip_rect.y;
	int x1 = r->x + r->w, y1 = r->y + r->h;
	int cx1 = s->clip_rect.x + s->clip_rect.w, cy1 = s->clip_rect.y + s->clip_rect.h;
	if (x1 > cx1) x1 = cx1;
	if (y1 > cy1) y1 = cy1;
	r->x = x0; r->y = y0; r->w = x1 - x0; r->h = y1 - y0;
	return r->w > 0 && r->h > 0;
}

int SDL_FillRect (SDL_Surface *dst, const SDL_Rect *rect, Uint32 color)
{
	SDL_Rect r = rect ? *rect : (SDL_Rect) { 0, 0, dst->w, dst->h };
	if (!ClipRect (dst, &r))
		return 0;

	for (int y = r.y; y < r.y + r.h; y++)
	{
		if (dst->format->BytesPerPixel == 1)
		{
			memset ((Uint8 *) dst->pixels + y * dst->pitch + r.x, (int) color, (size_t) r.w);
			continue;
		}
		for (int x = r.x; x < r.x + r.w; x++)
			PutPixel (dst, x, y, color);
	}
	return 0;
}

int SDL_UpperBlit (SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect)
{
	SDL_Rect sr = srcrect ? *srcrect : (SDL_Rect) { 0, 0, src->w, src->h };

	/* source limitée à la surface source */
	if (sr.x < 0) { sr.w += sr.x; sr.x = 0; }
	if (sr.y < 0) { sr.h += sr.y; sr.y = 0; }
	if (sr.x + sr.w > src->w) sr.w = src->w - sr.x;
	if (sr.y + sr.h > src->h) sr.h = src->h - sr.y;

	SDL_Rect dr = { dstrect ? dstrect->x : 0, dstrect ? dstrect->y : 0, sr.w, sr.h };
	int dx0 = dr.x, dy0 = dr.y;
	if (sr.w <= 0 || sr.h <= 0 || !ClipRect (dst, &dr))
	{
		if (dstrect) { dstrect->w = 0; dstrect->h = 0; }
		return 0;
	}
	sr.x += dr.x - dx0;
	sr.y += dr.y - dy0;

	int same = src->format->BitsPerPixel == dst->format->BitsPerPixel
		&& src->format->palette == NULL && dst->format->palette == NULL
		&& src->format->Rmask == dst->format->Rmask
		&& src->format->Gmask == dst->format->Gmask
		&& src->format->Bmask == dst->format->Bmask;

	for (int y = 0; y < dr.h; y++)
	{
		if (same && !src->has_colorkey)
		{
			int bpp = src->format->BytesPerPixel;
			memmove ((Uint8 *) dst->pixels + (dr.y + y) * dst->pitch + dr.x * bpp,
				 (const Uint8 *) src->pixels + (sr.y + y) * src->pitch + sr.x * bpp,
				 (size_t) dr.w * bpp);
			continue;
		}

		for (int x = 0; x < dr.w; x++)
		{
			Uint32 v = GetPixel (src, sr.x + x, sr.y + y);
			if (src->has_colorkey && v == src->colorkey)
				continue;
			if (!same)
			{
				Uint8 r, g, b;
				PixelToRGB (src->format, v, &r, &g, &b);
				v = SDL_MapRGB (dst->format, r, g, b);
			}
			PutPixel (dst, dr.x + x, dr.y + y, v);
		}
	}

	if (dstrect)
		*dstrect = dr;
	return 0;
}

int SDL_SetColorKey (SDL_Surface *surface, int flag, Uint32 key)
{
	surface->has_colorkey = flag != 0;
	surface->colorkey = key;
	return 0;
}

int SDL_SetPaletteColors (SDL_Palette *palette, const SDL_Color *colors, int firstcolor, int ncolors)
{
	if (palette == NULL || firstcolor < 0 || firstcolor + ncolors > palette->ncolors)
		return -1;
	memcpy (&palette->colors[firstcolor], colors, (size_t) ncolors * sizeof *colors);
	palette->version++;
	return 0;
}

/* BMP : écriture seule, pour les captures d'écran (pas d'icône de fenêtre) */
SDL_RWops *SDL_RWFromFile (const char *file, const char *mode)
{
	return mode[0] == 'w' ? (SDL_RWops *) fopen (file, mode) : NULL;
}

static void PutLE32 (Uint8 *p, Uint32 value)
{
	for (int i = 0; i < 4; i++)
		p[i] = (Uint8) (value >> (8 * i));
}

/* 24 bits, de bas en haut ; image ST à une ligne sur deux : chaque ligne est doublée */
int SDL_SaveBMP_RW (SDL_Surface *s, SDL_RWops *dst, int freedst)
{
	(void) freedst;
	FILE *f = (FILE *) dst;
	if (f == NULL)
		return -1;

	const int repeat = BenchInfo_LinesHalved () ? 2 : 1;
	const int pitch = (3 * s->w + 3) & ~3;
	const int lines = repeat * s->h;
	const SDL_PixelFormat *fmt = s->format;
	Uint8 header[54] = { 'B', 'M' };
	PutLE32 (header + 2, (Uint32) (sizeof header + pitch * lines));
	PutLE32 (header + 10, sizeof header);
	PutLE32 (header + 14, 40);
	PutLE32 (header + 18, (Uint32) s->w);
	PutLE32 (header + 22, (Uint32) lines);
	header[26] = 1;
	header[28] = 24;
	PutLE32 (header + 34, (Uint32) (pitch * lines));

	Uint8 *line = calloc (1, (size_t) pitch);
	int ok = line != NULL && s->format->BytesPerPixel == 4
		 && fwrite (header, sizeof header, 1, f) == 1;
	for (int y = s->h - 1; y >= 0 && ok; y--)
	{
		const Uint32 *src = (const Uint32 *) ((const Uint8 *) s->pixels + y * s->pitch);
		for (int x = 0; x < s->w; x++)
		{
			line[3 * x] = (Uint8) (src[x] >> fmt->Bshift);
			line[3 * x + 1] = (Uint8) (src[x] >> fmt->Gshift);
			line[3 * x + 2] = (Uint8) (src[x] >> fmt->Rshift);
		}
		for (int i = 0; i < repeat && ok; i++)
			ok = fwrite (line, (size_t) pitch, 1, f) == 1;
	}
	free (line);
	if (fclose (f) != 0)
		ok = 0;
	return ok ? 0 : -1;
}
SDL_Surface *SDL_LoadBMP_RW (SDL_RWops *src, int freesrc)	{ (void) src; (void) freesrc; return NULL; }

/* --- fenêtre et rendu (factices) --------------------------------------------------------- */

struct SDL_Window
{
	int w, h;
	Uint32 flags;
	SDL_Surface *surface;	/* en mémoire normale (cache) : Hatari y dessine */
	Uint8 *screen;		/* framebuffer de l'écran (NULL : pas d'écran) */
	int screen_pitch;
	int screen_band;	/* largeur des bandes de part et d'autre de l'image */
	Uint8 *screen_base;	/* début de la première ligne de l'image (screen = base + décalage) */
	Uint8 *fb;		/* framebuffer entier : début, pas réel, largeur, hauteur */
	int fb_pitch, fb_w, fb_h;
};

/* clavier et souris (voir plus bas) */
static SDL_Window *s_pScreenWindow;	/* fenêtre reliée au framebuffer */
static void CursorErase (void);
static void CursorDraw (void);
static int s_bCursorShown;
static int s_bCursorDrawn, s_CursorX, s_CursorY;
static Uint8 s_KeyboardState[SDL_NUM_SCANCODES];
static int s_MouseX, s_MouseY;		/* position absolue, bornée à la fenêtre */
static Uint32 s_MouseButtons;		/* masque SDL_BUTTON () */
static int s_WindowW = 832, s_WindowH = 588;

/* Interface de Hatari en pleine résolution (voir « interface » plus bas) : tant qu'elle est
 * ouverte, sdlgui dessine dans s_pGuiSurface (hauteur du framebuffer) au lieu de l'image ST */
static SDL_Surface *s_pGuiSurface;
static int s_bGuiActive;
static void GuiEnd (void);


struct SDL_Renderer { int dummy; };
struct SDL_Texture { int w, h; };

static SDL_Renderer s_Renderer;

SDL_Window *SDL_CreateWindow (const char *title, int x, int y, int w, int h, Uint32 flags)
{
	(void) title; (void) x; (void) y;
	SDL_Window *win = calloc (1, sizeof *win);
	if (win != NULL)
	{
		win->w = w;
		win->h = h;
		win->flags = flags;
	}
	return win;
}

void SDL_DestroyWindow (SDL_Window *window)
{
	if (window == NULL)
		return;
	SDL_FreeSurface (window->surface);
	free (window);
}

/* Panneau de la barre d'état (panel.c) : quand il est affiché, l'image ST est collée à
 * gauche du framebuffer et le panneau occupe toute la bande de droite (128 pixels), en
 * pleine résolution (une ligne du panneau = une ligne du framebuffer) ; sinon l'image est
 * centrée. Couleur : framebuffer 960x540 ; monochrome : 768x432 (HostVideo_SetMode). */
void SdlFake_SetPanelMode (int bPanel);
void SdlFake_PanelArea (int *pW, int *pH, unsigned *pGeneration);
void SdlFake_PanelChanged (const Uint32 *pPixels, int nStride, int nW, int nH);
void SdlFake_Present (void);

static unsigned s_nScreenGeneration;

/* Case VSync cochée (dialogue Screen, patch 0017) : trois images dans le framebuffer
 * (HostVideo_SetMode), pour ne jamais dessiner dans celle que l'écran balaie (pas de coupure ;
 * retard ajouté de 0 à un balayage). Décochée, par défaut : dessin dans l'image affichée, sans
 * retard ajouté ; la coupure se voit surtout quand l'écran et le ST ont presque la même
 * fréquence (50 Hz et 50,05 Hz : elle glisse lentement). Choix appliqué à chaque image.
 * L'image suivante est composée dans un tampon caché (Compose), puis HostVideo_Show demande au
 * firmware de l'afficher au prochain balayage. Trois et non deux : la demande peut encore
 * attendre le balayage quand l'image d'après commence ; le tampon réutilisé date de deux
 * demandes, soit ~40 ms. Les pointeurs de SDL_Window (screen, screen_base, fb) visent toujours
 * le tampon affiché (s_nFront).
 * Interface ouverte, curseur visible, VSync décochée ou un seul tampon : dessin direct dans le
 * tampon affiché. */
#define MAX_BUFFERS	3
#define STALE_IMAGE	1	/* image ST à recopier dans ce tampon */
#define STALE_PANEL	2	/* panneau à recopier */
#define STALE_CLEAR	4	/* tout effacer d'abord (image déplacée) */
static int s_nBuffers = 1, s_nFront;
static size_t s_nBufferSize;		/* octets d'un tampon */
static Uint8 s_Stale[MAX_BUFFERS];
static int s_bPending;			/* quelque chose à montrer */
static const Uint32 *s_pPanel;		/* pixels du panneau (panel.c), NULL : aucun */
static int s_nPanelStride, s_nPanelW, s_nPanelH;

static void MarkAll (int bits)
{
	for (int i = 0; i < MAX_BUFFERS; i++)
		s_Stale[i] |= bits;
	s_bPending = 1;
}

static int DirectDraw (void)
{
	return s_nBuffers == 1 || s_bGuiActive || s_bCursorShown || !BenchInfo_UseVsync ();
}

static void GuiCopy (const SDL_Rect *rects, int numrects);

/* Couleur : une ligne d'image par ligne ST (patch 0003), posée sur la ligne paire du
 * framebuffer. Ligne impaire selon le moniteur choisi dans Hatari (SdlFake_SetLineMode) :
 * RGB et VGA, copie de la ligne paire ; TV, la même à moitié d'intensité, comme Hatari sur PC
 * (Double_ScreenLine32). */
static int s_bLinesDoubled;

/* n pixels de 32 bits, chaque couleur divisée par deux. vshr.u8 décale chaque octet à part :
 * même résultat que (pixel >> 1) & 0x7F7F7F7F. src est en mémoire normale, jamais dans le
 * framebuffer (lent à relire). */
static void CopyLineDimmed (Uint8 *dst, const Uint8 *src, int n)
{
	for (; n >= 16; n -= 16, src += 64, dst += 64)
	{
		uint8x16_t a = vshrq_n_u8 (vld1q_u8 (src), 1);
		uint8x16_t b = vshrq_n_u8 (vld1q_u8 (src + 16), 1);
		uint8x16_t c = vshrq_n_u8 (vld1q_u8 (src + 32), 1);
		uint8x16_t d = vshrq_n_u8 (vld1q_u8 (src + 48), 1);
		vst1q_u8 (dst, a);
		vst1q_u8 (dst + 16, b);
		vst1q_u8 (dst + 32, c);
		vst1q_u8 (dst + 48, d);
	}
	for (; n > 0; n--, src += 4, dst += 4)
		*(Uint32 *) dst = (*(const Uint32 *) src >> 1) & 0x7F7F7F7F;
}

/* toute l'image ST (surface) -> framebuffer, lignes impaires comprises */
static void ImageCopyAll (SDL_Window *w, Uint8 *screen)
{
	SDL_Surface *s = w->surface;
	int halved = BenchInfo_LinesHalved ();
	for (int y = 0; y < s->h; y++)
	{
		Uint8 *dst = screen + y * w->screen_pitch;
		const Uint8 *src = (const Uint8 *) s->pixels + y * s->pitch;
		memcpy (dst, src, (size_t) s->w * 4);
		if (!halved)
			continue;
		if (s_bLinesDoubled)
			memcpy (dst + w->screen_pitch / 2, src, (size_t) s->w * 4);
		else
			CopyLineDimmed (dst + w->screen_pitch / 2, src, s->w);
	}
}

/* met à jour ce qui a changé dans le tampon n (interface fermée) */
static void Compose (SDL_Window *w, int n)
{
	ptrdiff_t delta = (n - s_nFront) * (ptrdiff_t) s_nBufferSize;
	int stale = s_Stale[n];

	if (stale & STALE_CLEAR)
	{
		memset (w->fb + delta, 0, (size_t) w->fb_pitch * w->fb_h);
		stale |= STALE_IMAGE | STALE_PANEL;
	}
	if (stale & STALE_IMAGE)
		ImageCopyAll (w, w->screen + delta);
	if ((stale & STALE_PANEL) && s_pPanel != NULL)
	{
		Uint8 *top = w->fb + delta + w->surface->w * 4;	/* image collée à gauche */
		for (int y = 0; y < s_nPanelH; y++)
			memcpy (top + y * w->fb_pitch, s_pPanel + y * s_nPanelStride,
				(size_t) s_nPanelW * 4);
	}
	s_Stale[n] = 0;
}

/* montre ce qui a changé. Appelé par le cœur 2 à la fin de chaque conversion, ou par le cœur 1
 * quand le cœur 2 est au repos (après VideoCore_Wait) */
void SdlFake_Present (void)
{
	SDL_Window *w = s_pScreenWindow;
	if (!s_bPending || w == NULL || w->screen == NULL || w->surface == NULL || w->fb == NULL)
		return;
	s_bPending = 0;

	if (s_bGuiActive)
	{
		/* l'image ST attend la fermeture (GuiEnd) ; seulement le panneau */
		int stale = s_Stale[s_nFront];
		CursorErase ();
		s_Stale[s_nFront] = stale & ~STALE_IMAGE;
		if (stale & STALE_CLEAR)
			memset (w->fb, 0, (size_t) w->fb_pitch * w->fb_h);
		s_Stale[s_nFront] = (stale & (STALE_CLEAR | STALE_PANEL)) ? STALE_PANEL : 0;
		Compose (w, s_nFront);
		s_Stale[s_nFront] = STALE_IMAGE;
		if (stale & STALE_CLEAR)
			GuiCopy (NULL, 0);
		else
			CursorDraw ();
		return;
	}

	if (!DirectDraw ())
	{
		int back = (s_nFront + 1) % s_nBuffers;
		Compose (w, back);
		if (HostVideo_Show (back))
		{
			ptrdiff_t delta = (back - s_nFront) * (ptrdiff_t) s_nBufferSize;
			w->screen += delta;
			w->screen_base += delta;
			w->fb += delta;
			s_nFront = back;
			return;
		}
		s_nBuffers = 1;		/* refusé par le firmware : le tampon affiché sert seul */
	}

	CursorErase ();
	Compose (w, s_nFront);
	CursorDraw ();
}

/* appelé à chaque application de la configuration (cœur 1) : sans changement, rien ; sinon
 * tout réafficher */
void SdlFake_SetLineMode (int bDoubled)
{
	VideoCore_Wait ();		/* s_bLinesDoubled est lu par le cœur 2 */
	if (bDoubled == s_bLinesDoubled)
		return;
	s_bLinesDoubled = bDoubled;
	MarkAll (STALE_IMAGE);
	if (!s_bGuiActive)		/* interface ouverte : GuiEnd réaffichera */
		SdlFake_Present ();
}

/* montré par le SdlFake_Present qui suit (panel.c, fin de conversion) */
void SdlFake_SetPanelMode (int bPanel)
{
	SDL_Window *w = s_pScreenWindow;
	if (w == NULL || w->screen == NULL || w->surface == NULL || w->fb == NULL)
		return;
	Uint8 *screen = w->screen_base + (bPanel ? 0 : w->screen_band) * 4;
	if (screen == w->screen)
		return;

	CursorErase ();
	w->screen = screen;
	s_pPanel = NULL;		/* redessiné par panel.c (nouvelle génération) */
	s_nScreenGeneration++;
	MarkAll (STALE_CLEAR);
}

/* panneau redessiné ; pPixels reste valable et ne change qu'avant un nouvel appel */
void SdlFake_PanelChanged (const Uint32 *pPixels, int nStride, int nW, int nH)
{
	s_pPanel = pPixels;
	s_nPanelStride = nStride;
	s_nPanelW = nW;
	s_nPanelH = nH;
	MarkAll (STALE_PANEL);
}

/* nW = 0 : pas de panneau possible ; le compteur change à chaque nouveau framebuffer ou
 * déplacement de l'image (tout redessiner) */
void SdlFake_PanelArea (int *pW, int *pH, unsigned *pGeneration)
{
	SDL_Window *w = s_pScreenWindow;
	*pW = 0;
	*pGeneration = s_nScreenGeneration;
	if (w == NULL || w->screen == NULL || w->surface == NULL || w->fb == NULL)
		return;
	*pW = w->fb_w - w->surface->w;
	*pH = w->fb_h;
}

/* La surface de la fenêtre est en mémoire normale ; SdlFake_Present la copie dans le
 * framebuffer de l'écran. Dessiner directement dans le
 * framebuffer coûtait 4 à 7 ms par image (mémoire d'écran lente à écrire, mesuré le
 * 2026-12-13). */
SDL_Surface *SDL_GetWindowSurface (SDL_Window *window)
{
	if (window->surface == NULL)
	{
		window->surface = SDL_CreateRGBSurface (0, window->w, window->h, 32, 0, 0, 0, 0);
		s_WindowW = window->w;
		s_WindowH = window->h;
		s_pScreenWindow = window;
		window->screen = HostVideo_SetMode (window->w, window->h, &window->screen_pitch,
						    &window->screen_band);
		window->screen_base = window->screen == NULL ? NULL
				      : window->screen - window->screen_band * 4;
		HostVideo_FrameBuffer (&window->fb, &window->fb_pitch, &window->fb_w, &window->fb_h);
		s_nBuffers = HostVideo_Buffers ();	/* tous effacés, le premier affiché */
		s_nBufferSize = (size_t) window->fb_pitch * window->fb_h;
		s_nFront = 0;
		s_pPanel = NULL;
		MarkAll (STALE_IMAGE);
		s_nScreenGeneration++;
	}
	return window->surface;
}

int SDL_UpdateWindowSurfaceRects (SDL_Window *window, const SDL_Rect *rects, int numrects)
{
	(void) rects;		/* Hatari donne toute l'image ST dès qu'elle change */
	if (window->surface == NULL || window->screen == NULL || numrects == 0)
		return 0;

	/* interface ouverte : l'écran lui appartient (copies faites par GuiCopy) */
	if (window != s_pScreenWindow || s_bGuiActive)
		return 0;

	MarkAll (STALE_IMAGE);
	if (!VideoCore_IsCurrent ())
		SdlFake_Present ();	/* cœur 2 : à la fin de la conversion (videocore.cpp) */
	return 0;
}

void SDL_GetWindowSize (SDL_Window *window, int *w, int *h)
{
	/* interface ouverte : taille de sa surface, pour que sdlgui ne mette pas à l'échelle
	 * les coordonnées de la souris (SDLGui_ScaleMouseStateCoordinates) */
	if (window != NULL && window == s_pScreenWindow && s_bGuiActive)
	{
		if (w) *w = s_pGuiSurface->w;
		if (h) *h = s_pGuiSurface->h;
		return;
	}
	if (w) *w = window ? window->w : 0;
	if (h) *h = window ? window->h : 0;
}

void SDL_SetWindowSize (SDL_Window *window, int w, int h)
{
	if (window->w == w && window->h == h)
		return;
	if (window == s_pScreenWindow && s_bGuiActive)
		GuiEnd ();
	window->w = w;
	window->h = h;
	SDL_FreeSurface (window->surface);
	window->surface = NULL;
	window->screen = NULL;
	if (window == s_pScreenWindow)
		s_bCursorDrawn = 0;
}

void SDL_SetWindowTitle (SDL_Window *window, const char *title)	{ (void) window; (void) title; }
void SDL_SetWindowIcon (SDL_Window *window, SDL_Surface *icon)	{ (void) window; (void) icon; }
void SDL_MinimizeWindow (SDL_Window *window)			{ (void) window; }
Uint32 SDL_GetWindowFlags (SDL_Window *window)			{ return window ? window->flags : 0; }

int SDL_GetDesktopDisplayMode (int displayIndex, SDL_DisplayMode *mode)
{
	(void) displayIndex;
	mode->format = SDL_PIXELFORMAT_RGB888;
	mode->w = 1920;
	mode->h = 1080;
	mode->refresh_rate = 50;
	mode->driverdata = NULL;
	return 0;
}

SDL_Renderer *SDL_CreateRenderer (SDL_Window *window, int index, Uint32 flags)
{
	(void) window; (void) index; (void) flags;
	return &s_Renderer;
}

void SDL_DestroyRenderer (SDL_Renderer *renderer)	{ (void) renderer; }

int SDL_GetRendererInfo (SDL_Renderer *renderer, SDL_RendererInfo *info)
{
	(void) renderer;
	memset (info, 0, sizeof *info);
	info->name = "hatari-pi";
	info->flags = SDL_RENDERER_SOFTWARE;
	info->num_texture_formats = 1;
	info->texture_formats[0] = SDL_PIXELFORMAT_RGB888;
	info->max_texture_width = 4096;
	info->max_texture_height = 4096;
	return 0;
}

int SDL_RenderSetLogicalSize (SDL_Renderer *r, int w, int h)		{ (void) r; (void) w; (void) h; return 0; }
int SDL_RenderSetScale (SDL_Renderer *r, float x, float y)		{ (void) r; (void) x; (void) y; return 0; }
int SDL_SetRenderDrawColor (SDL_Renderer *r, Uint8 cr, Uint8 g, Uint8 b, Uint8 a)
{
	(void) r; (void) cr; (void) g; (void) b; (void) a;
	return 0;
}
int SDL_RenderClear (SDL_Renderer *r)					{ (void) r; return 0; }
int SDL_RenderCopy (SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *s, const SDL_Rect *d)
{
	(void) r; (void) t; (void) s; (void) d;
	return 0;
}
void SDL_RenderPresent (SDL_Renderer *r)				{ (void) r; }

SDL_Texture *SDL_CreateTexture (SDL_Renderer *renderer, Uint32 format, int access, int w, int h)
{
	(void) renderer; (void) format; (void) access;
	SDL_Texture *t = calloc (1, sizeof *t);
	if (t != NULL)
	{
		t->w = w;
		t->h = h;
	}
	return t;
}

void SDL_DestroyTexture (SDL_Texture *texture)	{ free (texture); }

int SDL_UpdateTexture (SDL_Texture *texture, const SDL_Rect *rect, const void *pixels, int pitch)
{
	(void) texture; (void) rect; (void) pixels; (void) pitch;
	return 0;
}

/* --- clavier et souris : file remplie par le cœur 0 (hostinput.cpp) ---------------------- */


SDL_Keymod SDL_GetModState (void)
{
	static const struct { SDL_Scancode sc; Uint16 mod; } Mods[] =
	{
		{ SDL_SCANCODE_LCTRL, KMOD_LCTRL }, { SDL_SCANCODE_LSHIFT, KMOD_LSHIFT },
		{ SDL_SCANCODE_LALT, KMOD_LALT }, { SDL_SCANCODE_LGUI, KMOD_LGUI },
		{ SDL_SCANCODE_RCTRL, KMOD_RCTRL }, { SDL_SCANCODE_RSHIFT, KMOD_RSHIFT },
		{ SDL_SCANCODE_RALT, KMOD_RALT }, { SDL_SCANCODE_RGUI, KMOD_RGUI },
	};
	Uint16 mod = KMOD_NONE;
	for (unsigned i = 0; i < sizeof Mods / sizeof Mods[0]; i++)
		if (s_KeyboardState[Mods[i].sc])
			mod |= Mods[i].mod;
	return (SDL_Keymod) mod;
}

/* code de touche « symbolique » d'après la position (disposition US, comme SDL avec un
 * clavier US) ; Hatari est réglé en correspondance par position (KEYMAP_SCANCODE,
 * benchinfo.c) : le symbole ne sert qu'aux raccourcis (F12, AltGr+touche) et à l'interface */
static SDL_Keycode KeyFromScancode (SDL_Scancode sc)
{
	static const char Punct[] = "\r\x1b\b\t -=[]\\#;'`,./";	/* de RETURN (40) à SLASH (56) */

	if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
		return 'a' + (sc - SDL_SCANCODE_A);
	if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9)
		return '1' + (sc - SDL_SCANCODE_1);
	if (sc == SDL_SCANCODE_0)
		return '0';
	if (sc >= SDL_SCANCODE_RETURN && sc <= SDL_SCANCODE_SLASH)
		return (unsigned char) Punct[sc - SDL_SCANCODE_RETURN];
	if (sc == SDL_SCANCODE_DELETE)
		return SDLK_DELETE;
	if (sc == SDL_SCANCODE_NONUSBACKSLASH)
		return '<';
	return SDL_SCANCODE_TO_KEYCODE (sc);
}

const Uint8 *SDL_GetKeyboardState (int *numkeys)
{
	if (numkeys)
		*numkeys = SDL_NUM_SCANCODES;
	return s_KeyboardState;
}

/* Noms de touches comme SDL2 : Hatari enregistre les raccourcis clavier sous ces noms dans
 * hatari.cfg (cfgopts.c) et les relit ; un nom vide les effaçait tous, F12 compris (vu le
 * 2026-12-14). Touches nommées : lettres, chiffres, F1-F24 et touches spéciales ; les
 * autres restent sans nom (raccourci effacé). */
static const char *ScancodeName (SDL_Scancode sc)
{
	static const struct { SDL_Scancode sc; const char *name; } Names[] =
	{
		{ SDL_SCANCODE_RETURN, "Return" }, { SDL_SCANCODE_ESCAPE, "Escape" },
		{ SDL_SCANCODE_BACKSPACE, "Backspace" }, { SDL_SCANCODE_TAB, "Tab" },
		{ SDL_SCANCODE_SPACE, "Space" }, { SDL_SCANCODE_PRINTSCREEN, "PrintScreen" },
		{ SDL_SCANCODE_SCROLLLOCK, "ScrollLock" }, { SDL_SCANCODE_PAUSE, "Pause" },
		{ SDL_SCANCODE_INSERT, "Insert" }, { SDL_SCANCODE_HOME, "Home" },
		{ SDL_SCANCODE_PAGEUP, "PageUp" }, { SDL_SCANCODE_DELETE, "Delete" },
		{ SDL_SCANCODE_END, "End" }, { SDL_SCANCODE_PAGEDOWN, "PageDown" },
		{ SDL_SCANCODE_RIGHT, "Right" }, { SDL_SCANCODE_LEFT, "Left" },
		{ SDL_SCANCODE_DOWN, "Down" }, { SDL_SCANCODE_UP, "Up" },
		{ SDL_SCANCODE_HELP, "Help" }, { SDL_SCANCODE_UNDO, "Undo" },
	};
	static char Buf[8];

	if (sc >= SDL_SCANCODE_A && sc < SDL_SCANCODE_A + 26)
	{
		Buf[0] = (char) ('A' + (sc - SDL_SCANCODE_A));
		Buf[1] = '\0';
		return Buf;
	}
	if (sc >= SDL_SCANCODE_1 && sc < SDL_SCANCODE_1 + 10)
	{
		Buf[0] = sc == SDL_SCANCODE_1 + 9 ? '0' : (char) ('1' + (sc - SDL_SCANCODE_1));
		Buf[1] = '\0';
		return Buf;
	}
	if (sc >= SDL_SCANCODE_F1 && sc < SDL_SCANCODE_F1 + 12)
	{
		snprintf (Buf, sizeof Buf, "F%d", 1 + (sc - SDL_SCANCODE_F1));
		return Buf;
	}
	/* ponctuation : le caractère de la disposition US, comme SDL2 (KeyFromScancode) */
	if ((sc >= SDL_SCANCODE_MINUS && sc <= SDL_SCANCODE_SLASH) || sc == SDL_SCANCODE_NONUSBACKSLASH)
	{
		Buf[0] = (char) KeyFromScancode (sc);
		Buf[1] = '\0';
		return Buf;
	}
	if (sc >= SDL_SCANCODE_F13 && sc < SDL_SCANCODE_F13 + 12)
	{
		snprintf (Buf, sizeof Buf, "F%d", 13 + (sc - SDL_SCANCODE_F13));
		return Buf;
	}
	for (unsigned i = 0; i < sizeof Names / sizeof Names[0]; i++)
		if (Names[i].sc == sc)
			return Names[i].name;
	return "";
}

const char *SDL_GetKeyName (SDL_Keycode key)
{
	if (key == SDLK_UNKNOWN)
		return "";
	return ScancodeName (SDL_GetScancodeFromKey (key));
}

SDL_Keycode SDL_GetKeyFromName (const char *name)
{
	if (name == NULL || name[0] == '\0')
		return SDLK_UNKNOWN;
	for (int sc = 1; sc < SDL_NUM_SCANCODES; sc++)
	{
		const char *s = ScancodeName ((SDL_Scancode) sc);
		if (s[0] != '\0' && strcasecmp (s, name) == 0)
			return KeyFromScancode ((SDL_Scancode) sc);
	}
	return SDLK_UNKNOWN;
}

SDL_Scancode SDL_GetScancodeFromKey (SDL_Keycode key)
{
	if (key & SDLK_SCANCODE_MASK)
		return (SDL_Scancode) (key & ~SDLK_SCANCODE_MASK);
	if (key >= 'a' && key <= 'z')
		return (SDL_Scancode) (SDL_SCANCODE_A + (key - 'a'));
	if (key >= '1' && key <= '9')
		return (SDL_Scancode) (SDL_SCANCODE_1 + (key - '1'));
	switch (key)
	{
	case '0':		return SDL_SCANCODE_0;
	case SDLK_RETURN:	return SDL_SCANCODE_RETURN;
	case SDLK_ESCAPE:	return SDL_SCANCODE_ESCAPE;
	case SDLK_BACKSPACE:	return SDL_SCANCODE_BACKSPACE;
	case SDLK_TAB:		return SDL_SCANCODE_TAB;
	case SDLK_SPACE:	return SDL_SCANCODE_SPACE;
	case SDLK_DELETE:	return SDL_SCANCODE_DELETE;
	case '<':		return SDL_SCANCODE_NONUSBACKSLASH;
	default:
		for (int sc = SDL_SCANCODE_MINUS; sc <= SDL_SCANCODE_SLASH; sc++)
			if (KeyFromScancode ((SDL_Scancode) sc) == key)
				return (SDL_Scancode) sc;
		return SDL_SCANCODE_UNKNOWN;
	}
}

/* saisie de texte (champs de l'interface de Hatari) : caractères traduits par le cœur 0
 * (hostinput.cpp, disposition de Circle), transmis seulement entre Start et Stop */
static int s_bTextInput;
void SDL_StartTextInput (void)				{ s_bTextInput = 1; }
void SDL_StopTextInput (void)				{ s_bTextInput = 0; }
void SDL_SetTextInputRect (const SDL_Rect *rect)	{ (void) rect; }

Uint32 SDL_GetMouseState (int *x, int *y)
{
	if (x) *x = s_MouseX;
	if (y) *y = s_MouseY;
	return s_MouseButtons;
}

static SDL_bool s_bRelativeMouse;
int SDL_SetRelativeMouseMode (SDL_bool enabled)		{ s_bRelativeMouse = enabled; return 0; }
SDL_bool SDL_GetRelativeMouseMode (void)		{ return s_bRelativeMouse; }

static void CursorMoved (void);

void SDL_WarpMouseInWindow (SDL_Window *w, int x, int y)
{
	(void) w;
	s_MouseX = x < 0 ? 0 : x >= s_WindowW ? s_WindowW - 1 : x;
	s_MouseY = y < 0 ? 0 : y >= s_WindowH ? s_WindowH - 1 : y;
	CursorMoved ();
}
/* --- curseur logiciel (interface de Hatari) ----------------------------------------------
 * Dessiné dans le framebuffer seulement, jamais dans la surface où dessine Hatari : pour
 * l'effacer, on recopie la zone depuis la surface. */

static const char *const CursorShape[] =
{
	"X           ",
	"XX          ",
	"X.X         ",
	"X..X        ",
	"X...X       ",
	"X....X      ",
	"X.....X     ",
	"X......X    ",
	"X.......X   ",
	"X........X  ",
	"X.........X ",
	"X......XXXXX",
	"X...X..X    ",
	"X..XX..X    ",
	"X.X  X..X   ",
	"XX   X..X   ",
	"X     X..X  ",
	"      X..X  ",
	"       XX   ",
};
#define CURSOR_W	12
#define CURSOR_H	((int) (sizeof CursorShape / sizeof CursorShape[0]))


/* surface affichée et pas entre ses lignes dans le framebuffer : interface ouverte = surface
 * de l'interface, ligne pour ligne ; sinon image ST (une ligne sur deux si lignes doublées) */
static SDL_Surface *ShownSurface (const SDL_Window *w, int *pRowPitch)
{
	if (s_bGuiActive)
	{
		*pRowPitch = BenchInfo_LinesHalved () ? w->screen_pitch / 2 : w->screen_pitch;
		return s_pGuiSurface;
	}
	*pRowPitch = w->screen_pitch;
	return w->surface;
}

static void CursorErase (void)
{
	SDL_Window *w = s_pScreenWindow;
	if (!s_bCursorDrawn || w == NULL || w->screen == NULL || w->surface == NULL)
		return;
	int pitch;
	SDL_Surface *s = ShownSurface (w, &pitch);
	for (int y = s_CursorY; y < s_CursorY + CURSOR_H && y < s->h; y++)
	{
		int n = s_CursorX + CURSOR_W <= s->w ? CURSOR_W : s->w - s_CursorX;
		memcpy (w->screen + y * pitch + s_CursorX * 4,
			(const Uint8 *) s->pixels + y * s->pitch + s_CursorX * 4, (size_t) n * 4);
	}
	s_bCursorDrawn = 0;
}

static void CursorDraw (void)
{
	SDL_Window *w = s_pScreenWindow;
	if (!s_bCursorShown || w == NULL || w->screen == NULL || w->surface == NULL)
		return;
	s_CursorX = s_MouseX;
	s_CursorY = s_MouseY;
	int pitch;
	SDL_Surface *s = ShownSurface (w, &pitch);
	/* lignes doublées à l'affichage (hors interface) : une ligne du curseur sur deux */
	int step = !s_bGuiActive && BenchInfo_LinesHalved () ? 2 : 1;
	for (int y = 0; y * step < CURSOR_H && s_CursorY + y < s->h; y++)
	{
		Uint32 *p = (Uint32 *) (w->screen + (s_CursorY + y) * pitch) + s_CursorX;
		for (int x = 0; x < CURSOR_W && s_CursorX + x < s->w; x++)
		{
			char c = CursorShape[y * step][x];
			if (c == 'X')
				p[x] = 0x000000;
			else if (c == '.')
				p[x] = 0xFFFFFF;
		}
	}
	s_bCursorDrawn = 1;
}

static void CursorMoved (void)
{
	if (s_bCursorShown)
	{
		CursorErase ();
		CursorDraw ();
	}
}

int SDL_ShowCursor (int toggle)
{
	if (toggle == SDL_QUERY)
		return s_bCursorShown ? SDL_ENABLE : SDL_DISABLE;
	int was = s_bCursorShown;
	s_bCursorShown = toggle == SDL_ENABLE;
	if (s_bCursorShown)
		CursorDraw ();
	else
		CursorErase ();

	/* interface refermée : retour à l'image ST */
	if (was && !s_bCursorShown && s_bGuiActive)
	{
		GuiEnd ();
		return toggle;
	}
	return toggle;
}

int SDL_NumJoysticks (void)				{ return 0; }
SDL_Joystick *SDL_JoystickOpen (int device_index)	{ (void) device_index; return NULL; }
void SDL_JoystickClose (SDL_Joystick *j)		{ (void) j; }
const char *SDL_JoystickName (SDL_Joystick *j)		{ (void) j; return ""; }
int SDL_JoystickNumAxes (SDL_Joystick *j)		{ (void) j; return 0; }
int SDL_JoystickNumButtons (SDL_Joystick *j)		{ (void) j; return 0; }
Sint16 SDL_JoystickGetAxis (SDL_Joystick *j, int axis)	{ (void) j; (void) axis; return 0; }
Uint8 SDL_JoystickGetButton (SDL_Joystick *j, int b)	{ (void) j; (void) b; return 0; }
Uint8 SDL_JoystickGetHat (SDL_Joystick *j, int hat)	{ (void) j; (void) hat; return SDL_HAT_CENTERED; }

/* --- événements ----------------------------------------------------------------------------
 * Un rapport de souris peut donner plusieurs événements SDL (déplacement, boutons, molette) :
 * petite file locale, remplie depuis la file du cœur 0. */

#define PENDING_MAX	64

static SDL_Event s_Pending[PENDING_MAX];
static int s_nPending, s_nPendingRead;

static void AddPending (const SDL_Event *e)
{
	/* déplacements successifs réunis : pendant qu'un bouton à répétition de sdlgui est tenu,
	 * rien ne lit cette file ; pleine, elle cachait le relâchement (défilement sans fin) */
	if (e->type == SDL_MOUSEMOTION && s_nPending > s_nPendingRead
	    && s_Pending[s_nPending - 1].type == SDL_MOUSEMOTION)
	{
		SDL_MouseMotionEvent *m = &s_Pending[s_nPending - 1].motion;
		int xrel = m->xrel + e->motion.xrel, yrel = m->yrel + e->motion.yrel;
		*m = e->motion;
		m->xrel = xrel;
		m->yrel = yrel;
		return;
	}
	if (s_nPending < PENDING_MAX)
		s_Pending[s_nPending++] = *e;
}

static void ConvertInput (const THostInput *in)
{
	SDL_Event e;
	memset (&e, 0, sizeof e);

	if (in->nType == HOST_INPUT_TEXT)
	{
		if (s_bTextInput)
		{
			e.type = SDL_TEXTINPUT;
			e.text.text[0] = (char) in->nCode;
			e.text.text[1] = '\0';
			AddPending (&e);
		}
		return;
	}

	if (in->nType == HOST_INPUT_KEYDOWN || in->nType == HOST_INPUT_KEYUP)
	{
		int down = in->nType == HOST_INPUT_KEYDOWN;
		SDL_Scancode sc = (SDL_Scancode) in->nCode;
		s_KeyboardState[sc] = (Uint8) down;
		e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
		e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
		e.key.keysym.scancode = sc;
		e.key.keysym.sym = KeyFromScancode (sc);
		e.key.keysym.mod = SDL_GetModState ();
		AddPending (&e);
		return;
	}

	/* souris ; lignes doublées à l'affichage : déplacement vertical divisé par deux, pour
	 * un mouvement aussi rapide dans les deux sens à l'écran */
	int dy = in->nDY;
	if (BenchInfo_LinesHalved () && !s_bGuiActive)
	{
		static int rest;
		dy += rest;
		rest = dy % 2;
		dy /= 2;
	}
	if (in->nDX != 0 || dy != 0)
	{
		s_MouseX += in->nDX;
		s_MouseY += dy;
		if (s_MouseX < 0) s_MouseX = 0;
		if (s_MouseY < 0) s_MouseY = 0;
		if (s_MouseX >= s_WindowW) s_MouseX = s_WindowW - 1;
		if (s_MouseY >= s_WindowH) s_MouseY = s_WindowH - 1;
		e.type = SDL_MOUSEMOTION;
		e.motion.state = s_MouseButtons;
		e.motion.x = s_MouseX;
		e.motion.y = s_MouseY;
		e.motion.xrel = in->nDX;
		e.motion.yrel = dy;
		AddPending (&e);
		CursorMoved ();
	}

	static const struct { Uint8 bit; Uint8 button; } Buttons[] =
		{ { 1 << 0, SDL_BUTTON_LEFT }, { 1 << 1, SDL_BUTTON_RIGHT }, { 1 << 2, SDL_BUTTON_MIDDLE } };
	for (unsigned i = 0; i < 3; i++)
	{
		Uint32 mask = SDL_BUTTON (Buttons[i].button);
		int down = (in->nButtons & Buttons[i].bit) != 0;
		if (down == ((s_MouseButtons & mask) != 0))
			continue;
		s_MouseButtons ^= mask;
		memset (&e, 0, sizeof e);
		e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
		e.button.button = Buttons[i].button;
		e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
		e.button.clicks = 1;
		e.button.x = s_MouseX;
		e.button.y = s_MouseY;
		AddPending (&e);
	}

	if (in->nWheel != 0)
	{
		memset (&e, 0, sizeof e);
		e.type = SDL_MOUSEWHEEL;
		e.wheel.y = in->nWheel;
		AddPending (&e);
	}
}

int SDL_PollEvent (SDL_Event *event)
{
	THostInput in;

	HOST_BEAT ("SDL_PollEvent");

	while (s_nPendingRead == s_nPending)
	{
		s_nPending = s_nPendingRead = 0;
		if (!HostInput_Pop (&in))
			return 0;
		ConvertInput (&in);
	}

	if (event)
		*event = s_Pending[s_nPendingRead];
	s_nPendingRead++;
	return 1;
}

/* lit les entrées en attente pour mettre à jour l'état du clavier et de la souris
 * (SDL_GetMouseState) ; les événements restent dans la file pour SDL_PollEvent.
 * sdlgui répète les objets SG_REPEAT (flèches, ascenseur du sélecteur de fichiers) tant
 * que SDL_GetMouseState voit le bouton enfoncé, après SDL_PumpEvents : sans cela, le
 * relâchement n'était jamais lu (boucle sans fin, vu sur le Pi le 2026-12-13). */
void SDL_PumpEvents (void)
{
	THostInput in;

	if (s_nPendingRead > 0)
	{
		memmove (s_Pending, s_Pending + s_nPendingRead,
			 (size_t) (s_nPending - s_nPendingRead) * sizeof s_Pending[0]);
		s_nPending -= s_nPendingRead;
		s_nPendingRead = 0;
	}
	/* une entrée donne au plus 5 événements (déplacement, 3 boutons, molette) */
	while (s_nPending <= PENDING_MAX - 8 && HostInput_Pop (&in))
		ConvertInput (&in);
}

/* attend 10 ms au plus (Hatari et sdlgui rappellent en boucle). Sans événement : type 0, car
 * les dialogues Joystick et Keyboard ne regardent pas le résultat et relisaient l'événement
 * précédent (relâchement d'une touche : toutes les touches suivantes défilaient) */
int SDL_WaitEvent (SDL_Event *event)
{
	for (int i = 0; i < 10; i++)
	{
		if (SDL_PollEvent (event))
			return 1;
		HostTime_DelayMs (1);
	}
	if (event)
		event->type = SDL_FIRSTEVENT;
	return 0;
}

/* --- audio : le rappel de Hatari est appelé par SdlFake_AudioPump ------------------------- */

#define PUMP_MAX_SAMPLES	4096

static SDL_AudioSpec s_AudioSpec;
static int s_bAudioOpen, s_bAudioPaused = 1;
static Sint16 s_AudioBuffer[PUMP_MAX_SAMPLES * 2];

int SDL_OpenAudio (SDL_AudioSpec *desired, SDL_AudioSpec *obtained)
{
	desired->format = AUDIO_S16SYS;
	desired->channels = 2;
	desired->silence = 0;
	desired->size = (Uint32) desired->samples * 4;
	s_AudioSpec = *desired;
	if (obtained)
		*obtained = *desired;
	s_bAudioOpen = 1;
	s_bAudioPaused = 1;
	return 0;
}

void SDL_CloseAudio (void)		{ s_bAudioOpen = 0; }
void SDL_PauseAudio (int pause_on)	{ s_bAudioPaused = pause_on; }

SDL_AudioDeviceID SDL_OpenAudioDevice (const char *device, int iscapture,
				       const SDL_AudioSpec *desired, SDL_AudioSpec *obtained,
				       int allowed_changes)
{
	(void) device; (void) iscapture; (void) allowed_changes;
	SDL_AudioSpec spec = *desired;
	if (SDL_OpenAudio (&spec, obtained) != 0)
		return 0;
	return 1;
}

void SDL_CloseAudioDevice (SDL_AudioDeviceID dev)		{ (void) dev; SDL_CloseAudio (); }
void SDL_PauseAudioDevice (SDL_AudioDeviceID dev, int pause_on)	{ (void) dev; SDL_PauseAudio (pause_on); }
void SDL_LockAudio (void)	{ }
void SDL_UnlockAudio (void)	{ }

int SdlFake_AudioFreq (void)
{
	return s_bAudioOpen && !s_bAudioPaused ? s_AudioSpec.freq : 0;
}

void SdlFake_AudioPump (int nSamples)
{
	if (!s_bAudioOpen || s_bAudioPaused || s_AudioSpec.callback == NULL)
		return;

	while (nSamples > 0)
	{
		int n = nSamples > PUMP_MAX_SAMPLES ? PUMP_MAX_SAMPLES : nSamples;
		s_AudioSpec.callback (s_AudioSpec.userdata, (Uint8 *) s_AudioBuffer, n * 4);
		HostAudio_Push (s_AudioBuffer, (unsigned) n);	/* vers la prise casque (cœur 0) */
		nSamples -= n;
	}
}

/* --- interface de Hatari en pleine résolution ----------------------------------------------
 * L'image ST n'a qu'une ligne par ligne ST (patch 0003), affichée sur les lignes paires du
 * framebuffer. sdlgui dessine normalement dans cette même surface : 270 lignes, petite
 * police 5x8. Ici, SDLGui_SetScreen (--wrap) lui donne à la place une surface de la hauteur
 * du framebuffer, copiée ligne pour ligne : Hatari choisit sa grande police 10x16.
 * Ouverture : premier SDLGui_SetScreen sur l'image ST (fond = image ST, lignes doublées) ;
 * fermeture : curseur caché (toutes les fenêtres de sdlgui l'affichent). Pendant ce temps,
 * l'émulation est en pause ; la souris est en coordonnées de l'interface. */

int __real_SDLGui_SetScreen (SDL_Surface *pScrn);
int __wrap_SDLGui_SetScreen (SDL_Surface *pScrn);
void __real_Screen_UpdateRects (SDL_Surface *screen, int numrects, SDL_Rect *rects);
void __wrap_Screen_UpdateRects (SDL_Surface *screen, int numrects, SDL_Rect *rects);
void __real_Screen_UpdateRect (SDL_Surface *screen, Sint32 x, Sint32 y, Sint32 w, Sint32 h);
void __wrap_Screen_UpdateRect (SDL_Surface *screen, Sint32 x, Sint32 y, Sint32 w, Sint32 h);

/* rectangles de la surface de l'interface → framebuffer, ligne pour ligne */
static void GuiCopy (const SDL_Rect *rects, int numrects)
{
	SDL_Window *w = s_pScreenWindow;
	SDL_Surface *g = s_pGuiSurface;
	int pitch = w->screen_pitch / 2;	/* pas réel du framebuffer (lignes doublées) */
	SDL_Rect all = { 0, 0, g->w, g->h };

	if (rects == NULL)
	{
		rects = &all;
		numrects = 1;
	}
	CursorErase ();
	for (int i = 0; i < numrects; i++)
	{
		SDL_Rect r = rects[i];
		if (r.w == 0 && r.h == 0)
			r = all;
		if (!ClipRect (g, &r))
			continue;
		for (int y = r.y; y < r.y + r.h; y++)
			memcpy (w->screen + y * pitch + r.x * 4,
				(const Uint8 *) g->pixels + y * g->pitch + r.x * 4, (size_t) r.w * 4);
	}
	CursorDraw ();
}

static SDL_Surface *GuiBegin (SDL_Surface *pScrn)
{
	SDL_Window *w = s_pScreenWindow;
	if (s_bGuiActive)
		return pScrn == w->surface ? s_pGuiSurface : pScrn;
	if (w == NULL || w->screen == NULL || pScrn != w->surface || !BenchInfo_LinesHalved ())
		return pScrn;

	SDL_Surface *s = w->surface;
	if (s_pGuiSurface == NULL || s_pGuiSurface->w != s->w || s_pGuiSurface->h != s->h * 2)
	{
		SDL_FreeSurface (s_pGuiSurface);
		s_pGuiSurface = SDL_CreateRGBSurface (0, s->w, s->h * 2, 32, s->format->Rmask,
						      s->format->Gmask, s->format->Bmask, 0);
		if (s_pGuiSurface == NULL)
			return pScrn;		/* repli : interface dans l'image ST */
	}

	/* fond : image ST, chaque ligne doublée */
	SDL_Surface *g = s_pGuiSurface;
	for (int y = 0; y < s->h; y++)
	{
		const Uint8 *src = (const Uint8 *) s->pixels + y * s->pitch;
		memcpy ((Uint8 *) g->pixels + 2 * y * g->pitch, src, (size_t) s->w * 4);
		memcpy ((Uint8 *) g->pixels + (2 * y + 1) * g->pitch, src, (size_t) s->w * 4);
	}

	CursorErase ();
	s_bGuiActive = 1;
	s_WindowH = g->h;
	s_MouseY *= 2;
	GuiCopy (NULL, 0);
	return g;
}

static void GuiEnd (void)
{
	SDL_Window *w = s_pScreenWindow;
	CursorErase ();
	s_bGuiActive = 0;
	s_WindowH = w->h;
	s_MouseY /= 2;
	if (w->screen == NULL || w->surface == NULL)
		return;

	MarkAll (STALE_IMAGE);
	SdlFake_Present ();
}

int __wrap_SDLGui_SetScreen (SDL_Surface *pScrn)
{
	VideoCore_Wait ();
	return __real_SDLGui_SetScreen (GuiBegin (pScrn));
}

/* interface ouverte : une demande sur l'image ST (Screen_UpdateRect (sdlscrn, ...) après
 * une alerte, dialogue Écran) réaffiche toute l'interface */
void __wrap_Screen_UpdateRects (SDL_Surface *screen, int numrects, SDL_Rect *rects)
{
	VideoCore_Wait ();
	if (!s_bGuiActive)
		__real_Screen_UpdateRects (screen, numrects, rects);
	else if (screen == s_pGuiSurface)
		GuiCopy (rects, numrects);
	else
		GuiCopy (NULL, 0);
}

void __wrap_Screen_UpdateRect (SDL_Surface *screen, Sint32 x, Sint32 y, Sint32 w, Sint32 h)
{
	VideoCore_Wait ();
	if (!s_bGuiActive)
	{
		__real_Screen_UpdateRect (screen, x, y, w, h);
		return;
	}
	SDL_Rect r = { x, y, w, h };
	__wrap_Screen_UpdateRects (screen, 1, &r);
}

