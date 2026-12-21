/*
 * soundrec.c : les dernières minutes de son, gardées en mémoire (voir soundrec.h)
 */
#include "soundrec.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HEADER_SIZE	512			/* son aligné sur un secteur : écriture directe */
#define BLOCK_SIZE	(128 * 1024)

static int16_t (*s_pRing)[2];
static unsigned s_nMax;				/* capacité, en trames */
static unsigned s_nPos;				/* prochaine trame écrite */
static unsigned s_nValid;			/* trames présentes */
static unsigned s_nRate;

static uint8_t s_Block[BLOCK_SIZE] __attribute__ ((aligned (64)));

int SoundRec_Init (unsigned nMaxFrames)
{
	s_pRing = malloc ((size_t) nMaxFrames * sizeof *s_pRing);
	s_nMax = s_pRing != NULL ? nMaxFrames : 0;
	s_nPos = s_nValid = 0;
	return s_pRing != NULL;
}

void SoundRec_Push (const short *pStereo, unsigned nFrames, unsigned nRate)
{
	if (nFrames > s_nMax)			/* (aussi : pas de mémoire) */
		return;
	if (nRate != s_nRate)
	{
		s_nRate = nRate;
		s_nPos = s_nValid = 0;
	}

	unsigned nFirst = s_nMax - s_nPos;
	if (nFirst > nFrames)
		nFirst = nFrames;
	memcpy (s_pRing[s_nPos], pStereo, nFirst * sizeof *s_pRing);
	memcpy (s_pRing[0], pStereo + 2 * nFirst, (nFrames - nFirst) * sizeof *s_pRing);
	s_nPos = nFirst < nFrames ? nFrames - nFirst : s_nPos + nFirst;
	if (s_nPos == s_nMax)
		s_nPos = 0;
	s_nValid = s_nMax - s_nValid > nFrames ? s_nValid + nFrames : s_nMax;
}

void SoundRec_Clear (void)
{
	s_nPos = s_nValid = 0;
}

unsigned SoundRec_SizeKB (void)
{
	return s_nValid != 0 ? s_nValid / 256 + 1 : 0;
}

static void Put (uint8_t *p, unsigned nValue, unsigned nBytes)
{
	while (nBytes-- > 0)
	{
		*p++ = (uint8_t) nValue;
		nValue >>= 8;
	}
}

static int WriteAll (int fd, const uint8_t *p, unsigned nSize)
{
	while (nSize > 0)
	{
		int n = (int) write (fd, p, nSize);
		if (n <= 0)
			return 0;
		p += n;
		nSize -= (unsigned) n;
	}
	return 1;
}

int SoundRec_Write (const char *pPath, void (*pProgress) (unsigned nPercent))
{
	unsigned nFrames = s_nValid;
	if (nFrames == 0)
		return 0;
	const unsigned nStart = s_nPos >= nFrames ? s_nPos - nFrames : s_nPos + s_nMax - nFrames;

	int bMono = 1;
	for (unsigned i = 0, j = nStart; i < nFrames && bMono; i++)
	{
		bMono = s_pRing[j][0] == s_pRing[j][1];
		if (++j == s_nMax)
			j = 0;
	}
	const unsigned nChannels = bMono ? 1 : 2;
	const unsigned nFrameSize = 2 * nChannels;
	const unsigned nData = nFrames * nFrameSize;

	/* RIFF, fmt, JUNK (remplissage, ignoré par les lecteurs), data */
	memset (s_Block, 0, HEADER_SIZE);
	memcpy (s_Block, "RIFF", 4);
	Put (s_Block + 4, HEADER_SIZE - 8 + nData, 4);
	memcpy (s_Block + 8, "WAVEfmt ", 8);
	Put (s_Block + 16, 16, 4);
	Put (s_Block + 20, 1, 2);		/* PCM */
	Put (s_Block + 22, nChannels, 2);
	Put (s_Block + 24, s_nRate, 4);
	Put (s_Block + 28, s_nRate * nFrameSize, 4);
	Put (s_Block + 32, nFrameSize, 2);
	Put (s_Block + 34, 16, 2);
	memcpy (s_Block + 36, "JUNK", 4);
	Put (s_Block + 40, HEADER_SIZE - 44 - 8, 4);
	memcpy (s_Block + HEADER_SIZE - 8, "data", 4);
	Put (s_Block + HEADER_SIZE - 4, nData, 4);

	int fd = open (pPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return 0;
	int bOK = WriteAll (fd, s_Block, HEADER_SIZE);

	unsigned nPercent = 0;
	for (unsigned nDone = 0, j = nStart; nDone < nFrames && bOK; )
	{
		unsigned n = BLOCK_SIZE / nFrameSize;
		if (n > nFrames - nDone)
			n = nFrames - nDone;
		int16_t *pDst = (int16_t *) s_Block;	/* petit-boutiste, comme le WAV */
		for (unsigned i = 0; i < n; i++)
		{
			*pDst++ = s_pRing[j][0];
			if (!bMono)
				*pDst++ = s_pRing[j][1];
			if (++j == s_nMax)
				j = 0;
		}
		bOK = WriteAll (fd, s_Block, n * nFrameSize);
		nDone += n;

		unsigned nNow = (unsigned) ((uint64_t) nDone * 100 / nFrames);
		if (pProgress != NULL && nNow != nPercent)
		{
			nPercent = nNow;
			pProgress (nPercent);
		}
	}

	if (close (fd) != 0)
		bOK = 0;
	if (!bOK)
		unlink (pPath);
	return bOK;
}
