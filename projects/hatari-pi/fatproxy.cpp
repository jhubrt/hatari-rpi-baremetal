//
// fatproxy.cpp : accès aux fichiers (FatFs) faits par le cœur 0 pour le cœur 1
//
// Hatari tourne sur le cœur 1, mais les pilotes de la carte SD et de l'USB (clé) sont
// servis par les interruptions du cœur 0. Toutes les fonctions FatFs qu'appelle
// circle-newlib sont redirigées (--wrap=f_open ... voir Makefile) :
//   - sur le cœur 0 : appel direct ;
//   - sur un autre cœur : la requête est posée dans s_Request, le cœur 0 l'exécute dans
//     FatProxy_Serve (boucle de CKernel::Run) et rend le résultat ; le cœur demandeur attend
//     (WFE, réveillé par SEV). Un seul demandeur à la fois (spinlock).
// Ainsi un seul cœur touche à FatFs et aux pilotes de stockage.
//
// Chemins : Hatari ne voit que des chemins Unix (son code le suppose) : « / » = carte SD
// (lecteur par défaut de FatFs), « /usb » = clé des disquettes, « /hd » = support du disque
// dur GEMDOS, traduits en « USB:/... » ou « USB2:/... » pour FatFs ;
// getcwd rend aussi des chemins Unix. FatFs ne sait pas faire f_stat sur la racine d'un
// volume : on la présente comme un dossier. La racine « / » liste en plus un dossier
// « usb » virtuel (pour remonter de la clé vers la carte et revenir), et « hd » si le support
// du disque dur est là. /hd : écriture permise dans HDISK seulement, avec le cache
// (HDWritable) : support distinct de la clé des disquettes, ou même support si l'émulation du
// disque dur y est active (règle de benchinfo.c : aucune disquette ni capture sur le volume du
// disque dur ; décision de l'utilisateur, 2026-12-29). /usb est en lecture seule pour Hatari : ouverture en écriture, suppression, création, renommage refusés
// (FR_WRITE_PROTECTED), sauf pendant l'enregistrement d'une image de disquette
// (DiskSave_AllowWrite, disksave.c ; décision de l'utilisateur, 2026-12-16).
//
// Supports USB : deux au plus, montés par le cœur 0 quand ils apparaissent
// (FatProxy_UpdateDevices, après chaque changement du plug-and-play USB), démontés quand ils
// disparaissent. Deux supports, donc deux FAT : le cache du disque dur ne touche pas
// aux disquettes (décision de l'utilisateur, 2026-12-19 ; cache : diskcache.c). Rôles (AssignRoles) : le support qui
// a un dossier HDISK à sa racine est /hd, l'autre /usb. Un seul support avec HDISK : il est à
// la fois /usb et /hd ; disque dur actif : /usb n'y écrit plus rien (disquettes et captures
// refusées en amont), sinon disque dur en lecture seule. HDISK sur les deux : pas de /hd,
// erreur au journal.
//
#include "hostglue.h"
#include "profiler.h"
#include "disksave.h"
#include "diskcache.h"
#include "config.h"		// CONFDIR
#include <circle/multicore.h>
#include <circle/spinlock.h>
#include <circle/timer.h>
#include <circle/logger.h>
#include <circle/devicenameservice.h>
#include <circle/synchronize.h>
#include <fatfs/ff.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <errno.h>

static const char From[] = "fatproxy";

extern "C"
{
	FRESULT __real_f_open (FIL *fp, const TCHAR *path, BYTE mode);
	FRESULT __real_f_close (FIL *fp);
	FRESULT __real_f_read (FIL *fp, void *buff, UINT btr, UINT *br);
	FRESULT __real_f_write (FIL *fp, const void *buff, UINT btw, UINT *bw);
	FRESULT __real_f_lseek (FIL *fp, FSIZE_t ofs);
	FRESULT __real_f_truncate (FIL *fp);
	FRESULT __real_f_sync (FIL *fp);
	FRESULT __real_f_opendir (DIR *dp, const TCHAR *path);
	FRESULT __real_f_closedir (DIR *dp);
	FRESULT __real_f_readdir (DIR *dp, FILINFO *fno);
	FRESULT __real_f_mkdir (const TCHAR *path);
	FRESULT __real_f_unlink (const TCHAR *path);
	FRESULT __real_f_rename (const TCHAR *path_old, const TCHAR *path_new);
	FRESULT __real_f_stat (const TCHAR *path, FILINFO *fno);
	FRESULT __real_f_chdir (const TCHAR *path);
	FRESULT __real_f_getcwd (TCHAR *buff, UINT len);

	FRESULT __wrap_f_open (FIL *fp, const TCHAR *path, BYTE mode);
	FRESULT __wrap_f_close (FIL *fp);
	FRESULT __wrap_f_read (FIL *fp, void *buff, UINT btr, UINT *br);
	FRESULT __wrap_f_write (FIL *fp, const void *buff, UINT btw, UINT *bw);
	FRESULT __wrap_f_lseek (FIL *fp, FSIZE_t ofs);
	FRESULT __wrap_f_truncate (FIL *fp);
	FRESULT __wrap_f_sync (FIL *fp);
	FRESULT __wrap_f_opendir (DIR *dp, const TCHAR *path);
	FRESULT __wrap_f_closedir (DIR *dp);
	FRESULT __wrap_f_readdir (DIR *dp, FILINFO *fno);
	FRESULT __wrap_f_mkdir (const TCHAR *path);
	FRESULT __wrap_f_unlink (const TCHAR *path);
	FRESULT __wrap_f_rename (const TCHAR *path_old, const TCHAR *path_new);
	FRESULT __wrap_f_stat (const TCHAR *path, FILINFO *fno);
	FRESULT __wrap_f_chdir (const TCHAR *path);
	FRESULT __wrap_f_getcwd (TCHAR *buff, UINT len);
}

