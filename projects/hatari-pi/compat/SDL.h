/*
 * SDL.h : faux SDL2 pour Hatari en bare metal (rpi-baremetal, projects/hatari-pi)
 *
 * Ne déclare que ce que Hatari v2.6.1 utilise (inventaire du 2026-12-13). Les
 * implémentations sont dans sdl_fake.c : surfaces en mémoire, pas de fenêtre, pas
 * d'événements, audio sans sortie pour l'instant.
 *
 * Les valeurs des constantes suivent SDL2 : SDL_SCANCODE_* = codes d'usage USB HID
 * (ceux que donne aussi le clavier USB de Circle), SDLK_* = caractère ASCII pour les
 * touches imprimables, sinon scancode | (1 << 30).
 */
#ifndef HATARI_PI_FAKE_SDL_H
#define HATARI_PI_FAKE_SDL_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- types de base ---------------------------------------------------------- */

typedef uint8_t  Uint8;
typedef int8_t   Sint8;
typedef uint16_t Uint16;
typedef int16_t  Sint16;
typedef uint32_t Uint32;
typedef int32_t  Sint32;
typedef uint64_t Uint64;
typedef int64_t  Sint64;

typedef enum { SDL_FALSE = 0, SDL_TRUE = 1 } SDL_bool;

#define SDL_LIL_ENDIAN	1234
#define SDL_BIG_ENDIAN	4321
#define SDL_BYTEORDER	SDL_LIL_ENDIAN

#define SDL_Swap16(x)	((Uint16) __builtin_bswap16 ((Uint16) (x)))
#define SDL_Swap32(x)	((Uint32) __builtin_bswap32 ((Uint32) (x)))
#define SDL_SwapLE16(x)	((Uint16) (x))
#define SDL_SwapLE32(x)	((Uint32) (x))
#define SDL_SwapBE16(x)	SDL_Swap16 (x)
#define SDL_SwapBE32(x)	SDL_Swap32 (x)

#define SDL_INIT_TIMER		0x0001u
#define SDL_INIT_AUDIO		0x0010u
#define SDL_INIT_VIDEO		0x0020u
#define SDL_INIT_JOYSTICK	0x0200u

#define SDL_QUERY	-1
#define SDL_DISABLE	0
#define SDL_ENABLE	1

int  SDL_Init (Uint32 flags);
int  SDL_InitSubSystem (Uint32 flags);
void SDL_QuitSubSystem (Uint32 flags);
Uint32 SDL_WasInit (Uint32 flags);
void SDL_Quit (void);
const char *SDL_GetError (void);
char *SDL_getenv (const char *name);

/* --- version ---------------------------------------------------------------- */

typedef struct SDL_version { Uint8 major, minor, patch; } SDL_version;
#define SDL_MAJOR_VERSION	2
#define SDL_MINOR_VERSION	0
#define SDL_PATCHLEVEL		0
#define SDL_VERSION(x)	do { (x)->major = 2; (x)->minor = 0; (x)->patch = 0; } while (0)

/* --- temps ------------------------------------------------------------------ */

Uint32 SDL_GetTicks (void);
void   SDL_Delay (Uint32 ms);

/* --- surfaces ---------------------------------------------------------------- */

typedef struct SDL_Color { Uint8 r, g, b, a; } SDL_Color;

typedef struct SDL_Palette
{
	int ncolors;
	SDL_Color *colors;
	Uint32 version;
	int refcount;
} SDL_Palette;

typedef struct SDL_PixelFormat
{
	Uint32 format;
	SDL_Palette *palette;
	Uint8 BitsPerPixel;
	Uint8 BytesPerPixel;
	Uint32 Rmask, Gmask, Bmask, Amask;
	Uint8 Rloss, Gloss, Bloss, Aloss;
	Uint8 Rshift, Gshift, Bshift, Ashift;
} SDL_PixelFormat;

typedef struct SDL_Rect { int x, y, w, h; } SDL_Rect;

typedef struct SDL_Surface
{
	Uint32 flags;
	SDL_PixelFormat *format;
	int w, h;
	int pitch;
	void *pixels;
	void *userdata;
	int locked;
	SDL_Rect clip_rect;
	int refcount;
	/* faux SDL */
	int has_colorkey;
	Uint32 colorkey;
	int owns_pixels;
} SDL_Surface;

