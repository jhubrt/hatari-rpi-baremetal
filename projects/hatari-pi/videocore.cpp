//
// videocore.cpp : conversion de l'image ST sur le cœur 2 (patch Hatari 0005, SCREEN_DRAW_SPLIT)
//
// Au VBL, le cœur 1 (émulation) appelle Screen_Draw : la préparation reste sur le cœur 1
// (comparaison des palettes, choix du convertisseur, rotation des tampons de lignes ST), puis
// Screen_DrawSplitStart confie la conversion (Screen_DrawConvert : pixels, barre d'état,
// copie dans le framebuffer) au cœur 2 pendant que l'émulation remplit l'image suivante.
//
// Une seule conversion à la fois : avant chaque nouvelle préparation, et avant toute autre
// fonction d'affichage appelée par le cœur 1 (interface, changement de mode...), le cœur 1
// attend la fin de la conversion en cours (VideoCore_Wait). La conversion dure 0,1 à 5 ms
// pour 20 ms d'image : l'attente est rare. L'émulation reste déterministe (le cœur 2 ne
// produit rien que l'émulation relise).
//
#include "hostglue.h"
#include "profiler.h"
#include <circle/multicore.h>
#include <circle/timer.h>
#include <circle/types.h>

extern "C"
{
	void Screen_DrawConvert (void);		// screen.c (patch 0005)
	void SdlFake_Present (void);		// compat/sdl_fake.c
}

static volatile u32 s_nJobs;			// écrit par le cœur 1
static volatile u32 s_nDone;			// écrit par le cœur 2

// mesures de la conversion (µs), écrites par le cœur 2, lues et remises à zéro par le cœur 1
static volatile u32 s_nConvSum, s_nConvMax, s_nConvCount;
static volatile u32 s_nWaitSum, s_nWaitMax;	// attentes du cœur 1 (µs)

void VideoCore_Wait (void)
{
	if (CMultiCoreSupport::ThisCore () == 2
	    || __atomic_load_n (&s_nDone, __ATOMIC_ACQUIRE) == s_nJobs)
	{
		return;
	}

	unsigned nStart = CTimer::GetClockTicks ();
	while (__atomic_load_n (&s_nDone, __ATOMIC_ACQUIRE) != s_nJobs)
	{
		asm volatile ("wfe");
	}
	unsigned nWait = CTimer::GetClockTicks () - nStart;
	s_nWaitSum += nWait;
	if (nWait > s_nWaitMax)
	{
		s_nWaitMax = nWait;
	}
}

int VideoCore_IsCurrent (void)
{
	return CMultiCoreSupport::ThisCore () == 2;
}

void Screen_DrawSplitStart (void)
{
	Panel_Capture ();		// voyants et textes de cette image, lus par le cœur 2
	__atomic_store_n (&s_nJobs, s_nJobs + 1, __ATOMIC_RELEASE);
	asm volatile ("dsb\n\tsev" ::: "memory");
}

void VideoCore_Run (void)
{
	u32 nDone = 0;
	while (true)
	{
		while (__atomic_load_n (&s_nJobs, __ATOMIC_ACQUIRE) == nDone)
		{
			asm volatile ("wfe");
		}

		Profiler_BeginWork ();
		unsigned nStart = CTimer::GetClockTicks ();
		Screen_DrawConvert ();
		SdlFake_Present ();		// copie dans un tampon caché, puis affichage
		unsigned nTime = CTimer::GetClockTicks () - nStart;
		s_nConvSum += nTime;
		s_nConvCount++;
		if (nTime > s_nConvMax)
		{
			s_nConvMax = nTime;
		}

		nDone++;
		__atomic_store_n (&s_nDone, nDone, __ATOMIC_RELEASE);
		asm volatile ("dsb\n\tsev" ::: "memory");
		Profiler_EndWork ();
	}
}

void VideoCore_Stats (unsigned *pConvAvg, unsigned *pConvMax, unsigned *pCount,
		      unsigned *pWaitSum, unsigned *pWaitMax)
{
	unsigned nCount = s_nConvCount;
	*pCount = nCount;
	*pConvAvg = nCount ? s_nConvSum / nCount : 0;
	*pConvMax = s_nConvMax;
	*pWaitSum = s_nWaitSum;
	*pWaitMax = s_nWaitMax;
	s_nConvSum = s_nConvCount = s_nConvMax = 0;	// course possible avec le cœur 2 : mesure seulement
	s_nWaitSum = s_nWaitMax = 0;
}

// --- autres fonctions d'affichage appelées par le cœur 1 : fin de conversion d'abord -----

extern "C"
{
	void __real_Screen_ModeChanged (bool bForceChange);
	void __real_Screen_Reset (void);
	void __real_Screen_UnInit (void);
	void __real_Screen_EnterFullScreen (void);
	void __real_Screen_ReturnFromFullScreen (void);
	void __real_Screen_SetTextureScale (int width, int height, int win_width, int win_height,
					    bool bForce);
	void __real_Screen_SetGenConvSize (int width, int height, bool bForceChange);
	void __real_Screen_GenConvUpdate (void *extra, bool forced);
	bool __real_Screen_Lock (void);

	void __wrap_Screen_ModeChanged (bool bForceChange);
	void __wrap_Screen_Reset (void);
	void __wrap_Screen_UnInit (void);
	void __wrap_Screen_EnterFullScreen (void);
	void __wrap_Screen_ReturnFromFullScreen (void);
	void __wrap_Screen_SetTextureScale (int width, int height, int win_width, int win_height,
					    bool bForce);
	void __wrap_Screen_SetGenConvSize (int width, int height, bool bForceChange);
	void __wrap_Screen_GenConvUpdate (void *extra, bool forced);
	bool __wrap_Screen_Lock (void);
}

void __wrap_Screen_ModeChanged (bool bForceChange)
{
	VideoCore_Wait ();
	__real_Screen_ModeChanged (bForceChange);
}

void __wrap_Screen_Reset (void)
{
	VideoCore_Wait ();
	__real_Screen_Reset ();
}

void __wrap_Screen_UnInit (void)
{
	VideoCore_Wait ();
	__real_Screen_UnInit ();
}

void __wrap_Screen_EnterFullScreen (void)
{
	VideoCore_Wait ();
	__real_Screen_EnterFullScreen ();
}

void __wrap_Screen_ReturnFromFullScreen (void)
{
	VideoCore_Wait ();
	__real_Screen_ReturnFromFullScreen ();
}

void __wrap_Screen_SetTextureScale (int width, int height, int win_width, int win_height,
				    bool bForce)
{
	VideoCore_Wait ();
	__real_Screen_SetTextureScale (width, height, win_width, win_height, bForce);
}

void __wrap_Screen_SetGenConvSize (int width, int height, bool bForceChange)
{
	VideoCore_Wait ();
	__real_Screen_SetGenConvSize (width, height, bForceChange);
}

void __wrap_Screen_GenConvUpdate (void *extra, bool forced)
{
	VideoCore_Wait ();
	__real_Screen_GenConvUpdate (extra, forced);
}

bool __wrap_Screen_Lock (void)
{
	VideoCore_Wait ();
	return __real_Screen_Lock ();
}