// --- chemins ----------------------------------------------------------------------------------

#define PATH_MAX_LEN	256

#define SUPPORTS	2		// supports USB gérés
#define HD_FOLDER	"HDISK"		// dossier qui désigne le support du disque dur
#define CAPTURE_FOLDER	"CAPTURE"	// clé des disquettes : captures (capture.c), seul dossier
					// toujours ouvert en écriture

// noms fixés par Circle (addon/fatfs/diskio.cpp) ; le numéro suit l'ordre de détection, pas
// l'usage du support : voir AssignRoles
static const char *const DeviceName[SUPPORTS] = {"umsd1", "umsd2"};
static const char *const VolumeName[SUPPORTS] = {"USB:", "USB2:"};
#define NO_VOLUME	"USB3:"		// jamais monté : FatFs répond FR_NOT_ENABLED

// numéro du support de /usb et de /hd, -1 : absent ; écrits par le cœur 0, lus par le cœur 1
static volatile int s_nUSBSlot = -1;
static volatile int s_nHDSlot = -1;

// émulation du disque dur active dans /hd (FatProxy_SetHardDiskActive, après chaque
// Configuration_Apply) ; lu par le cœur 0 seulement
static boolean s_bHDActive;

enum TVolume { VolumeSD, VolumeUSB, VolumeHD };

// --wrap=Paths_GetUserHome : utilisé seulement par le bouton « Home » du sélecteur de
// fichiers de Hatari → la clé USB si elle est montée, sinon le dossier de Hatari sur la carte
extern "C" const char *__wrap_Paths_GetUserHome (void);
extern "C" const char *__wrap_Paths_GetUserHome (void)
{
	return s_nUSBSlot >= 0 ? "/usb" : CONFDIR;
}

// "/usb", "/hd", seuls ou suivis de "/..." (casse ignorée, "/" en tête répétés : le sélecteur
// de fichiers de Hatari demande "//usb" pour classer les dossiers de la racine) ; *ppRest :
// suite du chemin
static TVolume ParseVolume (const TCHAR *pPath, const TCHAR **ppRest)
{
	const TCHAR *p = pPath;
	while (p[0] == '/' && p[1] == '/')
	{
		p++;
	}
	if (strncasecmp (p, "/usb", 4) == 0 && (p[4] == '/' || p[4] == '\0'))
	{
		*ppRest = p + 4;
		return VolumeUSB;
	}
	if (strncasecmp (p, "/hd", 3) == 0 && (p[3] == '/' || p[3] == '\0'))
	{
		*ppRest = p + 3;
		return VolumeHD;
	}
	*ppRest = pPath;
	return VolumeSD;
}

// chemin de Hatari → chemin FatFs ("/usb/..." → "USB:/..." ou "USB2:/..." selon le support)
static TVolume Translate (const TCHAR *pPath, TCHAR *pOut)
{
	const TCHAR *pRest;
	TVolume Volume = ParseVolume (pPath, &pRest);
	if (Volume == VolumeSD)
	{
		strncpy (pOut, pPath, PATH_MAX_LEN - 1);
		pOut[PATH_MAX_LEN - 1] = '\0';
		return Volume;
	}

	int nSlot = Volume == VolumeUSB ? s_nUSBSlot : s_nHDSlot;
	snprintf (pOut, PATH_MAX_LEN, "%s%s", nSlot >= 0 ? VolumeName[nSlot] : NO_VOLUME,
		  *pRest != '\0' ? pRest : "/");
	return Volume;
}

int FatProxy_IsHardDiskPath (const char *pPath)
{
	const TCHAR *pRest;
	return ParseVolume (pPath, &pRest) == VolumeHD;
}

int FatProxy_HardDiskPresent (void)
{
	return s_nHDSlot >= 0;
}

// volume physique d'un chemin de Hatari : 0 = carte SD (volume de Hatari), 1 + numéro du
// support USB, -1 = support absent. /usb et /hd peuvent désigner le même support.
int FatProxy_PathVolume (const char *pPath)
{
	const TCHAR *pRest;
	TVolume Volume = ParseVolume (pPath, &pRest);
	if (Volume == VolumeSD)
	{
		return 0;
	}
	int nSlot = Volume == VolumeUSB ? s_nUSBSlot : s_nHDSlot;
	return nSlot >= 0 ? 1 + nSlot : -1;
}

// partie du chemin FatFs après le nom de volume : "" ou "/" (suivis de '/') = racine
static boolean IsRoot (const TCHAR *pFatPath)
{
	const TCHAR *p = strchr (pFatPath, ':');
	p = p != 0 ? p + 1 : pFatPath;
	while (*p == '/')
	{
		p++;
	}
	return *p == '\0';
}

// clé en écriture : seulement pendant DiskSave_Replace et DiskSave_Recover (cœur 1)
static volatile boolean s_bUSBWrite;

void DiskSave_AllowWrite (int bAllow)
{
	s_bUSBWrite = bAllow != 0;
}

struct TSupport
{
	FATFS FileSystem;
	CDevice *pDevice;
	boolean bMounted;
	boolean bHardDisk;		// dossier HDISK à la racine
	volatile boolean bRemoved;	// écrit sous interruption
};

static TSupport s_Support[SUPPORTS];

static int s_nCacheSlot = -1;		// support du disque dur en cache (diskcache.c), -1 : aucun

