/*
 * floppysave.c : enregistrement des images de disquettes modifiées (patch Hatari 0010)
 *
 * L'image en mémoire fait foi ; Hatari lève bContentsChanged à chaque secteur écrit. Elle est
 * enregistrée (choix de l'utilisateur, 2026-12-16 : pas d'écriture en différé) :
 *   - à l'ouverture de l'interface (F12), l'émulation étant arrêtée ;
 *   - avant que la disquette quitte son lecteur ;
 *   - sur la commande « reboot » du port série.
 * Entre-temps, le voyant orange du lecteur (panneau ou surimpression) la signale ; éteindre
 * le Pi à ce moment perd les modifications.
 *
 * Formats .ST et .MSA ; les autres sont présentés au ST comme protégés en écriture. Hatari
 * fabrique le contenu du fichier (ST_WriteDisk, MSA_WriteDisk) ; --wrap=File_Save le reçoit et
 * le confie à disksave.c, qui remplace le fichier sans jamais laisser la clé sans version
 * complète. --wrap=File_Read retient l'empreinte du fichier chargé : on ne remplace que lui.
 *
 * Tout tourne sur le cœur 1, sauf FloppySave_Unsaved.
 */
#include "main.h"
#include "configuration.h"
#include "floppy.h"
#include "file.h"
#include "log.h"
#include "msa.h"
#include "st.h"
#include "str.h"
#include "dialog.h"
#include "statusbar.h"
#include "hostglue.h"
#include "disksave.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* raisons propres à ce fichier, à la suite de DISKSAVE_* */
#define SAVE_BOOTSECTOR		10
#define SAVE_CONVERT		11

#define MSA_WORKSPACE		(1024 * 1024)	/* tampon fixe de MSA_WriteDisk (msa.c) */

volatile int g_bFloppySaveRequest;
extern int g_bInterfaceOpen;				/* capture.c */

static TDiskSaveRecord s_Record[MAX_FLOPPYDRIVES];	/* fichier en place, par lecteur */
static char s_szRecordPath[MAX_FLOPPYDRIVES][FILENAME_MAX];

static TDiskSaveRecord s_LastRead;			/* dernier fichier lu par Hatari */
static char s_szLastRead[FILENAME_MAX];

static int s_nSaveDrive = -1;				/* enregistrement en cours */
static int s_nSaveResult;

uint8_t *__real_File_Read (const char *pszFileName, long *pFileSize, const char * const ppszExts[]);
uint8_t *__wrap_File_Read (const char *pszFileName, long *pFileSize, const char * const ppszExts[]);
bool __real_File_Save (const char *pszFileName, const uint8_t *pAddress, size_t Size, bool bQueryOverwrite);
bool __wrap_File_Save (const char *pszFileName, const uint8_t *pAddress, size_t Size, bool bQueryOverwrite);
bool __real_Dialog_DoProperty (void);
bool __wrap_Dialog_DoProperty (void);
void __real_Configuration_SetDefault (void);
void __wrap_Configuration_SetDefault (void);
bool __real_Floppy_IsWriteProtected (int Drive);
bool __wrap_Floppy_IsWriteProtected (int Drive);
const char *__real_Floppy_SetDiskFileName (int Drive, const char *pszFileName, const char *pszZipPath);
const char *__wrap_Floppy_SetDiskFileName (int Drive, const char *pszFileName, const char *pszZipPath);

/* dialogue Floppy, raccourci clavier, ligne de commande : image sur le volume du disque dur
 * refusée (règle des volumes, benchinfo.c) ; NULL : le nom précédent est gardé */
const char *__wrap_Floppy_SetDiskFileName (int Drive, const char *pszFileName, const char *pszZipPath)
{
	if (pszFileName[0] != '\0' && strcasecmp (pszFileName, "none") != 0
	    && HardDiskRule_Refused (pszFileName, "Floppy image"))
		return NULL;
	return __real_Floppy_SetDiskFileName (Drive, pszFileName, pszZipPath);
}

/* protection en écriture des disquettes activée tant que l'utilisateur ne la coupe pas ;
 * dossier du disque dur GEMDOS proposé par défaut : HDISK de son support USB. Valeurs de
 * départ seulement : hatari.cfg, lu ensuite, l'emporte pour les réglages qu'il contient */
void __wrap_Configuration_SetDefault (void)
{
	__real_Configuration_SetDefault ();
	ConfigureParams.DiskImage.nWriteProtection = WRITEPROT_ON;
	strcpy (ConfigureParams.HardDisk.szHardDiskDirectories[0], "/hd/HDISK");

	/* STE sur un téléviseur, son à la fréquence exacte du DMA du STE (choix du 2026-12-21) */
	ConfigureParams.System.nMachineType = MACHINE_STE;
	ConfigureParams.Screen.nMonitorType = MONITOR_TYPE_TV;
	ConfigureParams.Sound.nPlaybackFreq = 50066;
	strcpy (ConfigureParams.Rom.szTosImageFileName, "/data/hatari/etos256uk.img");

#if RASPPI == 2
	/* Pi 2 (Cortex-A7 à 900 MHz) : 68000 sans cycle exact, sans doute nécessaire au temps
	 * réel (non mesuré) ; réactivable dans le dialogue CPU (choix du 2026-12-29) */
	ConfigureParams.System.bCycleExactCpu = false;
#endif
}

