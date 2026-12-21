//
// soundcore.cpp : son de Hatari calculé par le cœur 3 (patch Hatari 0009, SOUND_SPLIT)
//
// Le cœur 1 (émulation) calcule seulement combien d'échantillons sont dus et lit les octets du
// son DMA ; il écrit un journal de commandes dans sound.c (registres du YM2149, pas à 250 kHz,
// octets DMA, volumes du LMC1992). Le cœur 3 le rejoue dans l'ordre (Sound_SplitRender) :
// synthèse, rééchantillonnage, mixage, filtres, puis anneau de la prise casque
// (HostAudio_Push). Rien ne revient vers l'émulation, qui reste déterministe.
//
// Le cœur 3 garde aussi le surveillant (Watchdog_Poll). Il dort entre deux commandes (WFE),
// réveillé par SEV ou, toutes les ~16 ms, par le compteur du processeur (CNTKCTL).
//
#include "hostglue.h"
#include "profiler.h"
#include <circle/timer.h>
#include <circle/types.h>

#ifdef SOUND_SPLIT

extern "C"
{
	bool Sound_SplitPending (void);		// sound.c
	void Sound_SplitRender (void);

	void SoundCore_Signal (void);		// appelées par sound.c
	void SoundCore_Wait (void);
	void SoundCore_Output (const int16_t *pStereo, unsigned nFrames);
}

// mesures (µs) : calcul, écrites par le cœur 3 ; attentes, écrites par le cœur 1
static volatile u32 s_nRenderSum, s_nRenderMax, s_nWaitSum;

void SoundCore_Signal (void)
{
	asm volatile ("dsb\n\tsev" ::: "memory");
}

// cœur 1 : journal plein, ou attente de la fin du calcul (reset, instantané, WAV)
void SoundCore_Wait (void)
{
	unsigned nStart = CTimer::GetClockTicks ();
	asm volatile ("wfe");
	s_nWaitSum += CTimer::GetClockTicks () - nStart;
}

void SoundCore_Output (const int16_t *pStereo, unsigned nFrames)
{
	HostAudio_Push (pStereo, nFrames);
}

void SoundCore_Stats (unsigned *pRenderSum, unsigned *pRenderMax, unsigned *pWaitSum)
{
	*pRenderSum = s_nRenderSum;
	*pRenderMax = s_nRenderMax;
	*pWaitSum = s_nWaitSum;
	s_nRenderSum = s_nRenderMax = 0;	// course possible avec le cœur 3 : mesure seulement
	s_nWaitSum = 0;
}

#endif

void SoundCore_Run (void)
{
	// réveil périodique de WFE : événement à chaque front montant du bit 13 du compteur à 1 MHz
	u32 nCNTKCTL;
	asm volatile ("mrc p15, 0, %0, c14, c1, 0" : "=r" (nCNTKCTL));
	nCNTKCTL = (nCNTKCTL & ~0xFCu) | (13 << 4) | (1 << 2);
	asm volatile ("mcr p15, 0, %0, c14, c1, 0\n\tisb" :: "r" (nCNTKCTL));

	while (true)
	{
#ifdef SOUND_SPLIT
		if (Sound_SplitPending ())
		{
			Profiler_BeginWork ();
			unsigned nStart = CTimer::GetClockTicks ();
			Sound_SplitRender ();
			unsigned nTime = CTimer::GetClockTicks () - nStart;
			s_nRenderSum += nTime;
			if (nTime > s_nRenderMax)
			{
				s_nRenderMax = nTime;
			}
			Profiler_EndWork ();
		}
#endif
		Watchdog_Poll ();
#ifdef SOUND_SPLIT
		if (!Sound_SplitPending ())
#endif
		{
			asm volatile ("wfe");
		}
	}
}