// Disque dur : écriture dans le dossier HDISK seulement (pas sur lui ni au-dessus), et
// seulement avec le cache, donc sur un support distinct de la clé des disquettes
static boolean InFolder (const TCHAR *pFatPath, const char *pFolder);
static boolean HDWritable (const TCHAR *pFatPath)
{
	return s_nCacheSlot >= 0 && InFolder (pFatPath, HD_FOLDER);
}

// à l'intérieur du dossier pFolder de la racine, sans ".."
static boolean InFolder (const TCHAR *pFatPath, const char *pFolder)
{
	const TCHAR *p = strchr (pFatPath, ':');
	if (p == 0)
	{
		return FALSE;
	}
	p++;
	while (*p == '/')
	{
		p++;
	}
	const size_t nFolder = strlen (pFolder);
	if (strncasecmp (p, pFolder, nFolder) != 0 || p[nFolder] != '/' || IsRoot (p + nFolder))
	{
		return FALSE;
	}
	for (p = strstr (p, "/.."); p != 0; p = strstr (p + 1, "/.."))
	{
		if (p[3] == '/' || p[3] == '\0')
		{
			return FALSE;
		}
	}
	return TRUE;
}

// /usb sur le support du disque dur en cache (un seul support, disque dur actif) : rien
static boolean USBUnderCache (void)
{
	return s_nCacheSlot >= 0 && s_nCacheSlot == s_nUSBSlot;
}

static boolean WriteRefused (TVolume Volume, const TCHAR *pFatPath)
{
	return    (Volume == VolumeHD && !HDWritable (pFatPath))
	       || (Volume == VolumeUSB && (USBUnderCache ()
					   || (!s_bUSBWrite && !InFolder (pFatPath, CAPTURE_FOLDER))));
}

int FatProxy_PathWritable (const char *pPath)
{
	TCHAR Path[PATH_MAX_LEN];
	TVolume Volume = Translate (pPath, Path);
	return !WriteRefused (Volume, Path);
}

int FatProxy_HardDiskSeconds (void)
{
	return DiskCache_SecondsLeft ();
}

int FatProxy_HardDiskDirty (void)
{
	return DiskCache_IsDirty ();
}

static const BYTE WriteModes = FA_WRITE | FA_CREATE_NEW | FA_CREATE_ALWAYS | FA_OPEN_ALWAYS
			       | FA_OPEN_APPEND;

// --- requêtes du cœur 1 vers le cœur 0 ------------------------------------------------------------

typedef FRESULT TCall (void *pArgs);
static FRESULT CallInner (TCall *pCall, void *pArgs);

static CSpinLock s_RequestLock (TASK_LEVEL);
static TCall *volatile s_pCall;
static void *volatile s_pArgs;
static volatile FRESULT s_Result;
static volatile boolean s_bPending;
static unsigned s_nRequests;

static const char *volatile s_pLastOp = "aucun";
static char s_LastPath[64];
static volatile boolean s_bLastDone = TRUE;
static volatile FRESULT s_LastResult;

static void Note (const char *pOp, const char *pPath)
{
	s_pLastOp = pOp;
	strncpy (s_LastPath, pPath != 0 ? pPath : "", sizeof s_LastPath - 1);
	s_LastPath[sizeof s_LastPath - 1] = '\0';
}

void FatProxy_FormatState (char *pBuffer, unsigned nSize)
{
	snprintf (pBuffer, nSize, "dernier accès : %s « %s », %s (résultat %d), requête en attente"
		  " %u, requêtes servies %u", s_pLastOp, s_LastPath,
		  s_bLastDone ? "terminé" : "EN COURS", s_LastResult, s_bPending, s_nRequests);
}

void FatProxy_LogState (void)
{
	char Buffer[200];
	FatProxy_FormatState (Buffer, sizeof Buffer);
	CLogger::Get ()->Write (From, LogNotice, "%s", Buffer);
}

static FRESULT Call (TCall *pCall, void *pArgs)
{
	HOST_BEAT ("fatproxy");
	s_bLastDone = FALSE;
	FRESULT r = CallInner (pCall, pArgs);
	s_LastResult = r;
	s_bLastDone = TRUE;
	return r;
}

static FRESULT CallInner (TCall *pCall, void *pArgs)
{
	if (CMultiCoreSupport::ThisCore () == 0)
	{
		return (*pCall) (pArgs);
	}

	s_RequestLock.Acquire ();

	s_pCall = pCall;
	s_pArgs = pArgs;
	DataMemBarrier ();
	s_bPending = TRUE;
	DataSyncBarrier ();
	asm volatile ("sev");

	while (s_bPending)
	{
		asm volatile ("wfe");
	}
	DataMemBarrier ();
	FRESULT Result = s_Result;

	s_RequestLock.Release ();

	return Result;
}

void FatProxy_Serve (unsigned nMaxMs)
{
	unsigned nStart = CTimer::GetClockTicks ();
	do
	{
		HOST_BEAT0 ("FatProxy_Serve");
		if (s_bPending)
		{
			DataMemBarrier ();
			HOST_BEAT0 ("FatProxy_Serve : exécute une requête");
			s_Result = (*s_pCall) (s_pArgs);
			HOST_BEAT0 ("FatProxy_Serve : requête faite");
			s_nRequests++;
			DataMemBarrier ();
			s_bPending = FALSE;
			DataSyncBarrier ();
			asm volatile ("sev");
		}
		else
		{
			// tout le travail du cœur 0 sauf cette attente est mesuré par le profileur
			Profiler_EndWork ();
			asm volatile ("wfe");	// réveil : SEV du cœur 1 ou interruption (100 Hz au moins)
			Profiler_BeginWork ();
		}
	}
	while (CTimer::GetClockTicks () - nStart < nMaxMs * 1000);
}

