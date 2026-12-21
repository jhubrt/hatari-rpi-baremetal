/*
 * disksave.c : remplacement sûr d'un fichier par FatFs (voir disksave.h)
 *
 * Compilé sans -fno-short-enums, comme libfatfs.a (FRESULT est un enum). Sur le Pi, les
 * fonctions f_* sont exécutées par le cœur 0 (fatproxy.cpp), morceau par morceau : il
 * continue à servir l'USB et le son entre deux.
 */
#include "disksave.h"
#include <fatfs/ff.h>
#include <string.h>

#define CHUNK		32768
#define PATH_SIZE	256

static unsigned char s_Buffer[CHUNK] __attribute__ ((aligned (64)));
static FIL s_File;

unsigned DiskSave_CRC32 (unsigned nCRC, const void *pData, unsigned nSize)
{
	static unsigned Table[256];
	if (Table[1] == 0)
	{
		for (unsigned i = 0; i < 256; i++)
		{
			unsigned c = i;
			for (int k = 0; k < 8; k++)
				c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			Table[i] = c;
		}
	}

	const unsigned char *p = (const unsigned char *) pData;
	nCRC = ~nCRC;
	while (nSize--)
		nCRC = Table[(nCRC ^ *p++) & 0xFF] ^ (nCRC >> 8);
	return ~nCRC;
}

static int AddSuffix (char *pOut, const char *pPath, const char *pSuffix)
{
	if (strlen (pPath) + strlen (pSuffix) >= PATH_SIZE)
		return 0;
	strcpy (pOut, pPath);
	strcat (pOut, pSuffix);
	return 1;
}

/* Lit tout le fichier : CRC-32 et taille ; si pExpected != 0, *pSame = contenu identique */
static int ReadBack (const char *pPath, unsigned *pSize, unsigned *pCRC,
		     const unsigned char *pExpected, unsigned nExpected, int *pSame)
{
	unsigned nSize = 0, nCRC = 0;
	int bSame = 1;
	UINT nRead;

	FRESULT r = f_open (&s_File, pPath, FA_READ);
	if (r == FR_NO_FILE || r == FR_NO_PATH)
		return DISKSAVE_MISSING;
	if (r != FR_OK)
		return DISKSAVE_IO;

	do
	{
		if (f_read (&s_File, s_Buffer, CHUNK, &nRead) != FR_OK)
		{
			f_close (&s_File);
			return DISKSAVE_IO;
		}
		nCRC = DiskSave_CRC32 (nCRC, s_Buffer, nRead);
		if (pExpected != 0 && bSame)
			bSame = nSize + nRead <= nExpected
				&& memcmp (s_Buffer, pExpected + nSize, nRead) == 0;
		nSize += nRead;
	}
	while (nRead == CHUNK);
	f_close (&s_File);

	*pSize = nSize;
	*pCRC = nCRC;
	if (pSame != 0)
		*pSame = bSame && nSize == nExpected;
	return DISKSAVE_OK;
}