#define SDL_SWSURFACE	0
#define SDL_RLEACCEL	0x00000002
#define SDL_MUSTLOCK(s)	0

#define SDL_PIXELFORMAT_UNKNOWN	0
#define SDL_PIXELFORMAT_INDEX8	0x13000801u
#define SDL_PIXELFORMAT_RGB565	0x15151002u
#define SDL_PIXELFORMAT_RGB888	0x16161804u

SDL_Surface *SDL_CreateRGBSurface (Uint32 flags, int width, int height, int depth,
				   Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask);
SDL_Surface *SDL_CreateRGBSurfaceFrom (void *pixels, int width, int height, int depth,
				       int pitch, Uint32 Rmask, Uint32 Gmask, Uint32 Bmask,
				       Uint32 Amask);
void   SDL_FreeSurface (SDL_Surface *surface);
int    SDL_LockSurface (SDL_Surface *surface);
void   SDL_UnlockSurface (SDL_Surface *surface);
int    SDL_FillRect (SDL_Surface *dst, const SDL_Rect *rect, Uint32 color);
Uint32 SDL_MapRGB (const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b);
int    SDL_UpperBlit (SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst,
		      SDL_Rect *dstrect);
#define SDL_BlitSurface	SDL_UpperBlit
int    SDL_SetColorKey (SDL_Surface *surface, int flag, Uint32 key);
int    SDL_SetPaletteColors (SDL_Palette *palette, const SDL_Color *colors,
			     int firstcolor, int ncolors);

typedef struct SDL_RWops SDL_RWops;
SDL_RWops   *SDL_RWFromFile (const char *file, const char *mode);
SDL_Surface *SDL_LoadBMP_RW (SDL_RWops *src, int freesrc);
int          SDL_SaveBMP_RW (SDL_Surface *surface, SDL_RWops *dst, int freedst);
#define SDL_LoadBMP(file)	SDL_LoadBMP_RW (SDL_RWFromFile (file, "rb"), 1)
#define SDL_SaveBMP(s, file)	SDL_SaveBMP_RW (s, SDL_RWFromFile (file, "wb"), 1)

/* --- fenêtre et rendu --------------------------------------------------------- */

typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture SDL_Texture;

typedef struct SDL_DisplayMode
{
	Uint32 format;
	int w, h;
	int refresh_rate;
	void *driverdata;
} SDL_DisplayMode;

typedef struct SDL_RendererInfo
{
	const char *name;
	Uint32 flags;
	Uint32 num_texture_formats;
	Uint32 texture_formats[16];
	int max_texture_width;
	int max_texture_height;
} SDL_RendererInfo;

#define SDL_WINDOWPOS_UNDEFINED		0x1FFF0000u
#define SDL_WINDOW_FULLSCREEN		0x00000001u
#define SDL_WINDOW_HIDDEN		0x00000008u
#define SDL_WINDOW_BORDERLESS		0x00000010u
#define SDL_WINDOW_RESIZABLE		0x00000020u
#define SDL_WINDOW_MAXIMIZED		0x00000080u
#define SDL_WINDOW_INPUT_GRABBED	0x00000100u
#define SDL_WINDOW_FULLSCREEN_DESKTOP	(SDL_WINDOW_FULLSCREEN | 0x00001000u)

#define SDL_RENDERER_SOFTWARE		0x00000001u
#define SDL_TEXTUREACCESS_STREAMING	1

SDL_Window  *SDL_CreateWindow (const char *title, int x, int y, int w, int h, Uint32 flags);
void         SDL_DestroyWindow (SDL_Window *window);
SDL_Surface *SDL_GetWindowSurface (SDL_Window *window);
int          SDL_UpdateWindowSurfaceRects (SDL_Window *window, const SDL_Rect *rects,
					   int numrects);
void         SDL_GetWindowSize (SDL_Window *window, int *w, int *h);
void         SDL_SetWindowSize (SDL_Window *window, int w, int h);
void         SDL_SetWindowTitle (SDL_Window *window, const char *title);
void         SDL_SetWindowIcon (SDL_Window *window, SDL_Surface *icon);
void         SDL_MinimizeWindow (SDL_Window *window);
Uint32       SDL_GetWindowFlags (SDL_Window *window);
int          SDL_GetDesktopDisplayMode (int displayIndex, SDL_DisplayMode *mode);