unsigned FatProxy_RequestCount (void)
{
	return s_nRequests;
}

// --- fichiers du disque dur ouverts en écriture (cœur 0) ---
//
// FatFs est compilé sans verrou de fichiers (FF_FS_LOCK 0) : effacer, renommer ou recréer un
// fichier encore ouvert en écriture abîmerait la FAT (son FIL garde l'ancien emplacement de
// l'entrée et des clusters). On le refuse. Hatari ouvre en lecture et écriture tout fichier
// qui n'est pas protégé, même si le ST ne veut que le lire.

#define HD_FILES	64		// autant que Hatari (MAX_FILE_HANDLES)
static FIL *s_pHDFile[HD_FILES];

static int HDFileSlot (FIL *fp)
{
	for (int i = 0; i < HD_FILES; i++)
	{
		if (s_pHDFile[i] == fp)
		{
			return i;
		}
	}
	return -1;
}

static void SyncHDFiles (void)
{
	for (int i = 0; i < HD_FILES; i++)
	{
		if (s_pHDFile[i] != 0 && __real_f_sync (s_pHDFile[i]) != FR_OK)
		{
			CLogger::Get ()->Write (From, LogError, "disque dur : f_sync impossible");
		}
	}
}

static boolean IsOpenHDFile (const TCHAR *pFatPath)
{
	FIL File;
	if (__real_f_open (&File, pFatPath, FA_READ) != FR_OK)
	{
		return FALSE;			// absent, ou dossier
	}
	boolean bFound = FALSE;
	for (int i = 0; i < HD_FILES; i++)	// même entrée de dossier
	{
		FIL *p = s_pHDFile[i];
		bFound |= p != 0 && p->dir_sect == File.dir_sect && p->dir_ptr == File.dir_ptr;
	}
	__real_f_close (&File);
	return bFound;
}

static FRESULT OpenHDFile (FIL *fp, const TCHAR *pFatPath, BYTE Mode)
{
	SyncHDFiles ();			// taille à jour si le fichier est déjà ouvert
	if (!(Mode & WriteModes))
	{
		return __real_f_open (fp, pFatPath, Mode);
	}
	if (IsOpenHDFile (pFatPath))
	{
		// second accès : en lecture seulement
		return Mode & (WriteModes & ~FA_WRITE) ? FR_DENIED : __real_f_open (fp, pFatPath, FA_READ);
	}
	int i = HDFileSlot (0);
	if (i < 0)
	{
		return FR_TOO_MANY_OPEN_FILES;
	}
	FRESULT Result = __real_f_open (fp, pFatPath, Mode);
	if (Result == FR_OK)
	{
		s_pHDFile[i] = fp;
		// création : l'entrée du dossier peut n'être encore que dans fs->win. Une simple
		// ouverture ne modifie rien (Hatari ouvre ainsi les fichiers que le ST veut lire)
		if (Mode & (WriteModes & ~FA_WRITE))
		{
			DiskCache_Touch ();
		}
	}
	return Result;
}

// f_write et f_truncate peuvent ne modifier que le FIL : le cache doit le savoir
static void TouchHDFile (FIL *fp)
{
	if (HDFileSlot (fp) >= 0)
	{
		DiskCache_Touch ();
	}
}

// --- fonctions redirigées ---------------------------------------------------------------------

struct TArgs
{
	FIL *fp;
	DIR *dp;
	FILINFO *fno;
	const void *pIn;
	void *pOut;
	UINT n;
	UINT *pn;
	FSIZE_t ofs;
	BYTE mode;
	TCHAR Path[PATH_MAX_LEN];
	TCHAR Path2[PATH_MAX_LEN];
};

FRESULT __wrap_f_open (FIL *fp, const TCHAR *path, BYTE mode)
{
	Note ("f_open", path);
	TArgs a;
	a.fp = fp;
	a.mode = mode;
	TVolume Volume = Translate (path, a.Path);
	if ((mode & WriteModes) && WriteRefused (Volume, a.Path))
	{
		return FR_WRITE_PROTECTED;
	}
	if (Volume == VolumeHD)
	{
		return Call ([] (void *p) { TArgs *a = (TArgs *) p; return OpenHDFile (a->fp, a->Path, a->mode); }, &a);
	}
	return Call ([] (void *p) { TArgs *a = (TArgs *) p; return __real_f_open (a->fp, a->Path, a->mode); }, &a);
}

FRESULT __wrap_f_close (FIL *fp)
{
	Note ("f_close", 0);
	return Call ([] (void *p)
	{
		int i = HDFileSlot ((FIL *) p);
		if (i >= 0)
		{
			s_pHDFile[i] = 0;
		}
		return __real_f_close ((FIL *) p);
	}, fp);
}

FRESULT __wrap_f_read (FIL *fp, void *buff, UINT btr, UINT *br)
{
	Note ("f_read", 0);
	TArgs a;
	a.fp = fp; a.pOut = buff; a.n = btr; a.pn = br;
	return Call ([] (void *p) { TArgs *a = (TArgs *) p; return __real_f_read (a->fp, a->pOut, a->n, a->pn); }, &a);
}

FRESULT __wrap_f_write (FIL *fp, const void *buff, UINT btw, UINT *bw)
{
	Note ("f_write", 0);
	TArgs a;
	a.fp = fp; a.pIn = buff; a.n = btw; a.pn = bw;
	return Call ([] (void *p) { TArgs *a = (TArgs *) p; TouchHDFile (a->fp); return __real_f_write (a->fp, a->pIn, a->n, a->pn); }, &a);
}

