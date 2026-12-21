/*
 * benchinfo.c : état de la machine émulée, lu par hostglue.cpp pour le journal
 * (configuration.h de Hatari n'est pas utilisable depuis le C++)
 */
#include "main.h"
#include "SDL.h"
#include "hostglue.h"
#include <string.h>
#include <strings.h>
#include "configuration.h"

int BenchInfo_CpuFreq (void)
{
	return ConfigureParams.System.nCpuFreq;
}

int BenchInfo_CycleExact (void)
{
	return ConfigureParams.System.bCycleExactCpu;
}


#include "m68000.h"
#include "video.h"
#include "vdi.h"

/* PC et SR du 68000 émulé, lus depuis l'interruption du timer du cœur 0 pendant que le
 * cœur 1 émule : valeurs approchées, et lecture seule. Surtout pas M68000_GetSR() : il
 * appelle MakeSR(), qui RÉÉCRIT regs.sr ; tombant entre le dépilement du SR et MakeFromSR()
 * d'un RTE du cœur 1, cette écriture remettait le masque du gestionnaire d'interruption
 * (4 ou 6) dans le programme interrompu : VBL ou MFP plus jamais pris (démo 0913, 2026-12-17).
 * Ici : bit S et masque seulement, les seuls utilisés par l'échantillonnage. */
uint32_t BenchInfo_GetPC (void)
{
	return M68000_GetPC ();
}

int BenchInfo_GetSR (void)
{
	return (regs.s << 13) | (regs.intmask << 8);
}

/* --wrap=Configuration_Apply :
 * - pas de SDL_Renderer (Hatari dessine alors dans la surface de la fenêtre, copiée dans le
 *   framebuffer de l'écran : voir sdl_fake.c) ;
 * - clavier par position (KEYMAP_SCANCODE) : le faux SDL reçoit les codes USB, sans
 *   disposition ; la disposition est celle du TOS (EmuTOS fr : AZERTY). Remplace le choix
 *   fait dans le dialogue Clavier de Hatari. */
void __real_Configuration_Apply (bool bReset);
void __wrap_Configuration_Apply (bool bReset);

void __wrap_Configuration_Apply (bool bReset)
{
	ConfigureParams.Screen.bUseSdlRenderer = false;
	ConfigureParams.Keyboard.nKeymapType = KEYMAP_SCANCODE;
	ConfigureParams.Screen.szScreenShotDir[0] = '\0';	/* toujours /usb/CAPTURE (capture.c) */
	strcpy (ConfigureParams.Sound.szYMCaptureFileName, "/usb/CAPTURE/SOUND<n>.WAV");	/* affiché */

	/* disquettes : images sur la clé USB (/usb, voir fatproxy.cpp) ; dossier réglé au premier
	 * appel. Protection en écriture : choix de l'utilisateur (dialogue Floppy, hatari.cfg),
	 * activée par défaut (__wrap_Configuration_SetDefault, floppysave.c) */
	static bool bFirst = true;
	if (bFirst)
	{
		bFirst = false;
		strcpy (ConfigureParams.DiskImage.szDiskImageDirectory, "/usb/");
	}

	/* pas de saut d'images : le saut automatique de Hatari monte à chaque retard (fermeture
	 * de l'interface F12 : pause) et ne redescend que si l'image laisse plus de la moitié
	 * de son temps libre, jamais avec une démo chargée → une image sur deux pour toujours
	 * (vu avec Relapse, 2026-12-13) */
	ConfigureParams.Screen.nFrameSkips = 0;
	nFrameSkips = 0;

	/* disque dur GEMDOS (dossier de l'hôte, sous-dossiers C, D... = un lecteur chacun,
	 * comme Hatari sur PC) : protection réglée dans le dialogue « Hard disks », gardée dans
	 * hatari.cfg. fatproxy.cpp n'autorise l'écriture que dans /hd/HDISK (HDWritable) */

	/* configuration d'avant les deux supports USB : /usb/HDISK → /hd/HDISK */
	char *pHD = ConfigureParams.HardDisk.szHardDiskDirectories[0];
	if (FatProxy_HardDiskPresent () && strncasecmp (pHD, "/usb/HDISK", 10) == 0
	    && (pHD[10] == '\0' || pHD[10] == '/'))
	{
		memmove (pHD + 3, pHD + 4, strlen (pHD + 4) + 1);
		memcpy (pHD, "/hd", 3);
	}

	/* l'interface doit toujours rester accessible : F12 remis si aucun raccourci ne l'ouvre
	 * (hatari.cfg sauvé avant le 2026-12-14 : tous les raccourcis vides) */
	if (ConfigureParams.Shortcut.withoutModifier[SHORTCUT_OPTIONS] == 0
	    && ConfigureParams.Shortcut.withModifier[SHORTCUT_OPTIONS] == 0)
		ConfigureParams.Shortcut.withoutModifier[SHORTCUT_OPTIONS] = SDLK_F12;
	__real_Configuration_Apply (bReset);

	/* moniteur : RGB et VGA, lignes doublées ; TV, une ligne sur deux assombrie */
	SdlFake_SetLineMode (ConfigureParams.Screen.nMonitorType != MONITOR_TYPE_TV);
}

int BenchInfo_FastForward (void)
{
	return ConfigureParams.System.bFastForward;
}

/* case VSync du dialogue Screen (patch 0017) : trois images, changement au balayage de
 * l'écran ; sinon une seule (compat/sdl_fake.c). Lu par le cœur 2 à chaque image. */
int BenchInfo_UseVsync (void)
{
	return ConfigureParams.Screen.bUseVsync;
}

/* 1 si chaque ligne de l'image compte double à l'écran : couleur ST (basse et moyenne
 * résolution) avec ST_LINES_NOT_DOUBLED (patch 0003) ; 0 en monochrome et en VDI */
int BenchInfo_LinesHalved (void)
{
#ifdef ST_LINES_NOT_DOUBLED
	return !bUseHighRes && !bUseVDIRes;
#else
	return 0;
#endif
}
