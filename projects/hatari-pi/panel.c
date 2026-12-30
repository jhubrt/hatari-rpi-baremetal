/*
 * panel.c : barre d'état de Hatari dessinée en panneau vertical, à droite de l'image ST
 *
 * L'image ST (832 pixels) est centrée dans le framebuffer (960x540, lignes doublées) : il
 * reste une bande de 64 pixels de chaque côté. Quand la barre d'état est demandée dans
 * Hatari (ConfigureParams.Screen.bShowStatusbar), elle n'est plus placée sous l'image
 * (patch 0003) : --wrap=Statusbar_Update la remplace par ce panneau. L'image est alors
 * collée à gauche (SdlFake_SetPanelMode) et le panneau occupe la bande de droite de
 * 128 pixels, en pleine résolution : 12 colonnes de la grande police de Hatari (10x16).
 * L'état vient de Hatari (patch 0004 : voyants, message en cours, manettes).
 * Sinon, Hatari fait comme d'habitude (voyant des lecteurs en surimpression).
 *
 * Disposition (choisie avec l'utilisateur, 2026-12-13) :
 *   A / B / HD + voyant, suivi de « * » si tout n'est pas enregistré, FS (images sautées, >> avance rapide), BLT (activité du blitter),
 *   REC, JOY ; texte du contrôleur de disquette ; message (infos machine par défaut,
 *   messages temporaires de Hatari), coupé en mots.
 */
#include "main.h"
#include "configuration.h"
#include "statusbar.h"
#include "fdc.h"
#include "blitter.h"
#include "video.h"
#include "avi_record.h"
#include "wavFormat.h"
#include "ymFormat.h"
#include "font10x16.h"
#include <string.h>
#include "hostglue.h"
#include <stdio.h>

int BenchInfo_LinesHalved (void);	/* benchinfo.c */
void SdlFake_PanelArea (int *pW, int *pH, unsigned *pGeneration);
void SdlFake_PanelChanged (const Uint32 *pPixels, int nStride, int nW, int nH);
void SdlFake_Present (void);
void SdlFake_SetPanelMode (int bPanel);

SDL_Rect *__real_Statusbar_Update (SDL_Surface *surf, bool do_update);
SDL_Rect *__wrap_Statusbar_Update (SDL_Surface *surf, bool do_update);

#define PANEL_MAX_W	128
#define PANEL_MAX_H	640
#define FONT_W		10
#define FONT_H		16
#define LINE_H		18		/* 16 + 2 pixels d'interligne */
#define MARGIN		4
#define COLS		12		/* (128 - 2 * MARGIN) / 10 */
#define MSG_MAX		200

#define COLOR_BG	0xC0C0C0
#define COLOR_TEXT	0x000000
#define COLOR_RULE	0x808080
#define COLOR_LED_OFF	0x404040
#define COLOR_LED_ON	0x00C000
#define COLOR_LED_BUSY	0x00FF00
#define COLOR_REC_OFF	0x400000
#define COLOR_REC_ON	0xE00000
#define COLOR_BLT_OFF	0x404040
#define COLOR_BLT_ON	0xE0E000

/* tout ce qui est affiché : on ne redessine que si cela change */
typedef struct
{
	int leds[3];
	int unsaved;			/* à enregistrer (bit 0 = A, 1 = B, 2 = disque dur) */
	int hd_seconds;			/* avant l'écriture du disque dur, 0 : en cours */
	int frameskips, fastforward;
	int speed;			/* % d'un vrai ST (avance rapide seulement) */
	int host_mhz, host_temp;	/* fréquence ARM mesurée, température du processeur */
	int blitter;			/* 0 à 100 % */
	int recording;
	char joy[JOYSTICK_COUNT + 1];
	char fdc[32];
	char msg[MSG_MAX];
} TPanelState;

static TPanelState s_Shown;
static unsigned s_nShownGeneration = ~0u;
static int s_bShownValid;
static int s_bPanelOn;			/* panneau affiché (sinon bande noire) */

static Uint32 s_Pixels[PANEL_MAX_H][PANEL_MAX_W];
static int s_W, s_H;

static void Fill (int x, int y, int w, int h, Uint32 color)
{
	for (int j = y; j < y + h && j < s_H; j++)
		for (int i = x; i < x + w && i < s_W; i++)
			s_Pixels[j][i] = color;
}

static void Char (int x, int y, unsigned char c, Uint32 color)
{
	int cx = (c % 16) * FONT_W, cy = (c / 16) * FONT_H;
	for (int r = 0; r < FONT_H; r++)
	{
		for (int k = 0; k < FONT_W; k++)
		{
			int bx = cx + k;
			if (font10x16_bits[(cy + r) * (font10x16_width / 8) + bx / 8] & (1 << (bx % 8)))
			{
				if (x + k < s_W && y + r < s_H)
					s_Pixels[y + r][x + k] = color;
			}
		}
	}
}