FRESULT __wrap_f_lseek (FIL *fp, FSIZE_t ofs)
{
	Note ("f_lseek", 0);
	TArgs a;
	a.fp = fp; a.ofs = ofs;
	return Call ([] (void *p) { 
		TArgs *a = (TArgs *) p;
		if (a->ofs > f_size (a->fp))
		{
			TouchHDFile (a->fp);	// agrandit le fichier
		}
		return __real_f_lseek (a->fp, a->ofs);
	}, &a);
}

FRESULT __wrap_f_truncate (FIL *fp)
{
	Note ("f_truncate", 0);
	return Call ([] (void *p) { TouchHDFile ((FIL *) p); return __real_f_truncate ((FIL *) p); }, fp);
}

FRESULT __wrap_f_sync (FIL *fp)
{
	Note ("f_sync", 0);
	return Call ([] (void *p) { return __real_f_sync ((FIL *) p); }, fp);
}

// dossiers ouverts sur la racine de la carte : « usb » puis « hd » ajoutés en fin de liste
#define ROOT_DIRS	4
static DIR *volatile s_pRootDir[ROOT_DIRS];
static volatile int s_nListed[ROOT_DIRS];	// nombre de dossiers virtuels déjà donnés

static int RootDirSlot (DIR *dp)
{
	for (int i = 0; i < ROOT_DIRS; i++)
	{
		if (s_pRootDir[i] == dp)
		{
			return i;
		}
	}
	return -1;
}

FRESULT __wrap_f_opendir (DIR *dp, const TCHAR *path)
{
	Note ("f_opendir", path);
	TArgs a;
	a.dp = dp;
	TVolume Volume = Translate (path, a.Path);
	FRESULT Result = Call ([] (void *p) { TArgs *a = (TArgs *) p; return __real_f_opendir (a->dp, a->Path); }, &a);
	if (Result == FR_OK && Volume == VolumeSD && strchr (a.Path, ':') == 0 && IsRoot (a.Path))
	{
		int i = RootDirSlot (0);
		if (i >= 0)
		{
			s_nListed[i] = 0;
			s_pRootDir[i] = dp;
		}
	}
	return Result;
}

FRESULT __wrap_f_closedir (DIR *dp)
{
	Note ("f_closedir", 0);
	int i = RootDirSlot (dp);
	if (i >= 0)
	{
		s_pRootDir[i] = 0;
	}
	return Call ([] (void *p) { return __real_f_closedir ((DIR *) p); }, dp);
}

FRESULT __wrap_f_readdir (DIR *dp, FILINFO *fno)
{
	Note ("f_readdir", 0);
	TArgs a;
	a.dp = dp; a.fno = fno;
	FRESULT Result = Call ([] (void *p) { TArgs *a = (TArgs *) p; return __real_f_readdir (a->dp, a->fno); }, &a);
	int i;
	if (fno == 0)
	{
		// retour au début du dossier : newlib le demande avant la première lecture. Pas de
		// FILINFO à lire ni à remplir (sinon écriture à l'adresse 0, vecteurs d'exception)
		if (Result == FR_OK && (i = RootDirSlot (dp)) >= 0)
		{
			s_nListed[i] = 0;
		}
		return Result;
	}
	if (   Result == FR_OK && fno->fname[0] == '\0'
	    && (i = RootDirSlot (dp)) >= 0 && s_nListed[i] < (s_nHDSlot >= 0 ? 2 : 1))
	{
		const char *pName = s_nListed[i] == 0 ? "usb" : "hd";
		s_nListed[i] = s_nListed[i] + 1;
		memset (fno, 0, sizeof *fno);
		strcpy (fno->fname, pName);
		fno->fattrib = AM_DIR;
	}
	return Result;
}

FRESULT __wrap_f_mkdir (const TCHAR *path)
{
	Note ("f_mkdir", path);
	TArgs a;
	TVolume Volume = Translate (path, a.Path);
	if (Volume == VolumeUSB || WriteRefused (Volume, a.Path))
	{
		return FR_WRITE_PROTECTED;
	}
	return Call ([] (void *p) { return __real_f_mkdir (((TArgs *) p)->Path); }, &a);
}

FRESULT __wrap_f_unlink (const TCHAR *path)
{
	Note ("f_unlink", path);
	TArgs a;
	TVolume Volume = Translate (path, a.Path);
	if (WriteRefused (Volume, a.Path))
	{
		return FR_WRITE_PROTECTED;
	}
	if (Volume == VolumeHD)
	{
		// fichiers seulement : f_unlink effacerait aussi un dossier vide (FatProxy_RemoveDir)
		return Call ([] (void *p)
		{
			TArgs *a = (TArgs *) p;
			FILINFO Info;
			FRESULT Result = __real_f_stat (a->Path, &Info);
			if (Result != FR_OK)
			{
				return Result;
			}
			if ((Info.fattrib & AM_DIR) || IsOpenHDFile (a->Path))
			{
				return FR_DENIED;
			}
			return __real_f_unlink (a->Path);
		}, &a);
	}
	return Call ([] (void *p) { return __real_f_unlink (((TArgs *) p)->Path); }, &a);
}

