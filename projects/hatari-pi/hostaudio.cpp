//
// hostaudio.cpp : son de Hatari sur la prise casque du Pi (PWM) ou en HDMI
//
// Cœur 1 : à chaque image, le faux SDL (SdlFake_AudioPump) récupère les échantillons que
// Hatari a calculés et les pousse dans un anneau (HostAudio_Push).
// Cœur 0 : l'interruption DMA du pilote de Circle (GetChunk) prend un bloc dans l'anneau.
// Pilote choisi dans le dialogue Sound de Hatari (patch 0018) : PWM (prise casque) ou HDMI
// seul (CHDMISoundBaseDevice, sans VCHIQ : format IEC958, 48 kHz imposé par Hatari).
// Un seul producteur, un seul consommateur : indices atomiques, sans verrou.
//
// L'émulation est cadencée par le timer du Pi, le son par l'horloge de la sortie (PWM :
// 250 MHz divisé, 44 099,5 Hz pour 44 100 demandés ; HDMI : tirée de l'horloge pixel) : les
// deux dérivent lentement. L'interruption garde le
// niveau de l'anneau autour de AUDIO_TARGET en retirant ou en répétant un échantillon par
// bloc quand il sort de la fourchette (inaudible, quelques fois par minute). Anneau vide
// (pause de l'interface F12, retard de l'émulation) : silence, puis attente du niveau visé
// avant de reprendre.
//
#include "hostglue.h"
#include "soundrec.h"
#include <circle/sound/pwmsoundbasedevice.h>
#include <circle/sound/hdmisoundbasedevice.h>
#include <circle/interrupt.h>
#include <circle/logger.h>
#include <circle/types.h>

static const char From[] = "son";

#define RING_FRAMES	8192			// puissance de 2 (186 ms à 44,1 kHz)
#define CHUNK_FRAMES	256			// bloc DMA du PWM (5,8 ms à 44,1 kHz)
#define HDMI_CHUNK_FRAMES IEC958_FRAMES_PER_BLOCK	// bloc DMA du HDMI (4 ms à 48 kHz)

static s16 s_Ring[RING_FRAMES][2];
static volatile u32 s_nProduced;		// écrit par le cœur 1
static volatile u32 s_nConsumed;		// écrit par le cœur 0

// statistiques (lues par le cœur 1 pour le journal)
static volatile u32 s_nUnderruns, s_nDropped, s_nRepeated, s_nOverflows;

static unsigned s_nTarget = 3 * 882;		// 3 images à 44,1 kHz (60 ms)
static unsigned s_nHysteresis = 441;		// 10 ms
static unsigned s_nCenter = 3 * 882 + 441;	// niveau moyen visé : + une demi-image

// --- cœur 1 ------------------------------------------------------------------------------

extern "C" int BenchInfo_FastForward (void);	// benchinfo.c
extern "C" int nAudioFrequency;			// audio.c

#define FF_VOLUME_SHIFT	2			// avance rapide : volume au quart (-12 dB)

void HostAudio_Push (const short *pStereo, unsigned nFrames)
{
	u32 nProduced = s_nProduced;
	u32 nConsumed = __atomic_load_n (&s_nConsumed, __ATOMIC_ACQUIRE);
	unsigned nLevel = nProduced - nConsumed;
	unsigned nFree = RING_FRAMES - nLevel;

	if (!BenchInfo_FastForward ())
	{
		SoundRec_Push (pStereo, nFrames, (unsigned) nAudioFrequency);	// capture.c
	}
	else
	{
		// Avance rapide : Hatari calcule plus d'échantillons que la sortie n'en joue. On
		// n'en garde que de quoi remonter l'anneau au niveau visé + une image (autant que
		// joué depuis l'image précédente), pris à intervalles réguliers (son accéléré et
		// plus aigu, comme une cassette en avance rapide), à volume réduit.
		unsigned nWanted = s_nCenter + s_nHysteresis;	// niveau visé + une image (20 ms)
		unsigned nOut = nLevel < nWanted ? nWanted - nLevel : 0;
		if (nOut > nFrames)
		{
			nOut = nFrames;
		}
		for (unsigned i = 0; i < nOut; i++)
		{
			unsigned j = (unsigned) ((u64) i * nFrames / nOut);
			s16 *pDst = s_Ring[(nProduced + i) & (RING_FRAMES - 1)];
			pDst[0] = pStereo[2 * j] >> FF_VOLUME_SHIFT;
			pDst[1] = pStereo[2 * j + 1] >> FF_VOLUME_SHIFT;
		}
		__atomic_store_n (&s_nProduced, nProduced + nOut, __ATOMIC_RELEASE);
		return;
	}

	if (nFrames > nFree)
	{
		s_nOverflows += nFrames - nFree;
		nFrames = nFree;
	}
	for (unsigned i = 0; i < nFrames; i++)
	{
		s16 *pDst = s_Ring[(nProduced + i) & (RING_FRAMES - 1)];
		pDst[0] = pStereo[2 * i];
		pDst[1] = pStereo[2 * i + 1];
	}
	__atomic_store_n (&s_nProduced, nProduced + nFrames, __ATOMIC_RELEASE);
}

