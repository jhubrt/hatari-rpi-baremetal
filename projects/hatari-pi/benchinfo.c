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
#include "floppy.h"
#include "gemdos.h"
#include "dialog.h"
#include "log.h"
#include "screen.h"
#include "str.h"
#include "sdlgui.h"
#include "ioMem.h"
#include "ioMemTables.h"
#include <stdio.h>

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

static int s_nSoundOutput = HOST_SOUND_JACK;

/* --- règle des volumes (décision de l'utilisateur, 2026-12-29) ---
 * Le cache du disque dur GEMDOS ne doit partager sa FAT avec aucune autre écriture : le volume
 * du disque dur n'est ni la carte SD (volume de Hatari : configuration, NVRAM), ni celui d'une
 * disquette insérée, ni celui des captures. Disque dur sur un volume interdit : émulation du
 * disque dur coupée, alerte ; disquette ou capture sur le volume du disque dur : refusée,
 * alerte. Volumes : FatProxy_PathVolume (fatproxy.cpp) ; une partition par support. */
static char s_szPendingAlert[200];		/* alerte du démarrage, montrée à la 1re image */

static void RuleAlert (const char *pText)
{
	Log_Printf (LOG_WARN, "%s\n", pText);
	if (sdlscrn != NULL)
		DlgAlert_Notice (pText);
	else
		Str_Copy (s_szPendingAlert, pText, sizeof s_szPendingAlert);
}

void HardDiskRule_ShowPending (void)
{
	if (s_szPendingAlert[0] != '\0' && sdlscrn != NULL)
	{
		char szText[sizeof s_szPendingAlert];
		Str_Copy (szText, s_szPendingAlert, sizeof szText);
		s_szPendingAlert[0] = '\0';
		DlgAlert_Notice (szText);
	}
}

/* volume du disque dur réglé (pas seulement appliqué : le dialogue peut l'avoir changé),
 * -1 : pas de disque dur ou support absent */
static int HardDiskVolume (void)
{
	if (!ConfigureParams.HardDisk.bUseHardDiskDirectories)
		return -1;
	return FatProxy_PathVolume (ConfigureParams.HardDisk.szHardDiskDirectories[0]);
}

int HardDiskRule_Refused (const char *pPath, const char *pWhat)
{
	int nHD = HardDiskVolume ();
	if (nHD <= 0 || FatProxy_PathVolume (pPath) != nHD)
		return 0;
	char szText[200];
	snprintf (szText, sizeof szText, "%s refused:\nit is on the USB drive\nof the hard disk.",
		  pWhat);
	RuleAlert (szText);
	return 1;
}

/* raison d'interdire le disque dur dans pDir, NULL : permis */
static const char *HardDiskReason (const char *pDir)
{
	int nHD = FatProxy_PathVolume (pDir);
	if (nHD == 0)
		return "it is on the SD card\n(Hatari's own partition)";
	for (int i = 0; nHD > 0 && i < MAX_FLOPPYDRIVES; i++)
	{
		const char *pFloppy = ConfigureParams.DiskImage.szDiskFileName[i];
		if (pFloppy[0] != '\0' && FatProxy_PathVolume (pFloppy) == nHD)
			return i == 0 ? "floppy A: is on the same USB drive"
				      : "floppy B: is on the same USB drive";
	}
	return NULL;
}

/* --wrap=SDLGui_DirConfSelect : dialogue « Hard disks », dossier GEMDOS refusé dès son choix
 * (le contrôle de CheckHardDisk reste, pour hatari.cfg et « Load config ») */
bool __real_SDLGui_DirConfSelect (const char *title, char *dlgname, char *confname, int maxlen);
bool __wrap_SDLGui_DirConfSelect (const char *title, char *dlgname, char *confname, int maxlen);
bool __wrap_SDLGui_DirConfSelect (const char *title, char *dlgname, char *confname, int maxlen)
{
	char szOldConf[FILENAME_MAX], szOldDlg[FILENAME_MAX];
	Str_Copy (szOldConf, confname, sizeof szOldConf);
	Str_Copy (szOldDlg, dlgname, sizeof szOldDlg);
	if (!__real_SDLGui_DirConfSelect (title, dlgname, confname, maxlen))
		return false;
	if (confname != ConfigureParams.HardDisk.szHardDiskDirectories[0])
		return true;
	const char *pReason = HardDiskReason (confname);
	if (pReason == NULL)
		return true;
	strcpy (confname, szOldConf);		/* même tampons, même longueur qu'avant */
	strcpy (dlgname, szOldDlg);
	char szText[200];
	snprintf (szText, sizeof szText, "Hard disk folder refused:\n%s.", pReason);
	RuleAlert (szText);
	return false;
}