FRESULT __wrap_f_rename (const TCHAR *path_old, const TCHAR *path_new)
{
	Note ("f_rename", path_old);
	TArgs a;
	TVolume Old = Translate (path_old, a.Path);
	TVolume New = Translate (path_new, a.Path2);
	if (WriteRefused (Old, a.Path) || WriteRefused (New, a.Path2))
	{
		return FR_WRITE_PROTECTED;
	}
	if (Old != New)			// FatFs ignorerait le volume du nouveau nom
	{
		return FR_INVALID_DRIVE;
	}
	if (Old == VolumeHD)
	{
		return Call ([] (void *p)
		{
			TArgs *a = (TArgs *) p;
			// dossier déplacé dans lui-même : FatFs ne le voit pas et le détacherait du volume
			size_t n = strlen (a->Path);
			if (strncasecmp (a->Path, a->Path2, n) == 0 && a->Path2[n] == '/')
			{
				return FR_DENIED;
			}
			if (IsOpenHDFile (a->Path))
			{
				return FR_DENIED;
			}
			return __real_f_rename (a->Path, a->Path2);
		}, &a);
	}
	return Call ([] (void *p) { TArgs *a = (TArgs *) p; return __real_f_rename (a->Path, a->Path2); }, &a);
}

static u32 s_LastDate;		// date FAT du dernier f_stat (cœur 1), 0 : aucune

FRESULT __wrap_f_stat (const TCHAR *path, FILINFO *fno)
{
	Note ("f_stat", path);
	TArgs a;
	a.fno = fno;
	Translate (path, a.Path);
	s_LastDate = 0;
	if (IsRoot (a.Path))
	{
		// racine d'un volume : dossier s'il est monté (f_opendir réussit)
		return Call ([] (void *p)
		{
			TArgs *a = (TArgs *) p;
			DIR Dir;
			FRESULT Result = __real_f_opendir (&Dir, a->Path);
			if (Result != FR_OK)
			{
				return Result;
			}
			__real_f_closedir (&Dir);
			memset (a->fno, 0, sizeof *a->fno);
			a->fno->fattrib = AM_DIR;
			return FR_OK;
		}, &a);
	}
	FRESULT Result = Call ([] (void *p) { TArgs *a = (TArgs *) p; return __real_f_stat (a->Path, a->fno); }, &a);
	if (Result == FR_OK)
	{
		s_LastDate = (u32) fno->fdate << 16 | fno->ftime;
	}
	return Result;
}

unsigned FatProxy_LastDate (void)
{
	return s_LastDate;
}

// --- ce que circle-newlib ne transmet pas (compat/posix.c) : renvoient 0 ou un errno ---

static int ToErrno (FRESULT Result)
{
	switch (Result)
	{
	case FR_OK:		return 0;
	case FR_NO_FILE:
	case FR_INVALID_NAME:	return ENOENT;
	case FR_NO_PATH:	return ENOTDIR;
	case FR_WRITE_PROTECTED: return EROFS;
	case FR_DENIED:		return EACCES;
	default:		return EIO;
	}
}

int FatProxy_RemoveDir (const char *pPath)
{
	Note ("rmdir", pPath);
	TArgs a;
	if (WriteRefused (Translate (pPath, a.Path), a.Path))
	{
		return EROFS;
	}
	return ToErrno (Call ([] (void *p)
	{
		TArgs *a = (TArgs *) p;
		FILINFO Info;
		FRESULT Result = __real_f_stat (a->Path, &Info);
		if (Result != FR_OK)
		{
			return Result;
		}
		return Info.fattrib & AM_DIR ? __real_f_unlink (a->Path) : FR_NO_PATH;
	}, &a));
}

int FatProxy_MakeCaptureDir (void)
{
	Note ("f_mkdir", CAPTURE_FOLDER);
	TArgs a;
	if (Translate ("/usb/" CAPTURE_FOLDER, a.Path) != VolumeUSB)
	{
		return ENOENT;
	}
	if (USBUnderCache ())
	{
		return EROFS;
	}
	return ToErrno (Call ([] (void *p)
	{
		FRESULT Result = __real_f_mkdir (((TArgs *) p)->Path);
		return Result == FR_EXIST ? FR_OK : Result;
	}, &a));
}

int FatProxy_SetReadOnly (const char *pPath, int bReadOnly)
{
	Note ("f_chmod", pPath);
	TArgs a;
	a.mode = bReadOnly ? AM_RDO : 0;
	if (WriteRefused (Translate (pPath, a.Path), a.Path))
	{
		return EROFS;
	}
	return ToErrno (Call ([] (void *p) { TArgs *a = (TArgs *) p; return f_chmod (a->Path, a->mode, AM_RDO); }, &a));
}

int FatProxy_SetDate (const char *pPath, unsigned nDate)
{
	Note ("f_utime", pPath);
	TArgs a;
	a.n = nDate;
	if (WriteRefused (Translate (pPath, a.Path), a.Path))
	{
		return EROFS;
	}
	return ToErrno (Call ([] (void *p)
	{
		TArgs *a = (TArgs *) p;
		// fichier encore ouvert : écrit maintenant, sinon f_close remettrait la date du jour
		SyncHDFiles ();
		FILINFO Info;
		memset (&Info, 0, sizeof Info);
		Info.fdate = (WORD) (a->n >> 16);
		Info.ftime = (WORD) a->n;
		return f_utime (a->Path, &Info);
	}, &a));
}

int FatProxy_FreeSpace (const char *pPath, unsigned *pTotalKB, unsigned *pFreeKB)
{
	Note ("f_getfree", pPath);
	TArgs a;
	UINT Size[2];
	a.pn = Size;
	Translate (pPath, a.Path);
	int nError = ToErrno (Call ([] (void *p)
	{
		TArgs *a = (TArgs *) p;
		FATFS *pFS;
		DWORD nFree;
		FRESULT Result = f_getfree (a->Path, &nFree, &pFS);
		if (Result == FR_OK)
		{
			a->pn[0] = (UINT) ((u64) (pFS->n_fatent - 2) * pFS->csize / 2);
			a->pn[1] = (UINT) ((u64) nFree * pFS->csize / 2);
		}
		return Result;
	}, &a));
	if (nError == 0)
	{
		*pTotalKB = Size[0];
		*pFreeKB = Size[1];
	}
	return nError;
}