/* image rangée sur le support du disque dur (/hd) : toujours protégée. Le cache de ce
 * support rendrait la relecture de contrôle de DiskSave_Replace sans valeur */
bool __wrap_Floppy_IsWriteProtected (int Drive)
{
	return FatProxy_IsHardDiskPath (EmulationDrives[Drive].sFileName)
	       || __real_Floppy_IsWriteProtected (Drive);
}

uint8_t *__wrap_File_Read (const char *pszFileName, long *pFileSize, const char * const ppszExts[])
{
	long nSize = 0;
	uint8_t *pFile = __real_File_Read (pszFileName, &nSize, ppszExts);
	if (pFileSize != NULL)
		*pFileSize = nSize;

	s_LastRead.bKnown = 0;
	if (pFile != NULL && ppszExts == NULL)
	{
		Str_Copy (s_szLastRead, pszFileName, sizeof s_szLastRead);
		s_LastRead.bKnown = 1;
		s_LastRead.nSize = (unsigned) nSize;
		s_LastRead.nCRC = DiskSave_CRC32 (0, pFile, (unsigned) nSize);
	}
	return pFile;
}

void Floppy_HostInserted (int Drive)
{
	Str_Copy (s_szRecordPath[Drive], EmulationDrives[Drive].sFileName, sizeof s_szRecordPath[Drive]);
	s_Record[Drive].bKnown = 0;
	if (s_LastRead.bKnown && strcmp (s_szLastRead, EmulationDrives[Drive].sFileName) == 0)
		s_Record[Drive] = s_LastRead;
}

void Floppy_HostRecover (const char *pszFileName)
{
	if (DiskSave_Recover (pszFileName))
		Log_Printf (LOG_WARN, "Floppy image '%s' recovered after an interrupted save.\n",
			    pszFileName);
}

int FloppySave_Unsaved (void)
{
	int nMask = 0;
	for (int i = 0; i < MAX_FLOPPYDRIVES; i++)
	{
		if (EmulationDrives[i].bDiskInserted && EmulationDrives[i].bContentsChanged)
			nMask |= 1 << i;
	}
	return nMask;
}

bool Floppy_HostUnsaved (void)
{
	return FloppySave_Unsaved () != 0;
}

/* l'image compressée redonne-t-elle l'image en mémoire ? (disquette de géométrie inhabituelle) */
static bool CheckMSA (const uint8_t *pFile, size_t nSize, const EMULATION_DRIVE *pDrive)
{
	uint8_t *pCopy = malloc (nSize);	/* MSA_UnCompress modifie l'en-tête */
	if (pCopy == NULL)
		return false;
	memcpy (pCopy, pFile, nSize);

	long nImageBytes = 0;
	uint8_t *pImage = MSA_UnCompress (pCopy, &nImageBytes, (long) nSize);
	bool bSame = pImage != NULL && nImageBytes == pDrive->nImageBytes
		     && memcmp (pImage, pDrive->pBuffer, nImageBytes) == 0;
	free (pImage);
	free (pCopy);
	return bSame;
}

bool __wrap_File_Save (const char *pszFileName, const uint8_t *pAddress, size_t Size, bool bQueryOverwrite)
{
	if (s_nSaveDrive < 0)
		return __real_File_Save (pszFileName, pAddress, Size, bQueryOverwrite);

	const EMULATION_DRIVE *pDrive = &EmulationDrives[s_nSaveDrive];
	if (pDrive->ImageType == FLOPPY_IMAGE_TYPE_MSA && !CheckMSA (pAddress, Size, pDrive))
		s_nSaveResult = SAVE_CONVERT;
	else
		s_nSaveResult = DiskSave_Replace (pszFileName, pAddress, (unsigned) Size,
						  &s_Record[s_nSaveDrive]);
	return s_nSaveResult == DISKSAVE_OK;
}

static const char *Reason (int nResult)
{
	switch (nResult)
	{
	case DISKSAVE_MISSING:	return "file not found (USB drive removed?)";
	case DISKSAVE_CHANGED:	return "the file is not the one that was loaded";
	case DISKSAVE_READONLY:	return "the file is read-only";
	case DISKSAVE_FULL:	return "the USB drive is full";
	case DISKSAVE_VERIFY:	return "verification failed";
	case SAVE_BOOTSECTOR:	return "invalid boot sector";
	case SAVE_CONVERT:	return "MSA conversion failed";
	default:		return "USB drive error";
	}
}