SDL_Renderer *SDL_CreateRenderer (SDL_Window *window, int index, Uint32 flags);
void          SDL_DestroyRenderer (SDL_Renderer *renderer);
int           SDL_GetRendererInfo (SDL_Renderer *renderer, SDL_RendererInfo *info);
int           SDL_RenderSetLogicalSize (SDL_Renderer *renderer, int w, int h);
int           SDL_RenderSetScale (SDL_Renderer *renderer, float scaleX, float scaleY);
int           SDL_SetRenderDrawColor (SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b,
				      Uint8 a);
int           SDL_RenderClear (SDL_Renderer *renderer);
int           SDL_RenderCopy (SDL_Renderer *renderer, SDL_Texture *texture,
			      const SDL_Rect *srcrect, const SDL_Rect *dstrect);
void          SDL_RenderPresent (SDL_Renderer *renderer);
SDL_Texture  *SDL_CreateTexture (SDL_Renderer *renderer, Uint32 format, int access,
				 int w, int h);
void          SDL_DestroyTexture (SDL_Texture *texture);
int           SDL_UpdateTexture (SDL_Texture *texture, const SDL_Rect *rect,
				 const void *pixels, int pitch);

typedef enum
{
	SDL_HINT_DEFAULT,
	SDL_HINT_NORMAL,
	SDL_HINT_OVERRIDE
} SDL_HintPriority;

#define SDL_HINT_RENDER_SCALE_QUALITY		"SDL_RENDER_SCALE_QUALITY"
#define SDL_HINT_RENDER_VSYNC			"SDL_RENDER_VSYNC"
#define SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4	"SDL_WINDOWS_NO_CLOSE_ON_ALT_F4"
SDL_bool SDL_SetHintWithPriority (const char *name, const char *value,
				  SDL_HintPriority priority);

/* gestionnaire de fenêtres : jamais disponible */
typedef struct SDL_SysWMinfo { SDL_version version; int subsystem; } SDL_SysWMinfo;
SDL_bool SDL_GetWindowWMInfo (SDL_Window *window, SDL_SysWMinfo *info);

/* --- clavier ------------------------------------------------------------------ */