/* avant chaque Configuration_Apply : au démarrage (hatari.cfg) et à la fermeture de
 * l'interface. Les disquettes l'emportent : c'est le disque dur qui est coupé */
static void CheckHardDisk (void)
{
	if (!ConfigureParams.HardDisk.bUseHardDiskDirectories)
		return;
	const char *pReason = HardDiskReason (ConfigureParams.HardDisk.szHardDiskDirectories[0]);
	if (pReason == NULL)
		return;

	ConfigureParams.HardDisk.bUseHardDiskDirectories = false;
	if (GEMDOS_EMU_ON)
		GemDOS_UnInitDrives ();		/* configuration rechargée : lecteurs encore montés */
	char szText[200];
	snprintf (szText, sizeof szText, "Hard disk disabled:\n%s.", pReason);
	RuleAlert (szText);
}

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

	CheckHardDisk ();

	/* l'interface doit toujours rester accessible : F12 remis si aucun raccourci ne l'ouvre
	 * (hatari.cfg sauvé avant le 2026-12-14 : tous les raccourcis vides) */
	if (ConfigureParams.Shortcut.withoutModifier[SHORTCUT_OPTIONS] == 0
	    && ConfigureParams.Shortcut.withModifier[SHORTCUT_OPTIONS] == 0)
		ConfigureParams.Shortcut.withoutModifier[SHORTCUT_OPTIONS] = SDLK_F12;
	__real_Configuration_Apply (bReset);

	/* cache et écriture du disque dur (fatproxy.cpp) : actifs sur un support partagé avec /usb
	 * seulement si l'émulation y est active, donc sans disquette ni capture (CheckHardDisk) */
	FatProxy_SetHardDiskActive (ConfigureParams.HardDisk.bUseHardDiskDirectories
				    && FatProxy_IsHardDiskPath (ConfigureParams.HardDisk.szHardDiskDirectories[0]));

	/* moniteur : RGB et VGA, lignes doublées ; TV, une ligne sur deux assombrie */
	SdlFake_SetLineMode (ConfigureParams.Screen.nMonitorType != MONITOR_TYPE_TV);

	/* sortie son appliquée (pas celle en cours de choix dans le dialogue), lue par le
	 * cœur 0 (hostaudio.cpp) ; 48 kHz imposé en HDMI par Configuration_Apply (patch 0018) */
	__atomic_store_n (&s_nSoundOutput, ConfigureParams.Sound.nHostOutput, __ATOMIC_RELEASE);
}

/* commande série « megaste 8|16|16c » (DEV_TOOLS) : comme un programme qui écrit $ff8e21
 * (bit 1 : 16 MHz, bit 0 : cache) ; Mega STE seulement. EmuTOS 1.4 reste à 8 MHz seul */
void BenchInfo_SetMegaSteCtrl (int nValue)
{
	if (ConfigureParams.System.nMachineType != MACHINE_MEGA_STE)
	{
		Log_Printf (LOG_WARN, "megaste: not a Mega STE\n");
		return;
	}
	IoMem_WriteByte (0xff8e21, (uint8_t) nValue);
	IoMemTabMegaSTE_CacheCpuCtrl_WriteByte ();
	Log_Printf (LOG_WARN, "megaste: $ff8e21 = %02x, CPU %d MHz\n", IoMem_ReadByte (0xff8e21),
		    ConfigureParams.System.nCpuFreq);
}

int BenchInfo_SoundOutput (void)
{
	return __atomic_load_n (&s_nSoundOutput, __ATOMIC_ACQUIRE);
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
