/*
 * diskcache.c : cache de secteurs placé entre FatFs et le pilote (--wrap=disk_read, disk_write,
 * disk_ioctl), pour un seul volume ; les autres volumes passent directement.
 *
 * Lecture : une ligne entière (128 Ko) est lue au premier accès. Écriture : en mémoire
 * seulement ; le support est mis à jour par DiskCache_Poll ou DiskCache_Flush.
 *
 * Ordre d'écriture d'un vidage : contenu des fichiers (et secteurs vides des nouveaux
 * dossiers), puis dossiers et FSInfo, puis FAT. Aucun ordre n'est sûr à tous les instants
 * (une création voudrait la FAT d'abord, une suppression les dossiers d'abord) ; celui-ci est
 * le meilleur des quatre essayés sur PC avec une coupure à chaque secteur (2026-12) : 3 % des
 * points de coupure laissent une anomalie (chaîne partagée ou absente), tous pendant l'écriture
 * des dossiers et de la FAT, contre 17 à 40 % par adresses croissantes. Les dossiers et la FAT
 * sont reconnus à leur tampon : FatFs les écrit toujours depuis fs->win, le contenu des
 * fichiers jamais. Ils doivent partir sans écriture de FatFs au milieu ; le contenu, non.
 */
#include "diskcache.h"
#include <fatfs/diskio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR		512
#define LINE		DISKCACHE_LINE_SECTORS
#define LINE_BYTES	(LINE * SECTOR)
#define MAX_GAP		16		/* secteurs propres réécrits pour réunir deux écritures (8 Ko) */
#define NO_LINE		0xFFFFFFFFu