static int WriteAll (const char *pPath, const unsigned char *pData, unsigned nSize)
{
	if (f_open (&s_File, pPath, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
		return DISKSAVE_IO;

	int nResult = DISKSAVE_OK;
	for (unsigned nDone = 0; nDone < nSize && nResult == DISKSAVE_OK; )
	{
		UINT n = nSize - nDone < CHUNK ? nSize - nDone : CHUNK, nWritten;
		if (f_write (&s_File, pData + nDone, n, &nWritten) != FR_OK)
			nResult = DISKSAVE_IO;
		else if (nWritten != n)
			nResult = DISKSAVE_FULL;
		nDone += n;
	}
	if (f_close (&s_File) != FR_OK && nResult == DISKSAVE_OK)
		nResult = DISKSAVE_IO;
	return nResult;
}

/* Erreur pendant les renommages (ou lors d'un essai précédent) : l'ancienne version, restée
 * sous le nom .bak, reprend sa place si pPath n'existe plus */
static void PutBack (const char *pPath, const char *pBak)
{
	FILINFO Info;
	if (f_stat (pPath, &Info) == FR_NO_FILE)
		f_rename (pBak, pPath);
}

static int Replace (const char *pPath, const unsigned char *pData, unsigned nSize,
		    TDiskSaveRecord *pRecord)
{
	char Tmp[PATH_SIZE], Bak[PATH_SIZE];
	FILINFO Info;
	unsigned nOldSize, nOldCRC, nTmpSize, nTmpCRC;
	int bSame;

	if (!AddSuffix (Tmp, pPath, ".tmp") || !AddSuffix (Bak, pPath, ".bak"))
		return DISKSAVE_IO;

	FRESULT r = f_stat (pPath, &Info);
	if (   r == FR_NO_FILE && pRecord->bKnown
	    && ReadBack (Bak, &nOldSize, &nOldCRC, 0, 0, 0) == DISKSAVE_OK
	    && nOldSize == pRecord->nSize && nOldCRC == pRecord->nCRC)
	{
		PutBack (pPath, Bak);		/* essai précédent interrompu par une erreur */
		r = f_stat (pPath, &Info);
	}
	if (r == FR_NO_FILE || r == FR_NO_PATH || r == FR_NOT_ENABLED || r == FR_NOT_READY)
		return DISKSAVE_MISSING;
	if (r != FR_OK)
		return DISKSAVE_IO;
	if (Info.fattrib & AM_RDO)
		return DISKSAVE_READONLY;

	int nResult = ReadBack (pPath, &nOldSize, &nOldCRC, pData, nSize, &bSame);
	if (nResult != DISKSAVE_OK)
		return nResult;
	if (!bSame)
	{
		if (pRecord->bKnown && (pRecord->nSize != nOldSize || pRecord->nCRC != nOldCRC))
			return DISKSAVE_CHANGED;

		nResult = WriteAll (Tmp, pData, nSize);
		if (nResult == DISKSAVE_OK)
		{
			nResult = ReadBack (Tmp, &nTmpSize, &nTmpCRC, pData, nSize, &bSame);
			if (nResult == DISKSAVE_OK && !bSame)
				nResult = DISKSAVE_VERIFY;
		}
		if (nResult != DISKSAVE_OK)
		{
			f_unlink (Tmp);
			return nResult;
		}

		r = f_unlink (Bak);
		if (r != FR_OK && r != FR_NO_FILE)
			return DISKSAVE_IO;
		if (f_rename (pPath, Bak) != FR_OK || f_rename (Tmp, pPath) != FR_OK)
		{
			PutBack (pPath, Bak);
			return DISKSAVE_IO;
		}
	}

	pRecord->bKnown = 1;
	pRecord->nSize = nSize;
	pRecord->nCRC = DiskSave_CRC32 (0, pData, nSize);
	return DISKSAVE_OK;
}

int DiskSave_Replace (const char *pPath, const void *pData, unsigned nSize,
		      TDiskSaveRecord *pRecord)
{
	DiskSave_AllowWrite (1);
	int nResult = Replace (pPath, (const unsigned char *) pData, nSize, pRecord);
	DiskSave_AllowWrite (0);
	return nResult;
}

int DiskSave_Recover (const char *pPath)
{
	char Tmp[PATH_SIZE], Bak[PATH_SIZE];
	FILINFO Info;

	if (   !AddSuffix (Tmp, pPath, ".tmp") || !AddSuffix (Bak, pPath, ".bak")
	    || f_stat (pPath, &Info) != FR_NO_FILE
	    || f_stat (Bak, &Info) != FR_OK || f_stat (Tmp, &Info) != FR_OK)
		return 0;

	DiskSave_AllowWrite (1);
	FRESULT r = f_rename (Tmp, pPath);
	DiskSave_AllowWrite (0);
	return r == FR_OK;
}