typedef enum
{
	SDL_SCANCODE_UNKNOWN = 0,

	SDL_SCANCODE_A = 4, SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D, SDL_SCANCODE_E,
	SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_I, SDL_SCANCODE_J,
	SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_M, SDL_SCANCODE_N, SDL_SCANCODE_O,
	SDL_SCANCODE_P, SDL_SCANCODE_Q, SDL_SCANCODE_R, SDL_SCANCODE_S, SDL_SCANCODE_T,
	SDL_SCANCODE_U, SDL_SCANCODE_V, SDL_SCANCODE_W, SDL_SCANCODE_X, SDL_SCANCODE_Y,
	SDL_SCANCODE_Z,					/* 29 */

	SDL_SCANCODE_1 = 30, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5,
	SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0,	/* 39 */

	SDL_SCANCODE_RETURN = 40,
	SDL_SCANCODE_ESCAPE = 41,
	SDL_SCANCODE_BACKSPACE = 42,
	SDL_SCANCODE_TAB = 43,
	SDL_SCANCODE_SPACE = 44,
	SDL_SCANCODE_MINUS = 45,
	SDL_SCANCODE_EQUALS = 46,
	SDL_SCANCODE_LEFTBRACKET = 47,
	SDL_SCANCODE_RIGHTBRACKET = 48,
	SDL_SCANCODE_BACKSLASH = 49,
	SDL_SCANCODE_NONUSHASH = 50,
	SDL_SCANCODE_SEMICOLON = 51,
	SDL_SCANCODE_APOSTROPHE = 52,
	SDL_SCANCODE_GRAVE = 53,
	SDL_SCANCODE_COMMA = 54,
	SDL_SCANCODE_PERIOD = 55,
	SDL_SCANCODE_SLASH = 56,
	SDL_SCANCODE_CAPSLOCK = 57,

	SDL_SCANCODE_F1 = 58, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4,
	SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
	SDL_SCANCODE_F9, SDL_SCANCODE_F10, SDL_SCANCODE_F11, SDL_SCANCODE_F12,	/* 69 */

	SDL_SCANCODE_PRINTSCREEN = 70,
	SDL_SCANCODE_SCROLLLOCK = 71,
	SDL_SCANCODE_PAUSE = 72,
	SDL_SCANCODE_INSERT = 73,
	SDL_SCANCODE_HOME = 74,
	SDL_SCANCODE_PAGEUP = 75,
	SDL_SCANCODE_DELETE = 76,
	SDL_SCANCODE_END = 77,
	SDL_SCANCODE_PAGEDOWN = 78,
	SDL_SCANCODE_RIGHT = 79,
	SDL_SCANCODE_LEFT = 80,
	SDL_SCANCODE_DOWN = 81,
	SDL_SCANCODE_UP = 82,

	SDL_SCANCODE_NUMLOCKCLEAR = 83,
	SDL_SCANCODE_KP_DIVIDE = 84,
	SDL_SCANCODE_KP_MULTIPLY = 85,
	SDL_SCANCODE_KP_MINUS = 86,
	SDL_SCANCODE_KP_PLUS = 87,
	SDL_SCANCODE_KP_ENTER = 88,
	SDL_SCANCODE_KP_1 = 89, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3, SDL_SCANCODE_KP_4,
	SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8,
	SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_0,		/* 98 */
	SDL_SCANCODE_KP_PERIOD = 99,

	SDL_SCANCODE_NONUSBACKSLASH = 100,
	SDL_SCANCODE_APPLICATION = 101,
	SDL_SCANCODE_POWER = 102,
	SDL_SCANCODE_KP_EQUALS = 103,
	SDL_SCANCODE_F13 = 104, SDL_SCANCODE_F14,
	SDL_SCANCODE_HELP = 117,
	SDL_SCANCODE_UNDO = 122,
	SDL_SCANCODE_KP_COMMA = 133,
	SDL_SCANCODE_CLEAR = 156,
	SDL_SCANCODE_RETURN2 = 158,

	SDL_SCANCODE_KP_LEFTPAREN = 182,
	SDL_SCANCODE_KP_RIGHTPAREN = 183,
	SDL_SCANCODE_KP_LEFTBRACE = 184,
	SDL_SCANCODE_KP_RIGHTBRACE = 185,
	SDL_SCANCODE_KP_TAB = 186,
	SDL_SCANCODE_KP_BACKSPACE = 187,
	SDL_SCANCODE_KP_COLON = 203,
	SDL_SCANCODE_KP_HASH = 204,
	SDL_SCANCODE_KP_SPACE = 205,
	SDL_SCANCODE_KP_CLEAR = 216,

	SDL_SCANCODE_LCTRL = 224,
	SDL_SCANCODE_LSHIFT = 225,
	SDL_SCANCODE_LALT = 226,
	SDL_SCANCODE_LGUI = 227,
	SDL_SCANCODE_RCTRL = 228,
	SDL_SCANCODE_RSHIFT = 229,
	SDL_SCANCODE_RALT = 230,
	SDL_SCANCODE_RGUI = 231,
	SDL_SCANCODE_MODE = 257,

	SDL_NUM_SCANCODES = 512
} SDL_Scancode;

typedef Sint32 SDL_Keycode;

#define SDLK_SCANCODE_MASK		(1 << 30)
#define SDL_SCANCODE_TO_KEYCODE(X)	((X) | SDLK_SCANCODE_MASK)

enum
{
	SDLK_UNKNOWN = 0,
	SDLK_RETURN = '\r',
	SDLK_ESCAPE = '\x1B',
	SDLK_BACKSPACE = '\b',
	SDLK_TAB = '\t',
	SDLK_SPACE = ' ',
	SDLK_EXCLAIM = '!',
	SDLK_QUOTEDBL = '"',
	SDLK_HASH = '#',
	SDLK_DOLLAR = '$',
	SDLK_AMPERSAND = '&',
	SDLK_QUOTE = '\'',
	SDLK_LEFTPAREN = '(',
	SDLK_RIGHTPAREN = ')',
	SDLK_ASTERISK = '*',
	SDLK_PLUS = '+',
	SDLK_COMMA = ',',
	SDLK_MINUS = '-',
	SDLK_PERIOD = '.',
	SDLK_SLASH = '/',
	SDLK_0 = '0', SDLK_1, SDLK_2, SDLK_3, SDLK_4, SDLK_5, SDLK_6, SDLK_7, SDLK_8, SDLK_9,
	SDLK_COLON = ':',
	SDLK_SEMICOLON = ';',
	SDLK_LESS = '<',
	SDLK_EQUALS = '=',
	SDLK_GREATER = '>',
	SDLK_QUESTION = '?',
	SDLK_AT = '@',
	SDLK_LEFTBRACKET = '[',
	SDLK_BACKSLASH = '\\',
	SDLK_RIGHTBRACKET = ']',
	SDLK_CARET = '^',
	SDLK_UNDERSCORE = '_',
	SDLK_BACKQUOTE = '`',
	SDLK_a = 'a', SDLK_b, SDLK_c, SDLK_d, SDLK_e, SDLK_f, SDLK_g, SDLK_h, SDLK_i, SDLK_j,
	SDLK_k, SDLK_l, SDLK_m, SDLK_n, SDLK_o, SDLK_p, SDLK_q, SDLK_r, SDLK_s, SDLK_t,
	SDLK_u, SDLK_v, SDLK_w, SDLK_x, SDLK_y, SDLK_z,
	SDLK_DELETE = '\x7F',