static void Text (int col, int line, const char *s, int n)
{
	for (int i = 0; i < n && s[i] && col + i < COLS; i++)
	{
		unsigned char c = (unsigned char) s[i];
		if (c >= 128)
			c = '?';		/* police latin-1 ; textes UTF-8 non convertis */
		Char (MARGIN + (col + i) * FONT_W, line * LINE_H + 1, c, COLOR_TEXT);
	}
}

static void Led (int line, Uint32 color)
{
	Fill (MARGIN + 4 * FONT_W, line * LINE_H + 3, 3 * FONT_W, FONT_H - 4, color);
}

static void Rule (int line)
{
	Fill (MARGIN, line * LINE_H + LINE_H / 2, s_W - 2 * MARGIN, 1, COLOR_RULE);
}

/* texte coupé en mots sur COLS colonnes, à partir de la ligne 'line' ; renvoie la ligne
 * suivante */
static int Wrap (int line, const char *s)
{
	int max_lines = s_H / LINE_H - 3;	/* 3 dernières lignes : fréquence, température */
	while (*s && line < max_lines)
	{
		while (*s == ' ')
			s++;
		int n = (int) strlen (s);
		if (n > COLS)
		{
			n = COLS;
			int cut = n;
			while (cut > 0 && s[cut] != ' ' && s[cut - 1] != ',')
				cut--;
			if (cut > 0)
				n = cut;
		}
		Text (0, line++, s, n);
		s += n;
	}
	return line;
}

static void Draw (const TPanelState *st)
{
	static const char *const LedNames[3] = { "A", "B", "HD" };
	static const Uint32 LedColors[] = { COLOR_LED_OFF, COLOR_LED_ON, COLOR_LED_BUSY };
	char buf[16];
	int line = 0;

	Fill (0, 0, s_W, s_H, COLOR_BG);

	for (int i = 0; i < 3; i++)
	{
		Text (0, line, LedNames[i], 2);
		/* « * » : modifications pas encore enregistrées (disquette : F12 ; disque dur :
		 * écrites 20 s après la dernière, avec le compte à rebours) */
		if (st->unsaved >> i & 1)
		{
			if (i == 2 && st->hd_seconds > 0)
				snprintf (buf, sizeof buf, "*%d", st->hd_seconds);
			else
				strcpy (buf, "*");
			Text (8, line, buf, COLS - 8);
		}
		Led (line++, LedColors[st->leds[i] < 3 ? st->leds[i] : 1]);
	}

	buf[0] = 'F'; buf[1] = 'S'; buf[2] = ' ';
	buf[3] = st->frameskips < 10 ? '0' + st->frameskips : 'X';
	if (st->fastforward)
		snprintf (buf + 4, sizeof buf - 4, " >>%4d%%", st->speed);
	else
		buf[4] = '\0';
	Text (0, line++, buf, COLS);

	Text (0, line, "BLT", 3);
	int bar = 3 * FONT_W * st->blitter / 100;
	Fill (MARGIN + 4 * FONT_W, line * LINE_H + 3, 3 * FONT_W, FONT_H - 4, COLOR_BLT_OFF);
	Fill (MARGIN + 4 * FONT_W, line * LINE_H + 3, bar, FONT_H - 4, COLOR_BLT_ON);
	line++;

	Text (0, line, "REC", 3);
	Led (line++, st->recording ? COLOR_REC_ON : COLOR_REC_OFF);

	Text (0, line, "JOY", 3);
	Text (4, line++, st->joy, COLS - 4);

	Rule (line++);
	line = Wrap (line, st->fdc);
	Rule (line++);
	Wrap (line, st->msg);

	/* en bas du panneau : fréquence et température du Pi */
	int last = s_H / LINE_H - 1;
	Rule (last - 2);
	snprintf (buf, sizeof buf, "ARM %4dMHz", st->host_mhz);
	Text (0, last - 1, buf, COLS);
	snprintf (buf, sizeof buf, "TEMP %3d C", st->host_temp);
	Text (0, last, buf, COLS);
}