DRESULT __real_disk_read (BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT __real_disk_write (BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count);
DRESULT __real_disk_ioctl (BYTE pdrv, BYTE cmd, void *buff);
DRESULT __wrap_disk_read (BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT __wrap_disk_write (BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count);
DRESULT __wrap_disk_ioctl (BYTE pdrv, BYTE cmd, void *buff);

typedef struct
{
	uint32_t nNumber;		/* secteur / LINE ; NO_LINE : libre */
	uint32_t nLastUse;
	uint16_t nData, nMeta;		/* secteurs à écrire, par sorte */
	uint8_t Data[LINE / 8];		/* à écrire : contenu */
	uint8_t Meta[LINE / 8];		/* à écrire : FAT, dossiers, FSInfo */
	uint8_t *pBuffer;
} TLine;

TDiskCacheStats g_DiskCacheStats;

static FATFS *s_pFS;			/* 0 : cache arrêté */
static BYTE s_nDrive;
static LBA_t s_nSectors;		/* taille du support */
static TLine *s_pLine;
static unsigned s_nLines;
static TLine *s_pLast;			/* dernière ligne utilisée */
static uint32_t s_nUse;
static unsigned s_nDirtyData, s_nDirtyMeta;

/* pour DiskCache_Poll */
static unsigned s_nWriteSeq, s_nSeenSeq, s_nLastWriteMs, s_nErrorMs;
static int s_bWasDirty, s_bFlushing, s_bError;
static volatile int s_nSecondsLeft;
static int s_bPending;			/* modifié depuis le dernier vidage complet */

#define BIT(map, i)	((map)[(i) >> 3] & (1 << ((i) & 7)))
#define SET(map, i)	((map)[(i) >> 3] |= (uint8_t) (1 << ((i) & 7)))
#define CLR(map, i)	((map)[(i) >> 3] &= (uint8_t) ~(1 << ((i) & 7)))

static void MarkClean (TLine *p, unsigned i)
{
	if (BIT (p->Data, i))
	{
		CLR (p->Data, i);
		p->nData--;
		s_nDirtyData--;
	}
	if (BIT (p->Meta, i))
	{
		CLR (p->Meta, i);
		p->nMeta--;
		s_nDirtyMeta--;
	}
}

static void MarkDirty (TLine *p, unsigned i, int bMeta)
{
	MarkClean (p, i);
	if (bMeta)
	{
		SET (p->Meta, i);
		p->nMeta++;
		s_nDirtyMeta++;
	}
	else
	{
		SET (p->Data, i);
		p->nData++;
		s_nDirtyData++;
	}
}

/* --- écriture sur le support -------------------------------------------------------------- */

static int IsFAT (LBA_t nSector)
{
	return nSector - s_pFS->fatbase < (LBA_t) s_pFS->fsize * s_pFS->n_fats;
}

static int DeviceWrite (const uint8_t *pBuffer, LBA_t nSector, unsigned nCount)
{
	DiskCache_Progress ();
	g_DiskCacheStats.nWrites++;
	g_DiskCacheStats.nSectorsWritten += nCount;
	if (__real_disk_write (s_nDrive, pBuffer, nSector, nCount) == RES_OK)
		return 1;
	g_DiskCacheStats.nErrors++;
	return 0;
}

static int DeviceRead (uint8_t *pBuffer, LBA_t nSector, unsigned nCount)
{
	g_DiskCacheStats.nReads++;
	if (__real_disk_read (s_nDrive, pBuffer, nSector, nCount) == RES_OK)
		return 1;
	g_DiskCacheStats.nErrors++;
	return 0;
}

typedef enum { StepData, StepDirs, StepFAT } TStep;

/* le secteur i de la ligne est-il à écrire à cette étape ? */
static int Wanted (const TLine *p, unsigned i, TStep Step)
{
	if (Step == StepData)
		return BIT (p->Data, i) != 0;
	if (!BIT (p->Meta, i))
		return 0;
	int bFAT = IsFAT ((LBA_t) p->nNumber * LINE + i);
	return Step == StepDirs ? !bFAT : bFAT;
}

/* écrit les secteurs [nFirst, nEnd[ d'une ligne */
static int WriteRun (TLine *p, unsigned nFirst, unsigned nEnd)
{
	LBA_t nSector = (LBA_t) p->nNumber * LINE + nFirst;
	uint8_t *pBuffer = p->pBuffer + nFirst * SECTOR;
	unsigned nCount = nEnd - nFirst;

	if (!DeviceWrite (pBuffer, nSector, nCount))
		return 0;
	for (unsigned i = nFirst; i < nEnd; i++)
		MarkClean (p, i);
	return 1;
}

static int WriteLine (TLine *p, TStep Step)
{
	unsigned i = 0;
	while (i < LINE)
	{
		if (!Wanted (p, i, Step))
		{
			i++;
			continue;
		}
		/* suite de secteurs à écrire ; un petit trou de secteurs propres est comblé, jamais un
		 * secteur qui attend une autre étape */
		unsigned nFirst = i, nEnd = i + 1;
		for (i = nEnd; i < LINE && i - nEnd <= MAX_GAP; i++)
		{
			if (Wanted (p, i, Step))
				nEnd = i + 1;
			else if (BIT (p->Data, i) || BIT (p->Meta, i))
				break;
		}
		i = nEnd;
		if (!WriteRun (p, nFirst, nEnd))
			return 0;
	}
	return 1;
}

/* ligne de plus petit numéro > nAfter (ou la première, NO_LINE) à écrire */
static TLine *NextLine (uint32_t nAfter, int bMeta)
{
	TLine *pBest = 0;
	for (unsigned i = 0; i < s_nLines; i++)
	{
		TLine *p = &s_pLine[i];
		if (   (bMeta ? p->nMeta : p->nData) != 0
		    && (nAfter == NO_LINE || p->nNumber > nAfter)
		    && (pBest == 0 || p->nNumber < pBest->nNumber))
			pBest = p;
	}
	return pBest;
}

static int WriteStep (TStep Step)
{
	uint32_t nAfter = NO_LINE;
	TLine *p;
	while ((p = NextLine (nAfter, Step != StepData)) != 0)
	{
		nAfter = p->nNumber;
		if (!WriteLine (p, Step))
			return 0;
	}
	return 1;
}

static int Commit (void)
{
	if (s_nDirtyData + s_nDirtyMeta == 0)
		return 1;
	g_DiskCacheStats.nCommits++;
	return WriteStep (StepData) && WriteStep (StepDirs) && WriteStep (StepFAT);
}

/* --- lignes ------------------------------------------------------------------------------- */

static TLine *FreeLine (void)
{
	TLine *pClean = 0, *pData = 0;
	for (unsigned i = 0; i < s_nLines; i++)
	{
		TLine *p = &s_pLine[i];
		if (p->nNumber == NO_LINE)
			return p;
		if (p->nMeta != 0)
			continue;
		TLine **pp = p->nData == 0 ? &pClean : &pData;
		if (*pp == 0 || s_nUse - p->nLastUse > s_nUse - (*pp)->nLastUse)
			*pp = p;
	}
	if (pClean != 0)
		return pClean;
	/* cache plein : écrire du contenu plus tôt est sans danger */
	if (pData != 0)
		return WriteLine (pData, StepData) ? pData : 0;
	/* que des métadonnées, au milieu d'une opération de FatFs : vidage sans f_sync */
	g_DiskCacheStats.nForced++;
	if (!Commit ())
		return 0;
	pClean = &s_pLine[0];
	for (unsigned i = 1; i < s_nLines; i++)
	{
		if (s_nUse - s_pLine[i].nLastUse > s_nUse - pClean->nLastUse)
			pClean = &s_pLine[i];
	}
	return pClean;
}

/* bLoad = 0 : la ligne va être entièrement écrite */
static TLine *GetLine (uint32_t nNumber, int bLoad)
{
	TLine *p = s_pLast;
	if (p == 0 || p->nNumber != nNumber)
	{
		p = 0;
		for (unsigned i = 0; i < s_nLines && p == 0; i++)
		{
			if (s_pLine[i].nNumber == nNumber)
				p = &s_pLine[i];
		}
	}

	if (p != 0)
	{
		g_DiskCacheStats.nHits++;
	}
	else
	{
		g_DiskCacheStats.nMisses++;
		p = FreeLine ();
		if (p == 0)
			return 0;
		p->nNumber = NO_LINE;
		LBA_t nFirst = (LBA_t) nNumber * LINE;
		unsigned nCount = s_nSectors - nFirst < LINE ? (unsigned) (s_nSectors - nFirst) : LINE;
		if (bLoad && !DeviceRead (p->pBuffer, nFirst, nCount))
			return 0;
		p->nNumber = nNumber;
	}

	p->nLastUse = ++s_nUse;
	s_pLast = p;
	return p;
}

/* --- appels de FatFs ---------------------------------------------------------------------- */

static int OutOfRange (LBA_t nSector, UINT nCount)
{
	return nSector >= s_nSectors || nCount > s_nSectors - nSector;
}

DRESULT __wrap_disk_read (BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
	if (s_pFS == 0 || pdrv != s_nDrive)
		return __real_disk_read (pdrv, buff, sector, count);
	if (OutOfRange (sector, count))
		return RES_PARERR;

	while (count > 0)
	{
		unsigned i = sector % LINE;
		unsigned n = LINE - i < count ? LINE - i : count;
		TLine *p = GetLine ((uint32_t) (sector / LINE), 1);
		if (p == 0)
			return RES_ERROR;
		memcpy (buff, p->pBuffer + i * SECTOR, n * SECTOR);
		buff += n * SECTOR;
		sector += n;
		count -= n;
	}
	return RES_OK;
}

static int IsZero (const BYTE *p)
{
	for (unsigned i = 0; i < SECTOR; i++)
	{
		if (p[i] != 0)
			return 0;
	}
	return 1;
}

DRESULT __wrap_disk_write (BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
	if (s_pFS == 0 || pdrv != s_nDrive)
		return __real_disk_write (pdrv, buff, sector, count);
	if (OutOfRange (sector, count))
		return RES_PARERR;

	/* secteur de dossier vide : nouveau dossier, à écrire avant l'entrée qui y mène */
	int bMeta = buff == s_pFS->win && (IsFAT (sector) || !IsZero (buff));
	g_DiskCacheStats.nSectorsIn += count;
	DiskCache_Touch ();

	while (count > 0)
	{
		unsigned i = sector % LINE;
		unsigned n = LINE - i < count ? LINE - i : count;
		TLine *p = GetLine ((uint32_t) (sector / LINE), n != LINE);
		if (p == 0)
			return RES_ERROR;
		memcpy (p->pBuffer + i * SECTOR, buff, n * SECTOR);
		for (unsigned j = i; j < i + n; j++)
			MarkDirty (p, j, bMeta);
		buff += n * SECTOR;
		sector += n;
		count -= n;
	}
	return RES_OK;
}

DRESULT __wrap_disk_ioctl (BYTE pdrv, BYTE cmd, void *buff)
{
	/* f_sync et f_close demandent de tout écrire : c'est justement ce que le cache diffère */
	if (s_pFS != 0 && pdrv == s_nDrive && cmd == CTRL_SYNC)
		return RES_OK;
	return __real_disk_ioctl (pdrv, cmd, buff);
}

/* --- appels de l'hôte --------------------------------------------------------------------- */

int DiskCache_Enable (FATFS *pFS, unsigned nLines)
{
	DiskCache_Disable ();

	LBA_t nSectors = 0;
	if (   __real_disk_ioctl (pFS->pdrv, GET_SECTOR_COUNT, &nSectors) != RES_OK
	    || nSectors == 0)
		return 0;

	if (s_pLine == 0)		/* gardé ensuite, même cache arrêté */
	{
		TLine *pLine = calloc (nLines, sizeof *pLine);
		/* lignes alignées sur 64 octets : le pilote USB les transfère sans copie */
		uint8_t *pMemory = malloc ((size_t) nLines * LINE_BYTES + 63);
		if (pLine == 0 || pMemory == 0)
		{
			free (pLine);
			free (pMemory);
			return 0;
		}
		pMemory += -(uintptr_t) pMemory & 63;
		for (unsigned i = 0; i < nLines; i++)
			pLine[i].pBuffer = pMemory + (size_t) i * LINE_BYTES;
		s_pLine = pLine;
		s_nLines = nLines;
	}
	for (unsigned i = 0; i < s_nLines; i++)
	{
		uint8_t *pBuffer = s_pLine[i].pBuffer;
		memset (&s_pLine[i], 0, sizeof s_pLine[i]);
		s_pLine[i].pBuffer = pBuffer;
		s_pLine[i].nNumber = NO_LINE;
	}

	s_nDrive = pFS->pdrv;
	s_nSectors = nSectors;
	s_pLast = 0;
	s_nDirtyData = s_nDirtyMeta = 0;
	s_bWasDirty = s_bFlushing = s_bError = s_bPending = 0;
	s_nSeenSeq = s_nWriteSeq;
	memset (&g_DiskCacheStats, 0, sizeof g_DiskCacheStats);
	s_pFS = pFS;
	return 1;
}

unsigned DiskCache_Disable (void)
{
	unsigned nLost = s_pFS != 0 ? DiskCache_DirtySectors () : 0;
	s_pFS = 0;
	s_nDirtyData = s_nDirtyMeta = 0;
	s_bPending = 0;
	return nLost;
}

unsigned DiskCache_DirtySectors (void)
{
	return s_nDirtyData + s_nDirtyMeta;
}

int DiskCache_IsDirty (void)
{
	return s_bPending;
}

int DiskCache_SecondsLeft (void)
{
	return s_nSecondsLeft;
}

void DiskCache_Touch (void)
{
	if (s_pFS != 0)
	{
		s_bPending = 1;
		s_nWriteSeq++;
	}
}

int DiskCache_Flush (void)
{
	if (s_pFS == 0)
		return 1;
	DiskCache_SyncFiles ();
	int bOK = Commit ();
	if (bOK)
		s_bWasDirty = s_bFlushing = s_bError = s_bPending = 0;
	s_nSeenSeq = s_nWriteSeq;
	return bOK;
}

static unsigned Remaining (unsigned nNowMs, unsigned nSinceMs, unsigned nDelayMs)
{
	unsigned nElapsed = nNowMs - nSinceMs;
	return nElapsed < nDelayMs ? nDelayMs - nElapsed : 0;
}

int DiskCache_Poll (unsigned nNowMs)
{
	s_nSecondsLeft = 0;
	if (s_pFS == 0 || !s_bPending)
	{
		s_bWasDirty = s_bFlushing = 0;
		s_nSeenSeq = s_nWriteSeq;
		return 0;
	}

	if (!s_bWasDirty)
	{
		s_bWasDirty = 1;
		s_nLastWriteMs = nNowMs;
	}
	if (s_nSeenSeq != s_nWriteSeq)
	{
		s_nSeenSeq = s_nWriteSeq;
		s_nLastWriteMs = nNowMs;
	}

	if (s_bError)
	{
		unsigned nRetry = Remaining (nNowMs, s_nErrorMs, DISKCACHE_IDLE_MS);
		if (nRetry != 0)
		{
			s_nSecondsLeft = (int) ((nRetry + 999) / 1000);
			return 0;
		}
		s_bError = 0;
	}
	/* chaque écriture repousse l'échéance */
	unsigned nLeft = Remaining (nNowMs, s_nLastWriteMs, DISKCACHE_IDLE_MS);
	if (!s_bFlushing && nLeft != 0)
	{
		s_nSecondsLeft = (int) ((nLeft + 999) / 1000);
		return 0;
	}
	s_bFlushing = 1;

	TLine *p = NextLine (NO_LINE, 0);
	if (p != 0 ? WriteLine (p, StepData) : DiskCache_Flush ())
		return 1;

	s_bError = 1;
	s_nErrorMs = nNowMs;
	return -1;
}