void HostAudio_Stats (unsigned *pLevel, unsigned *pUnderruns, unsigned *pDropped,
		      unsigned *pRepeated, unsigned *pOverflows)
{
	*pLevel = s_nProduced - s_nConsumed;
	*pUnderruns = s_nUnderruns;
	*pDropped = s_nDropped;
	*pRepeated = s_nRepeated;
	*pOverflows = s_nOverflows;
}

// --- cœur 0 ------------------------------------------------------------------------------

// Lecture de l'anneau commune aux deux sorties : reprise au niveau visé après un trou, et
// correction de la dérive des horloges (un échantillon de moins ou de plus dans le bloc).
class CRingReader
{
public:
	CRingReader (void) : m_bPlaying (false), m_nAvg16 (0) {}

	// nombre de trames de l'anneau à lire pour nFrames trames de sortie (nFrames - 1 à
	// nFrames + 1) ; 0 : silence. *pConsumed : première trame à lire.
	unsigned Begin (unsigned nFrames, u32 *pConsumed)
	{
		u32 nConsumed = s_nConsumed;
		u32 nProduced = __atomic_load_n (&s_nProduced, __ATOMIC_ACQUIRE);
		unsigned nLevel = nProduced - nConsumed;
		*pConsumed = nConsumed;

		// Reprise juste après le dépôt d'une image : le niveau moyen sera plus bas d'une
		// demi-image (s_nHysteresis). Partir de s_nCenter le place dans la fourchette, sans
		// correction à la reprise (partir de s_nTarget répétait ~100 échantillons).
		if (!m_bPlaying && nLevel >= s_nCenter)
		{
			m_bPlaying = true;
			m_nAvg16 = (nLevel - s_nHysteresis) << 4;
		}
		if (m_bPlaying && nLevel < nFrames)
		{
			m_bPlaying = false;		// trou : silence, puis attente du niveau visé
			s_nUnderruns++;
		}
		if (!m_bPlaying)
		{
			return 0;
		}

		// Le cœur 1 dépose une image d'échantillons d'un coup (dents de scie de 20 ms) : on
		// règle sur un niveau moyen (lissage exponentiel sur 32 blocs), pas sur le niveau
		// instantané. Le niveau moyen vaut le niveau visé + une demi-image.
		m_nAvg16 += ((int) (nLevel << 4) - (int) m_nAvg16) / 32;
		unsigned nAvg = m_nAvg16 >> 4;
		if (nAvg > s_nCenter + s_nHysteresis && nLevel > nFrames)
		{
			s_nDropped++;
			return nFrames + 1;		// le dernier lu est sauté
		}
		if (nAvg < s_nCenter - s_nHysteresis)
		{
			s_nRepeated++;
			return nFrames - 1;		// le dernier est répété
		}
		return nFrames;
	}

	// trame i de la sortie (0 <= i < nFrames), nSource rendu par Begin
	static const s16 *Frame (u32 nConsumed, unsigned i, unsigned nSource)
	{
		unsigned j = i < nSource ? i : nSource - 1;
		return s_Ring[(nConsumed + j) & (RING_FRAMES - 1)];
	}

	static void End (u32 nConsumed, unsigned nSource)
	{
		__atomic_store_n (&s_nConsumed, nConsumed + nSource, __ATOMIC_RELEASE);
	}

private:
	bool m_bPlaying;
	int m_nAvg16;			// niveau moyen de l'anneau, en 1/16 de trame
};

// prise casque : niveaux du PWM autour du milieu de sa plage
class CHostSound : public CPWMSoundBaseDevice
{
public:
	CHostSound (CInterruptSystem *pInterrupt, unsigned nRate)
	:	CPWMSoundBaseDevice (pInterrupt, nRate, CHUNK_FRAMES * 2)
	{
		m_nMid = (GetRangeMin () + GetRangeMax ()) / 2;
		m_nHalf = (GetRangeMax () - GetRangeMin ()) / 2;
	}

protected:
	unsigned GetChunk (u32 *pBuffer, unsigned nChunkSize)
	{
		unsigned nFrames = nChunkSize / 2;
		u32 nConsumed;
		unsigned nSource = m_Reader.Begin (nFrames, &nConsumed);
		if (nSource == 0)
		{
			for (unsigned i = 0; i < nChunkSize; i++)
			{
				pBuffer[i] = m_nMid;
			}
			return nChunkSize;
		}

		for (unsigned i = 0; i < nFrames; i++)
		{
			const s16 *pSrc = CRingReader::Frame (nConsumed, i, nSource);
			pBuffer[2 * i] = (u32) ((int) m_nMid + ((pSrc[0] * (int) m_nHalf) >> 15));
			pBuffer[2 * i + 1] = (u32) ((int) m_nMid + ((pSrc[1] * (int) m_nHalf) >> 15));
		}
		CRingReader::End (nConsumed, nSource);
		return nChunkSize;
	}

private:
	CRingReader m_Reader;
	unsigned m_nMid, m_nHalf;
};

