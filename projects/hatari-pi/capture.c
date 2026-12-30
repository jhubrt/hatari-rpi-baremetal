/*
 * capture.c : captures du son et de l'écran (patch Hatari 0015, CAPTURE_HOST)
 *
 * Tout va dans le dossier CAPTURE de la clé des disquettes (choix de l'utilisateur,
 * 2026-12-19), seul dossier de cette clé ouvert en écriture en permanence (fatproxy.cpp).
 * Son : bouton d'origine du dialogue « Sound » (F12). Enfoncé : le tampon en mémoire est vidé
 * (soundrec.c) ; relevé : son contenu (20 dernières minutes au plus) est écrit dans un fichier
 * WAV (choix de l'utilisateur, 2026-12-20). Tout tourne sur le cœur 1.
 */
#include "main.h"
#include "configuration.h"
#include "dialog.h"
#include "log.h"
#include "paths.h"
#include "screenSnapShot.h"
#include "sdlgui.h"
#include "sound.h"
#include "statusbar.h"
#include "wavFormat.h"
#include "hostglue.h"
#include "soundrec.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define CAPTURE_DIR	"/usb/CAPTURE"

int g_bInterfaceOpen;			/* floppysave.c, __wrap_Dialog_DoProperty */

const char *__wrap_Paths_GetScreenShotDir (void);
void __real_ScreenSnapShot_SaveScreen (void);
void __wrap_ScreenSnapShot_SaveScreen (void);

/* --- son ----------------------------------------------------------------------------------- */

static char s_szProgress[32];
static SGOBJ s_ProgressDlg[] =
{
	{ SGBOX, 0, 0, 0,0, 30,5, NULL },
	{ SGTEXT, 0, 0, 5,2, 20,1, s_szProgress },
	{ SGSTOP, 0, 0, 0,0, 0,0, NULL }
};

static void Progress (unsigned nPercent)
{
	HOST_BEAT ("capture du son");
	if (!g_bInterfaceOpen)			/* raccourci clavier : pas de fenêtre */
		return;
	snprintf (s_szProgress, sizeof s_szProgress, "Saving sound: %3u %%", nPercent);
	SDLGui_DrawDialog (s_ProgressDlg);
}

/* Remplace wavFormat.c de Hatari : le dialogue « Sound », le raccourci clavier et le voyant
 * REC d'origine s'en servent sans changement (Sound_BeginRecording, Sound_EndRecording) */
bool bRecordingWav;

static void StopSound (void)
{
#ifdef SOUND_SPLIT
	Sound_SplitSync ();		/* plus rien n'arrive dans le tampon (cœur 3) */
#endif
}

static void Message (const char *pText)
{
	if (g_bInterfaceOpen)
		DlgAlert_Notice (pText);
	else
		Statusbar_AddMessage (pText, 3000);
}

bool WAVFormat_OpenFile (char *pszWavFileName)
{
	(void) pszWavFileName;		/* nom choisi à la fin */

	if (HardDiskRule_Refused (CAPTURE_DIR, "Sound capture"))
		return false;

	if (FatProxy_MakeCaptureDir () != 0)
	{
		Message ("Cannot write to USB drive");
		return false;
	}
	StopSound ();
	SoundRec_Clear ();
	bRecordingWav = true;
	if (!g_bInterfaceOpen)
		Message ("Sound recording started");
	return true;
}

void WAVFormat_CloseFile (void)
{
	char szPath[40], szText[120];
	struct stat Info;
	unsigned nTotal, nFree;

	bRecordingWav = false;
	StopSound ();
	if (SoundRec_SizeKB () == 0)
	{
		Message ("No sound recorded");
		return;
	}
	if (FatProxy_MakeCaptureDir () != 0)
	{
		Message ("Sound lost: USB drive");
		return;
	}
	if (FatProxy_FreeSpace (CAPTURE_DIR, &nTotal, &nFree) == 0
	    && nFree < SoundRec_SizeKB () + 1024)
	{
		Message ("Sound lost: USB drive full");
		return;
	}

	int i = 1;
	do
	{
		snprintf (szPath, sizeof szPath, CAPTURE_DIR "/SOUND%03d.WAV", i);
	}
	while (stat (szPath, &Info) == 0 && ++i <= 999);
	if (i > 999)
	{
		Message ("Sound lost: 999 files");
		return;
	}

	if (g_bInterfaceOpen)
		SDLGui_CenterDlg (s_ProgressDlg);
	Progress (0);
	uint64_t nStart = HostTime_us ();
	int bOK = SoundRec_Write (szPath, Progress);
	Log_Printf (LOG_WARN, "Sound capture '%s': %s (%u ms).\n", szPath, bOK ? "saved" : "FAILED",
		    (unsigned) ((HostTime_us () - nStart) / 1000));
	if (g_bInterfaceOpen)
		snprintf (szText, sizeof szText, bOK ? "Sound saved to\n%s" : "Sound NOT saved to\n%s", szPath);
	else
		snprintf (szText, sizeof szText, bOK ? "Saved SOUND%03d.WAV" : "FAILED SOUND%03d.WAV", i);
	Message (szText);
}

/* --- écran --------------------------------------------------------------------------------- */

const char *__wrap_Paths_GetScreenShotDir (void)
{
	return CAPTURE_DIR;
}

void __wrap_ScreenSnapShot_SaveScreen (void)
{
	VideoCore_Wait ();			/* image complète (cœur 2) */
	if (HardDiskRule_Refused (CAPTURE_DIR, "Screenshot"))
		return;
	FatProxy_MakeCaptureDir ();		/* échec : l'ouverture du fichier échouera */
	__real_ScreenSnapShot_SaveScreen ();
}

void Capture_HostScreenshot (const char *pFileName, bool bOK)
{
	char szText[120];

	if (!g_bInterfaceOpen)
	{
		Statusbar_AddMessage (bOK ? "Screenshot saved" : "Screenshot FAILED", 2000);
		return;
	}
	snprintf (szText, sizeof szText, bOK ? "Screenshot saved to\n%s" : "Screenshot NOT saved to\n%s",
		  pFileName);
	DlgAlert_Notice (szText);
}