int FatProxy_FlushHardDisk (void)
{
	Note ("vidage du disque dur", 0);
	return Call ([] (void *) { return FatProxy_FlushHardDiskNow () ? FR_OK : FR_DISK_ERR; }, 0) == FR_OK;
}

FRESULT __wrap_f_chdir (const TCHAR *path)
{
	Note ("f_chdir", path);
	TArgs a;
	Translate (path, a.Path);
	return Call ([] (void *p) { return __real_f_chdir (((TArgs *) p)->Path); }, &a);
}

FRESULT __wrap_f_getcwd (TCHAR *buff, UINT len)
{
	Note ("f_getcwd", 0);
	TArgs a;
	a.pOut = buff; a.n = len;
	FRESULT Result = Call ([] (void *p) { TArgs *a = (TArgs *) p; return __real_f_getcwd ((TCHAR *) a->pOut, a->n); }, &a);
	if (Result == FR_OK)
	{
		// « SD:/x » → « /x », « USB:/x » ou « USB2:/x » → « /usb/x » ou « /hd/x »
		TCHAR *pColon = strchr (buff, ':');
		if (pColon != 0)
		{
			const char *pPrefix = "";
			for (int i = 0; i < SUPPORTS; i++)
			{
				if (strncmp (buff, VolumeName[i], strlen (VolumeName[i])) == 0)
				{
					pPrefix = i == s_nUSBSlot ? "/usb" : "/hd";
				}
			}
			TCHAR Rest[PATH_MAX_LEN];
			strncpy (Rest, pColon + 1, sizeof Rest - 1);
			Rest[sizeof Rest - 1] = '\0';
			if (Rest[0] != '/')
			{
				memmove (Rest + 1, Rest, sizeof Rest - 1);
				Rest[0] = '/';
				Rest[sizeof Rest - 1] = '\0';
			}
			snprintf (buff, len, "%s%s", pPrefix,
				  *pPrefix != '\0' && Rest[1] == '\0' ? "" : Rest);
		}
	}
	return Result;
}

// --- supports USB (cœur 0) ----------------------------------------------------------------------

static void USBRemovedHandler (CDevice *pDevice, void *pContext)
{
	((TSupport *) pContext)->bRemoved = TRUE;	// démonté dans FatProxy_UpdateDevices (pas ici)
}

// --- cache de secteurs du disque dur (diskcache.c), cœur 0 ---

#define CACHE_LINES	256		// de 128 Ko : 32 Mo

void DiskCache_SyncFiles (void)
{
	SyncHDFiles ();
}

void DiskCache_Progress (void)
{
	HOST_BEAT0 ("cache du disque dur : écriture");	// un vidage peut durer plusieurs secondes
}

int FatProxy_FlushHardDiskNow (void)
{
	unsigned nSectors = g_DiskCacheStats.nSectorsWritten;
	boolean bDirty = DiskCache_IsDirty ();
	if (!DiskCache_Flush ())
	{
		CLogger::Get ()->Write (From, LogError, "disque dur : écriture impossible, %u secteurs en"
					" attente", DiskCache_DirtySectors ());
		return 0;
	}
	if (bDirty)
	{
		CLogger::Get ()->Write (From, LogNotice, "disque dur : %u secteurs écrits",
					g_DiskCacheStats.nSectorsWritten - nSectors);
	}
	return 1;
}

void FatProxy_PollHardDisk (void)
{
	static unsigned s_nStart;		// secteurs écrits avant ce vidage
	static boolean s_bActive;
	if (!s_bActive)
	{
		s_nStart = g_DiskCacheStats.nSectorsWritten;
	}
	int nResult = DiskCache_Poll (CTimer::Get ()->GetTicks () * (1000 / HZ));
	if (nResult < 0)
	{
		s_bActive = FALSE;
		CLogger::Get ()->Write (From, LogError, "disque dur : erreur d'écriture, nouvel essai dans"
					" %u s", DISKCACHE_IDLE_MS / 1000);
	}
	else if (nResult > 0)
	{
		s_bActive = DiskCache_IsDirty ();
		if (!s_bActive)
		{
			CLogger::Get ()->Write (From, LogNotice, "disque dur : %u secteurs écrits",
						g_DiskCacheStats.nSectorsWritten - s_nStart);
		}
	}
}

// support à mettre en cache : celui du disque dur s'il est distinct de la clé des disquettes,
// ou s'il est le même et que l'émulation du disque dur y est active (aucune disquette ni
// capture alors : règle de benchinfo.c) ; sinon -1 (la relecture de contrôle de disksave.c
// lirait le cache)
static int CacheSlot (void)
{
	if (s_nHDSlot < 0)
	{
		return -1;
	}
	return s_nHDSlot != s_nUSBSlot || s_bHDActive ? s_nHDSlot : -1;
}

static void SetCache (int nSlot)
{
	if (nSlot == s_nCacheSlot)
	{
		return;
	}
	if (s_nCacheSlot >= 0)
	{
		if (!DiskCache_Flush ())
		{
			CLogger::Get ()->Write (From, LogError, "cache du disque dur : vidage impossible");
		}
		DiskCache_Disable ();
		s_nCacheSlot = -1;
	}
	if (nSlot >= 0)
	{
		if (DiskCache_Enable (&s_Support[nSlot].FileSystem, CACHE_LINES))
		{
			s_nCacheSlot = nSlot;
			CLogger::Get ()->Write (From, LogNotice, "cache du disque dur : %u Ko sur %s",
						CACHE_LINES * DISKCACHE_LINE_SECTORS / 2, VolumeName[nSlot]);
		}
		else
		{
			CLogger::Get ()->Write (From, LogWarning, "cache du disque dur : pas assez de"
						" mémoire, accès directs");
		}
	}
}