// HDMI : échantillons de 24 bits au format IEC958 ; un bloc DMA = un bloc IEC958 de 192
// trames, la trame 0 de chaque bloc porte le préambule B (comme sample/29-miniorgan)
class CHostHDMISound : public CHDMISoundBaseDevice
{
public:
	CHostHDMISound (CInterruptSystem *pInterrupt, unsigned nRate)
	:	CHDMISoundBaseDevice (pInterrupt, nRate, HDMI_CHUNK_FRAMES * 2)
	{
	}

protected:
	unsigned GetChunk (u32 *pBuffer, unsigned nChunkSize)
	{
		unsigned nFrames = nChunkSize / 2;
		u32 nConsumed;
		unsigned nSource = m_Reader.Begin (nFrames, &nConsumed);

		for (unsigned i = 0; i < nFrames; i++)
		{
			unsigned nFrame = i % IEC958_FRAMES_PER_BLOCK;
			s32 nLeft = 0, nRight = 0;
			if (nSource != 0)
			{
				const s16 *pSrc = CRingReader::Frame (nConsumed, i, nSource);
				nLeft = (s32) pSrc[0] << 8;
				nRight = (s32) pSrc[1] << 8;
			}
			pBuffer[2 * i] = ConvertIEC958Sample ((u32) nLeft, nFrame);
			pBuffer[2 * i + 1] = ConvertIEC958Sample ((u32) nRight, nFrame);
		}
		if (nSource != 0)
		{
			CRingReader::End (nConsumed, nSource);
		}
		return nChunkSize;
	}

private:
	CRingReader m_Reader;
};

extern "C" int BenchInfo_SoundOutput (void);	// benchinfo.c (0 : prise casque, 1 : HDMI)
#define OUTPUT_HDMI	1			// HOST_SOUND_HDMI de configuration.h (patch 0018)
#define HDMI_RATE	48000			// HOST_SOUND_HDMI_FREQ

static CSoundBaseDevice *s_pSound;
static unsigned s_nRate;
static int s_nOutput = -1;

// appelé par la boucle du cœur 0 : crée le pilote de la sortie et à la fréquence choisies
// dans Hatari, et le recrée si l'une ou l'autre change (dialogue Sound de l'interface)
void HostAudio_Poll (void)
{
	unsigned nRate = (unsigned) SdlFake_AudioFreq ();
	int nOutput = BenchInfo_SoundOutput () == OUTPUT_HDMI ? OUTPUT_HDMI : 0;
	if (nRate == 0 || (nRate == s_nRate && nOutput == s_nOutput))
	{
		return;
	}
	if (nOutput == OUTPUT_HDMI && nRate != HDMI_RATE)
	{
		return;		// Hatari n'a pas encore rouvert le son à 48 kHz
	}

	if (s_pSound != 0)
	{
		s_pSound->Cancel ();
		while (s_pSound->IsActive ())
		{
			// arrêt effectif après le bloc en cours
		}
		delete s_pSound;
		s_pSound = 0;
	}

	s_nTarget = 3 * nRate / 50;
	s_nHysteresis = nRate / 100;
	s_nCenter = s_nTarget + nRate / 100;
	s_nConsumed = s_nProduced;		// anneau vidé (seul écrivain de s_nConsumed ici)

	const char *pName = nOutput == OUTPUT_HDMI ? "HDMI" : "prise casque (PWM)";
	if (nOutput == OUTPUT_HDMI)
	{
		s_pSound = new CHostHDMISound (CInterruptSystem::Get (), nRate);
	}
	else
	{
		s_pSound = new CHostSound (CInterruptSystem::Get (), nRate);
	}
	s_nRate = nRate;		// en cas d'échec : pas de nouvel essai à chaque tour
	s_nOutput = nOutput;
	if (s_pSound == 0 || !s_pSound->Start ())
	{
		CLogger::Get ()->Write (From, LogError, "sortie %s à %u Hz impossible", pName, nRate);
		delete s_pSound;
		s_pSound = 0;
		if (nOutput != OUTPUT_HDMI)
		{
			return;
		}
		// HDMI refusé (écran sans son pour le firmware : voir hdmi_drive=2) :
		// repli sur la prise casque à la même fréquence, sinon personne ne lit
		// l'anneau. s_nOutput reste HDMI : pas de nouvel essai à chaque tour.
		pName = "prise casque (PWM, repli)";
		s_pSound = new CHostSound (CInterruptSystem::Get (), nRate);
		if (s_pSound == 0 || !s_pSound->Start ())
		{
			CLogger::Get ()->Write (From, LogError, "sortie %s à %u Hz impossible", pName, nRate);
			delete s_pSound;
			s_pSound = 0;
			return;
		}
	}
	CLogger::Get ()->Write (From, LogNotice, "sortie %s à %u Hz, latence visée %u ms",
				pName, nRate, 3 * 1000 / 50);
}