/* Enregistre le lecteur s'il a été modifié ; renvoie DISKSAVE_* ou SAVE_* */
static int SaveDrive (int Drive)
{
	EMULATION_DRIVE *pDrive = &EmulationDrives[Drive];
	if (!pDrive->bDiskInserted || !pDrive->bContentsChanged)
		return DISKSAVE_OK;

	/* empreinte d'un autre fichier (instantané mémoire relu) : pas de contrôle possible */
	if (strcmp (s_szRecordPath[Drive], pDrive->sFileName) != 0)
	{
		Str_Copy (s_szRecordPath[Drive], pDrive->sFileName, sizeof s_szRecordPath[Drive]);
		s_Record[Drive].bKnown = 0;
	}

	uint64_t nStart = HostTime_us ();
	s_nSaveDrive = Drive;
	s_nSaveResult = SAVE_CONVERT;
	/* bOKToSave : secteur de boot valide à l'insertion ; une disquette formatée depuis est
	 * acceptée aussi (même contrôle que Floppy_IsBootSectorOK) */
	if (!pDrive->bOKToSave && pDrive->pBuffer[13] == 0)
	{
		s_nSaveResult = SAVE_BOOTSECTOR;
	}
	else if (pDrive->ImageType == FLOPPY_IMAGE_TYPE_ST)
	{
		ST_WriteDisk (Drive, pDrive->sFileName, pDrive->pBuffer, pDrive->nImageBytes);
	}
	else if (pDrive->ImageType == FLOPPY_IMAGE_TYPE_MSA)
	{
		/* une piste peut occuper jusqu'à 4 fois sa taille avant d'être recopiée telle quelle */
		uint16_t nSectors, nSides;
		Floppy_FindDiskDetails (pDrive->pBuffer, pDrive->nImageBytes, &nSectors, &nSides);
		if (pDrive->nImageBytes + 5 * 512 * nSectors < MSA_WORKSPACE)
			MSA_WriteDisk (Drive, pDrive->sFileName, pDrive->pBuffer, pDrive->nImageBytes);
	}
	s_nSaveDrive = -1;

	if (s_nSaveResult == DISKSAVE_OK)
	{
		pDrive->bContentsChanged = false;
		Log_Printf (LOG_WARN, "Floppy %c: saved to '%s' (%u ms).\n", 'A' + Drive,
			    pDrive->sFileName, (unsigned) ((HostTime_us () - nStart) / 1000));
	}
	else
	{
		Log_Printf (LOG_WARN, "Floppy %c: NOT saved to '%s': %s.\n", 'A' + Drive,
			    pDrive->sFileName, Reason (s_nSaveResult));
	}
	return s_nSaveResult;
}

/* avec questions ; renvoie true si enregistré */
static bool SaveInteractive (int Drive, int *pResult)
{
	char szText[200];

	*pResult = SaveDrive (Drive);
	if (*pResult == DISKSAVE_CHANGED)
	{
		snprintf (szText, sizeof szText, "The file of drive %c: is not the one\nthat was"
			  " loaded. Replace it?\n(the old file is kept as .bak)", 'A' + Drive);
		if (DlgAlert_Query (szText))
		{
			s_Record[Drive].bKnown = 0;
			*pResult = SaveDrive (Drive);
		}
	}
	return *pResult == DISKSAVE_OK;
}

int FloppySave_All (int bInteractive)
{
	char szText[200];
	int nResult;

	for (int i = 0; i < MAX_FLOPPYDRIVES; i++)
	{
		if (!bInteractive)
		{
			SaveDrive (i);
		}
		else if (!SaveInteractive (i, &nResult))
		{
			snprintf (szText, sizeof szText, "Drive %c: changes NOT saved:\n%s.\nThey are"
				  " still in memory.", 'A' + i, Reason (nResult));
			DlgAlert_Notice (szText);
		}
	}
	return FloppySave_Unsaved ();
}

/* disquette modifiée sur le point de quitter son lecteur ; false : elle y reste */
bool Floppy_HostEject (int Drive, bool bForce)
{
	char szText[200];
	int nResult;

	if (SaveInteractive (Drive, &nResult))
		return true;

	if (bForce)
	{
		/* instantané mémoire relu ou fin de Hatari : la disquette ne peut pas rester */
		snprintf (szText, sizeof szText, "Drive %c: changes lost:\n%s.", 'A' + Drive,
			  Reason (nResult));
		DlgAlert_Notice (szText);
		return true;
	}
	snprintf (szText, sizeof szText, "Drive %c: changes NOT saved:\n%s.\nEject anyway and"
		  " lose them?", 'A' + Drive, Reason (nResult));
	return DlgAlert_Query (szText);
}

/* F12 : enregistre d'abord, puis ouvre l'interface */
bool __wrap_Dialog_DoProperty (void)
{
	FloppySave_All (1);
	FatProxy_FlushHardDisk ();
	g_bInterfaceOpen = 1;
	bool bResult = __real_Dialog_DoProperty ();
	g_bInterfaceOpen = 0;
	return bResult;
}