void FatProxy_LogCache (void)
{
	const TDiskCacheStats *p = &g_DiskCacheStats;
	CLogger::Get ()->Write (From, LogNotice, "cache du disque dur : %s, %u accès trouvés, %u lignes"
				" lues, %u secteurs à écrire, %u écrits, %u vidages, %u erreurs",
				s_nCacheSlot >= 0 ? VolumeName[s_nCacheSlot] : "arrêté", p->nHits,
				p->nMisses, DiskCache_DirtySectors (), p->nSectorsWritten, p->nCommits,
				p->nErrors);
}

// qui est /usb, qui est /hd (voir en tête de fichier)
static void AssignRoles (void)
{
	static boolean s_bSeparate;	// deux supports distincts ont déjà été vus
	int nUSB = -1, nHD = -1;
	boolean bAmbiguous = FALSE;

	for (int i = 0; i < SUPPORTS; i++)
	{
		if (!s_Support[i].bMounted)
		{
			continue;
		}
		if (s_Support[i].bHardDisk)
		{
			bAmbiguous = nHD >= 0;
			nHD = nHD < 0 ? i : nHD;
		}
		else if (nUSB < 0)
		{
			nUSB = i;
		}
		else
		{
			CLogger::Get ()->Write (From, LogWarning, "deux supports USB sans dossier "
						HD_FOLDER " : %s ignoré", VolumeName[i]);
		}
	}

	if (bAmbiguous)
	{
		CLogger::Get ()->Write (From, LogError, "deux supports USB avec un dossier " HD_FOLDER
					" : pas de /hd ; renommer celui de la clé des disquettes");
		nUSB = nHD;
		nHD = -1;
	}
	else if (nUSB >= 0 && nHD >= 0)
	{
		s_bSeparate = TRUE;
	}
	else if (nUSB < 0 && !s_bSeparate)
	{
		// un seul support pour tout. Plus après en avoir vu deux : si la clé des disquettes
		// est retirée, /usb ne doit pas désigner le disque dur (enregistrement à F12)
		nUSB = nHD;
	}

	s_nUSBSlot = nUSB;
	s_nHDSlot = nHD;
	SetCache (CacheSlot ());
	CLogger::Get ()->Write (From, LogNotice, "/usb (disquettes) = %s, /hd (disque dur) = %s%s", nUSB >= 0 ? VolumeName[nUSB] : "absent",
				nHD >= 0 ? VolumeName[nHD] : "absent",
				nHD >= 0 && s_nCacheSlot < 0 ? ", lecture seule" : "");
}

// cœur 1, à la fin de chaque Configuration_Apply : le cache suit l'état du disque dur
// (vidé et arrêté avant qu'une disquette puisse être insérée depuis ce support)
void FatProxy_SetHardDiskActive (int bActive)
{
	struct TActive { boolean bActive; } a = {bActive != 0};
	Call ([] (void *p)
	{
		s_bHDActive = ((TActive *) p)->bActive;
		SetCache (CacheSlot ());
		return FR_OK;
	}, &a);
}

void FatProxy_UpdateDevices (void)
{
	boolean bChanged = FALSE;

	for (int i = 0; i < SUPPORTS; i++)
	{
		TSupport *p = &s_Support[i];
		if (p->bRemoved)
		{
			p->bRemoved = FALSE;
			if (i == s_nCacheSlot)
			{
				s_nCacheSlot = -1;
				boolean bDirty = DiskCache_IsDirty ();
				unsigned nLost = DiskCache_Disable ();
				memset (s_pHDFile, 0, sizeof s_pHDFile);	// FIL périmés
				if (bDirty)
				{
					CLogger::Get ()->Write (From, LogError, "support du disque dur retiré"
								" avant vidage : %u secteurs perdus", nLost);
				}
			}
			p->pDevice = 0;
			p->bMounted = FALSE;
			p->bHardDisk = FALSE;
			f_mount (0, VolumeName[i], 0);
			bChanged = TRUE;
			CLogger::Get ()->Write (From, LogNotice, "support USB retiré, %s démonté",
						VolumeName[i]);
		}

		if (p->pDevice != 0)
		{
			continue;
		}
		p->pDevice = CDeviceNameService::Get ()->GetDevice (DeviceName[i], TRUE);
		if (p->pDevice == 0)
		{
			continue;
		}

		p->pDevice->RegisterRemovedHandler (USBRemovedHandler, p);
		FRESULT Result = f_mount (&p->FileSystem, VolumeName[i], 1);
		if (Result != FR_OK)
		{
			CLogger::Get ()->Write (From, LogError, "support USB %s : montage impossible"
						" (FatFs %d ; FAT32 et table MBR attendus)",
						DeviceName[i], Result);
			continue;
		}

		TCHAR Path[32];
		FILINFO Info;
		snprintf (Path, sizeof Path, "%s/" HD_FOLDER, VolumeName[i]);
		p->bHardDisk = __real_f_stat (Path, &Info) == FR_OK && (Info.fattrib & AM_DIR);
		p->bMounted = TRUE;
		bChanged = TRUE;
		CLogger::Get ()->Write (From, LogNotice, "support USB %s monté sur %s%s", DeviceName[i],
					VolumeName[i], p->bHardDisk ? ", dossier " HD_FOLDER " présent" : "");
	}

	if (bChanged)
	{
		AssignRoles ();
	}
}