	SDLK_CAPSLOCK = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_CAPSLOCK),
	SDLK_F1 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F1),
	SDLK_F2 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F2),
	SDLK_F3 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F3),
	SDLK_F4 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F4),
	SDLK_F5 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F5),
	SDLK_F6 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F6),
	SDLK_F7 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F7),
	SDLK_F8 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F8),
	SDLK_F9 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F9),
	SDLK_F10 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F10),
	SDLK_F11 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F11),
	SDLK_F12 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F12),
	SDLK_F13 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_F13),
	SDLK_PRINTSCREEN = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_PRINTSCREEN),
	SDLK_SCROLLLOCK = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_SCROLLLOCK),
	SDLK_PAUSE = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_PAUSE),
	SDLK_INSERT = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_INSERT),
	SDLK_HOME = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_HOME),
	SDLK_PAGEUP = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_PAGEUP),
	SDLK_END = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_END),
	SDLK_PAGEDOWN = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_PAGEDOWN),
	SDLK_RIGHT = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_RIGHT),
	SDLK_LEFT = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_LEFT),
	SDLK_DOWN = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_DOWN),
	SDLK_UP = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_UP),
	SDLK_NUMLOCKCLEAR = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_NUMLOCKCLEAR),
	SDLK_KP_DIVIDE = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_DIVIDE),
	SDLK_KP_MULTIPLY = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_MULTIPLY),
	SDLK_KP_MINUS = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_MINUS),
	SDLK_KP_PLUS = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_PLUS),
	SDLK_KP_ENTER = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_ENTER),
	SDLK_KP_1 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_1),
	SDLK_KP_2 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_2),
	SDLK_KP_3 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_3),
	SDLK_KP_4 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_4),
	SDLK_KP_5 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_5),
	SDLK_KP_6 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_6),
	SDLK_KP_7 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_7),
	SDLK_KP_8 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_8),
	SDLK_KP_9 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_9),
	SDLK_KP_0 = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_0),
	SDLK_KP_PERIOD = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_PERIOD),
	SDLK_KP_EQUALS = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_EQUALS),
	SDLK_KP_LEFTPAREN = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_LEFTPAREN),
	SDLK_KP_RIGHTPAREN = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_KP_RIGHTPAREN),
	SDLK_HELP = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_HELP),
	SDLK_UNDO = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_UNDO),
	SDLK_CLEAR = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_CLEAR),
	SDLK_LCTRL = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_LCTRL),
	SDLK_LSHIFT = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_LSHIFT),
	SDLK_LALT = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_LALT),
	SDLK_LGUI = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_LGUI),
	SDLK_RCTRL = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_RCTRL),
	SDLK_RSHIFT = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_RSHIFT),
	SDLK_RALT = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_RALT),
	SDLK_RGUI = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_RGUI),
	SDLK_MODE = SDL_SCANCODE_TO_KEYCODE (SDL_SCANCODE_MODE)
};

typedef enum
{
	KMOD_NONE = 0x0000,
	KMOD_LSHIFT = 0x0001,
	KMOD_RSHIFT = 0x0002,
	KMOD_LCTRL = 0x0040,
	KMOD_RCTRL = 0x0080,
	KMOD_LALT = 0x0100,
	KMOD_RALT = 0x0200,
	KMOD_LGUI = 0x0400,
	KMOD_RGUI = 0x0800,
	KMOD_NUM = 0x1000,
	KMOD_CAPS = 0x2000,
	KMOD_MODE = 0x4000
} SDL_Keymod;