static void ReadState (TPanelState *st)
{
	Uint32 ticks = SDL_GetTicks ();

	memset (st, 0, sizeof *st);
	for (int i = 0; i < 3; i++)
		st->leds[i] = Statusbar_GetLedState ((drive_index_t) i, ticks);
	st->unsaved = FloppySave_Unsaved () | (FatProxy_HardDiskDirty () ? 1 << 2 : 0);
	if (st->unsaved & 1 << 2)
		st->hd_seconds = FatProxy_HardDiskSeconds ();
	st->frameskips = nFrameSkips;
	st->fastforward = ConfigureParams.System.bFastForward;
	st->blitter = Blitter_StatsGetRate ();
	st->recording = bRecordingYM || bRecordingWav || Avi_AreWeRecording ();
	Statusbar_GetJoysticksText (st->joy);
	FDC_Get_Statusbar_Text (st->fdc, sizeof st->fdc);
	/* message par défaut de Hatari : « 8MHz(CE)/- 1MB ST(WS3), ... » ; toujours un 68000
	 * sans FPU (patch 0002) : la partie FPU (« /- ») est retirée, la fréquence (8 ou 16 MHz
	 * en Mega STE) et le mode du processeur (CE : cycle exact, PF : prefetch) restent */
	const char *msg = Statusbar_GetMessage (ticks);
	const char *p = msg;
	while (*p >= '0' && *p <= '9')
		p++;
	const char *slash = p != msg && strncmp (p, "MHz", 3) == 0 ? strchr (p, '/') : NULL;
	const char *space = slash != NULL ? strchr (p, ' ') : NULL;
	if (space != NULL && slash < space)
		snprintf (st->msg, sizeof st->msg, "%.*s%s", (int) (slash - msg), msg, space);
	else
		strncpy (st->msg, msg, sizeof st->msg - 1);
	if (st->fastforward)
		st->speed = (int) g_nEmuSpeedPct;
	st->host_mhz = (int) g_nHostMHz;
	st->host_temp = (int) g_nHostTempC;
}

/* État à afficher, relevé par le cœur 1 à la fin de chaque image (Panel_Capture). Le cœur 2
 * dessine pendant que l'émulation calcule déjà la suite : s'il lisait l'état lui-même, il
 * verrait les courtes sélections des lecteurs faites par le TOS à chaque VBL (voyants qui
 * clignotent, piste qui saute en avance rapide), et la liste des messages pourrait changer
 * pendant la lecture. */
static TPanelState s_Captured;

/* cœur 1, aucune conversion en cours */
void Panel_Capture (void)
{
	Statusbar_OverlaySnapshot ();		/* sans panneau : voyant en surimpression */
	if (ConfigureParams.Screen.bShowStatusbar)
		ReadState (&s_Captured);
}

SDL_Rect *__wrap_Statusbar_Update (SDL_Surface *surf, bool do_update)
{
	int w, h;
	unsigned gen;

	/* appel direct du cœur 1 (pause, fin d'enregistrement...) : fin de la conversion en
	 * cours, puis état actuel */
	if (!VideoCore_IsCurrent ())
	{
		VideoCore_Wait ();
		Panel_Capture ();
	}

	/* image collée à gauche avec le panneau, centrée sans (tout est réaffiché au changement) */
	SdlFake_SetPanelMode (ConfigureParams.Screen.bShowStatusbar);
	SdlFake_PanelArea (&w, &h, &gen);

	if (!ConfigureParams.Screen.bShowStatusbar || w == 0)
	{
		s_bPanelOn = 0;
		if (do_update)
			SdlFake_Present ();	/* image recentrée */
		return __real_Statusbar_Update (surf, do_update);
	}

	s_W = w < PANEL_MAX_W ? w : PANEL_MAX_W;
	s_H = h < PANEL_MAX_H ? h : PANEL_MAX_H;

	const TPanelState *st = &s_Captured;
	if (!s_bPanelOn || !s_bShownValid || gen != s_nShownGeneration
	    || memcmp (st, &s_Shown, sizeof *st) != 0)
	{
		Draw (st);
		SdlFake_PanelChanged (&s_Pixels[0][0], PANEL_MAX_W, s_W, s_H);
		s_Shown = *st;
		s_bShownValid = 1;
		s_nShownGeneration = gen;
	}
	s_bPanelOn = 1;
	if (do_update)		/* appel direct du cœur 1 ; sinon à la fin de la conversion */
		SdlFake_Present ();
	return NULL;		/* rien dans la surface de Hatari */
}

/* --- pas de barre d'état sous l'image --------------------------------------------------------
 * Le panneau (panel.c) l'affiche à droite. Le patch 0003 retire la barre sous l'image ST en
 * couleur ; le monochrome passe par Screen_SetGenConvSize, qui la demande aussi : hauteur 0
 * dans tous les cas, sans toucher au réglage de l'utilisateur. */

int __real_Statusbar_SetHeight (int width, int height);
int __wrap_Statusbar_SetHeight (int width, int height);
int __wrap_Statusbar_GetHeightForSize (int width, int height);

int __wrap_Statusbar_SetHeight (int width, int height)
{
	bool bShow = ConfigureParams.Screen.bShowStatusbar;
	ConfigureParams.Screen.bShowStatusbar = false;
	int h = __real_Statusbar_SetHeight (width, height);
	ConfigureParams.Screen.bShowStatusbar = bShow;
	return h;
}

int __wrap_Statusbar_GetHeightForSize (int width, int height)
{
	(void) width; (void) height;
	return 0;
}