#define KMOD_CTRL	(KMOD_LCTRL | KMOD_RCTRL)
#define KMOD_SHIFT	(KMOD_LSHIFT | KMOD_RSHIFT)
#define KMOD_ALT	(KMOD_LALT | KMOD_RALT)
#define KMOD_GUI	(KMOD_LGUI | KMOD_RGUI)

typedef struct SDL_Keysym
{
	SDL_Scancode scancode;
	SDL_Keycode sym;
	Uint16 mod;
	Uint32 unused;
} SDL_Keysym;

SDL_Keymod    SDL_GetModState (void);
const Uint8  *SDL_GetKeyboardState (int *numkeys);
const char   *SDL_GetKeyName (SDL_Keycode key);
SDL_Keycode   SDL_GetKeyFromName (const char *name);
SDL_Scancode  SDL_GetScancodeFromKey (SDL_Keycode key);
void          SDL_StartTextInput (void);
void          SDL_StopTextInput (void);
void          SDL_SetTextInputRect (const SDL_Rect *rect);

/* --- souris ------------------------------------------------------------------- */

#define SDL_BUTTON(X)		(1 << ((X) - 1))
#define SDL_BUTTON_LEFT		1
#define SDL_BUTTON_MIDDLE	2
#define SDL_BUTTON_RIGHT	3

Uint32 SDL_GetMouseState (int *x, int *y);
int    SDL_SetRelativeMouseMode (SDL_bool enabled);
SDL_bool SDL_GetRelativeMouseMode (void);
void   SDL_WarpMouseInWindow (SDL_Window *window, int x, int y);
int    SDL_ShowCursor (int toggle);

/* --- manettes ------------------------------------------------------------------ */

typedef struct _SDL_Joystick SDL_Joystick;

#define SDL_HAT_CENTERED	0x00
#define SDL_HAT_UP		0x01
#define SDL_HAT_RIGHT		0x02
#define SDL_HAT_DOWN		0x04
#define SDL_HAT_LEFT		0x08

int           SDL_NumJoysticks (void);
SDL_Joystick *SDL_JoystickOpen (int device_index);
void          SDL_JoystickClose (SDL_Joystick *joystick);
const char   *SDL_JoystickName (SDL_Joystick *joystick);
int           SDL_JoystickNumAxes (SDL_Joystick *joystick);
int           SDL_JoystickNumButtons (SDL_Joystick *joystick);
Sint16        SDL_JoystickGetAxis (SDL_Joystick *joystick, int axis);
Uint8         SDL_JoystickGetButton (SDL_Joystick *joystick, int button);
Uint8         SDL_JoystickGetHat (SDL_Joystick *joystick, int hat);

/* --- événements ----------------------------------------------------------------- */

typedef enum
{
	SDL_FIRSTEVENT = 0,
	SDL_QUIT = 0x100,
	SDL_WINDOWEVENT = 0x200,
	SDL_SYSWMEVENT,
	SDL_KEYDOWN = 0x300,
	SDL_KEYUP,
	SDL_TEXTEDITING,
	SDL_TEXTINPUT,
	SDL_KEYMAPCHANGED,
	SDL_MOUSEMOTION = 0x400,
	SDL_MOUSEBUTTONDOWN,
	SDL_MOUSEBUTTONUP,
	SDL_MOUSEWHEEL,
	SDL_JOYAXISMOTION = 0x600,
	SDL_JOYBALLMOTION,
	SDL_JOYHATMOTION,
	SDL_JOYBUTTONDOWN,
	SDL_JOYBUTTONUP,
	SDL_USEREVENT = 0x8000
} SDL_EventType;

typedef enum
{
	SDL_WINDOWEVENT_NONE,
	SDL_WINDOWEVENT_SHOWN,
	SDL_WINDOWEVENT_HIDDEN,
	SDL_WINDOWEVENT_EXPOSED,
	SDL_WINDOWEVENT_MOVED,
	SDL_WINDOWEVENT_RESIZED,
	SDL_WINDOWEVENT_SIZE_CHANGED,
	SDL_WINDOWEVENT_MINIMIZED,
	SDL_WINDOWEVENT_MAXIMIZED,
	SDL_WINDOWEVENT_RESTORED,
	SDL_WINDOWEVENT_ENTER,
	SDL_WINDOWEVENT_LEAVE,
	SDL_WINDOWEVENT_FOCUS_GAINED,
	SDL_WINDOWEVENT_FOCUS_LOST,
	SDL_WINDOWEVENT_CLOSE
} SDL_WindowEventID;

#define SDL_RELEASED	0
#define SDL_PRESSED	1

typedef struct SDL_KeyboardEvent
{
	Uint32 type, timestamp, windowID;
	Uint8 state, repeat, padding2, padding3;
	SDL_Keysym keysym;
} SDL_KeyboardEvent;

typedef struct SDL_MouseMotionEvent
{
	Uint32 type, timestamp, windowID, which, state;
	Sint32 x, y, xrel, yrel;
} SDL_MouseMotionEvent;

typedef struct SDL_MouseButtonEvent
{
	Uint32 type, timestamp, windowID, which;
	Uint8 button, state, clicks, padding1;
	Sint32 x, y;
} SDL_MouseButtonEvent;

typedef struct SDL_MouseWheelEvent
{
	Uint32 type, timestamp, windowID, which;
	Sint32 x, y;
	Uint32 direction;
} SDL_MouseWheelEvent;

typedef struct SDL_JoyAxisEvent
{
	Uint32 type, timestamp;
	Sint32 which;
	Uint8 axis, padding1, padding2, padding3;
	Sint16 value;
} SDL_JoyAxisEvent;

typedef struct SDL_JoyButtonEvent
{
	Uint32 type, timestamp;
	Sint32 which;
	Uint8 button, state;
} SDL_JoyButtonEvent;

typedef struct SDL_JoyHatEvent
{
	Uint32 type, timestamp;
	Sint32 which;
	Uint8 hat, value;
} SDL_JoyHatEvent;

typedef struct SDL_WindowEvent
{
	Uint32 type, timestamp, windowID;
	Uint8 event, padding1, padding2, padding3;
	Sint32 data1, data2;
} SDL_WindowEvent;

typedef struct SDL_TextInputEvent
{
	Uint32 type, timestamp, windowID;
	char text[32];
} SDL_TextInputEvent;

typedef union SDL_Event
{
	Uint32 type;
	SDL_KeyboardEvent key;
	SDL_MouseMotionEvent motion;
	SDL_MouseButtonEvent button;
	SDL_MouseWheelEvent wheel;
	SDL_JoyAxisEvent jaxis;
	SDL_JoyButtonEvent jbutton;
	SDL_JoyHatEvent jhat;
	SDL_WindowEvent window;
	SDL_TextInputEvent text;
	Uint8 padding[56];
} SDL_Event;

int  SDL_PollEvent (SDL_Event *event);
int  SDL_WaitEvent (SDL_Event *event);
void SDL_PumpEvents (void);

/* --- audio ------------------------------------------------------------------- */

typedef Uint16 SDL_AudioFormat;
#define AUDIO_S16LSB	0x8010
#define AUDIO_S16SYS	AUDIO_S16LSB

typedef void (*SDL_AudioCallback) (void *userdata, Uint8 *stream, int len);

typedef struct SDL_AudioSpec
{
	int freq;
	SDL_AudioFormat format;
	Uint8 channels;
	Uint8 silence;
	Uint16 samples;
	Uint16 padding;
	Uint32 size;
	SDL_AudioCallback callback;
	void *userdata;
} SDL_AudioSpec;

typedef Uint32 SDL_AudioDeviceID;

int  SDL_OpenAudio (SDL_AudioSpec *desired, SDL_AudioSpec *obtained);
void SDL_CloseAudio (void);
void SDL_PauseAudio (int pause_on);
SDL_AudioDeviceID SDL_OpenAudioDevice (const char *device, int iscapture,
				       const SDL_AudioSpec *desired, SDL_AudioSpec *obtained,
				       int allowed_changes);
void SDL_CloseAudioDevice (SDL_AudioDeviceID dev);
void SDL_PauseAudioDevice (SDL_AudioDeviceID dev, int pause_on);
void SDL_LockAudio (void);
void SDL_UnlockAudio (void);

#ifdef __cplusplus
}
#endif

#endif
