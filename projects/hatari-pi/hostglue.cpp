//
// hostglue.cpp : lancement de Hatari et mesure du temps par image
//
// Mesure sans patch de Hatari : l'éditeur de liens redirige (--wrap, voir le Makefile)
//   Main_WaitOnVbl   fin de chaque image émulée (appelé par video.c)
//   Screen_Draw      conversion de l'image ST en pixels (partie « vidéo »)
//   Sound_Update, Sound_Update_VBL   génération du son YM et DMA (partie « son »)
// Le reste du temps d'une image = CPU 68000 + autres puces + ordonnanceur (« cpu »).
// Temps pris au compteur de cycles du Cortex-A53 (PMCCNTR), converti avec la fréquence
// du moment.
//
// Deux modes :
//   normal : émulation en temps réel à 1200 MHz, image à l'écran, mesures dans le journal
//            tous les 250 VBL, sans fin ;
//   banc   : si --bench-vbls est donné ; Hatari en --benchmark (sans attente), fréquence
//            alternée par blocs entre 600 et 1200 MHz, PC du 68000 échantillonné, arrêt
//            après N images puis bilan.
//
// Options : fichier SD:/data/hatari/args.txt (facultatif), une suite d'options séparées
// par des espaces ou des retours à la ligne, sans guillemets. Celles de Hatari sont
// passées telles quelles ; celles du banc :
//   --bench-vbls N     mode banc : images émulées en tout
//   --bench-block N    images par bloc de mesure (défaut 100 en banc, 250 sinon)
//   --bench-warmup N   blocs de démarrage à 1200 MHz, hors bilan (défaut 3)
//
// Écran : HostVideo_SetMode, appelé par le faux SDL quand Hatari demande la surface de sa
// fenêtre ; Hatari dessine directement dans le framebuffer, que le firmware agrandit à la
// taille de l'écran HDMI (rapport 16:9, image ST centrée).
//
#include "hostglue.h"
#include "soundrec.h"
#include "profiler.h"
#include "diag.h"
#include <circle/timer.h>
#include <circle/logger.h>
#include <circle/cputhrottle.h>
#include <circle/bcmpropertytags.h>
#include <circle/util.h>
#include <circle/string.h>
#include <circle/bcmframebuffer.h>
#include <circle/devicenameservice.h>
#include <circle/startup.h>
#include <circle/multicore.h>
#include <stdio.h>
#include <sys/time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "config.h"		// CONFDIR

extern "C"
{
	extern int nScreenRefreshRate;		// video.c : images par seconde du ST émulé
	extern int nGeneratedSamples;		// sound.c : échantillons calculés, pas encore lus
	int  hatari_main (int argc, char *argv[]);	// main.c compilé avec -Dmain=hatari_main
	void Main_SetQuitValue (int exitval);
	int  BenchInfo_CpuFreq (void);		// benchinfo.c
	int  BenchInfo_CycleExact (void);
	uint32_t BenchInfo_GetPC (void);
	int  BenchInfo_GetSR (void);
	int  BenchInfo_LinesHalved (void);

	bool __real_Screen_Draw (void);
	void __real_Sound_Update (uint64_t CPU_Clock);
	void __real_Sound_Update_VBL (void);
	void __real_Main_WaitOnVbl (void);
#ifdef SOUND_SPLIT
	void Sound_SplitFrame (bool bOutput);	// sound.c (patch 0009)
#endif

	int  __wrap_gettimeofday (struct timeval *pTimeVal, void *pTimeZone);

	bool __wrap_Screen_Draw (void);
	void __wrap_Sound_Update (uint64_t CPU_Clock);
	void __wrap_Sound_Update_VBL (void);
	void __wrap_Main_WaitOnVbl (void);
}

static const char From[] = "bench";

#ifdef DEV_TOOLS
static int g_nMegaSteRequest;		// commande série « megaste » (cœur 0 → cœur 1), 0 : aucune
#endif

#define ARGS_FILE	"SD:/data/hatari/args.txt"
#define MAX_ARGS	64
#define MAX_ARGS_TEXT	2048

// --- temps de l'hôte (faux SDL, gettimeofday de Hatari passe par la libc) -----------------

uint32_t HostTime_TicksMs (void)
{
	HOST_BEAT ("Main_WaitOnVbl");
	return (uint32_t) (CTimer::GetClockTicks64 () / 1000);
}

uint64_t HostTime_us (void)
{
	return CTimer::GetClockTicks64 ();
}

void HostTime_DelayMs (uint32_t nMs)
{
	CTimer::SimpleMsDelay (nMs);
}

// --wrap=gettimeofday : celui de circle-newlib (CTimer::GetUniversalTime) n'avance que par
// pas de 10 ms (tick de Circle, HZ = 100) ; Hatari s'en sert pour cadencer les VBL, d'où des
// intervalles de 10 à 20 ms (mesuré le 2026-12-13). Ici : compteur à 1 MHz, calé une fois sur
// l'heure de Circle.
int __wrap_gettimeofday (struct timeval *pTimeVal, void *pTimeZone)
{
	(void) pTimeZone;

	static u64 s_nOffsetUs;		// heure universelle (µs) - compteur (µs)
	static bool s_bInit;

	u64 nTicks = CTimer::GetClockTicks64 ();
	if (!s_bInit)
	{
		unsigned nSeconds, nMicroSeconds;
		if (!CTimer::Get ()->GetUniversalTime (&nSeconds, &nMicroSeconds))
		{
			nSeconds = nMicroSeconds = 0;
		}
		s_nOffsetUs = (u64) nSeconds * 1000000 + nMicroSeconds - nTicks;
		s_bInit = true;
	}

	u64 nTimeUs = nTicks + s_nOffsetUs;
	pTimeVal->tv_sec = (time_t) (nTimeUs / 1000000);
	pTimeVal->tv_usec = (suseconds_t) (nTimeUs % 1000000);
	return 0;
}

#ifdef DEV_TOOLS
// --- commandes sur le port série (tools/serie.sh), lues par le cœur 0 ---------------------
//   reboot : enregistre les disquettes modifiées, puis redémarre le Pi (retour au chargeur
//            Ethernet) ; refusé si l'enregistrement échoue
//   reboot force : redémarre sans enregistrer
//   etat : dernier point connu du cœur 1
//   profil [cœurs] [secondes] : où passe le temps des cœurs (projects/common/profiler.h)

volatile unsigned g_nCore1Beat;
const char *volatile g_pCore1Where = "démarrage";

static void LogCore1State (const char *pWhy)
{
	CLogger::Get ()->Write (From, LogNotice, "cœur 1 %s : dernier point « %s », battements %u,"
				" entrées perdues %u", pWhy, g_pCore1Where, g_nCore1Beat,
				HostInput_LostCount ());
	FatProxy_LogState ();
}

// cœur 1 sans battement depuis 3 s : signalé une fois (jusqu'au battement suivant)
static void WatchCore1 (void)
{
	static unsigned nLastBeat, nStillSince;
	static bool bReported;
	unsigned nBeat = g_nCore1Beat;
	unsigned nNow = CTimer::GetClockTicks ();
	if (nBeat != nLastBeat)
	{
		nLastBeat = nBeat;
		nStillSince = nNow;
		bReported = false;
	}
	else if (!bReported && nNow - nStillSince > 3000000)
	{
		bReported = true;
		LogCore1State ("bloqué depuis 3 s");
	}
}
#endif	// DEV_TOOLS

// fréquence ARM mesurée et température, pour le panneau (lues toutes les secondes)
volatile unsigned g_nHostMHz, g_nHostTempC, g_nEmuSpeedPct;

static void UpdateHostClock (void)
{
	static unsigned nLast;
	unsigned nNow = CTimer::GetClockTicks ();
	if (nLast != 0 && nNow - nLast < 1000000)
	{
		return;
	}
	nLast = nNow;

	CBcmPropertyTags Tags;
	TPropertyTagClockRate Clock;
	Clock.nClockId = CLOCK_ID_ARM;
	if (Tags.GetTag (PROPTAG_GET_CLOCK_RATE_MEASURED, &Clock, sizeof Clock, 4))
	{
		g_nHostMHz = (Clock.nRate + 500000) / 1000000;
	}
	g_nHostTempC = CCPUThrottle::Get ()->GetTemperature ();
}

#ifdef DEV_TOOLS
// commande « reboot » : le cœur 1 enregistre d'abord les disquettes modifiées (à la fin de
// l'image en cours ; jamais si l'interface est ouverte ou si le cœur 1 est bloqué : délai de
// 30 s). Pendant ce temps, le cœur 0 sert les fichiers comme d'habitude.
static unsigned s_nRebootStart;		// 0 : pas de redémarrage demandé

static void Reboot (boolean bForce = FALSE)
{
	if (!FatProxy_FlushHardDiskNow () && !bForce)
	{
		s_nRebootStart = 0;
		CLogger::Get ()->Write (From, LogError, "serie: disque dur non enregistré, pas de"
					" redémarrage (« reboot force » : perdre les modifications)");
		return;
	}
	CLogger::Get ()->Write (From, LogNotice, "serie: redémarrage");
	CTimer::SimpleMsDelay (100);
	reboot ();
}

static void RequestReboot (void)
{
	if (FloppySave_Unsaved () == 0)
	{
		Reboot ();
		return;
	}
	CLogger::Get ()->Write (From, LogNotice, "serie: disquette modifiée, enregistrement avant"
				" le redémarrage");
	s_nRebootStart = CTimer::GetClockTicks () | 1;
	g_bFloppySaveRequest = 1;
}

static void PollReboot (void)
{
	if (s_nRebootStart == 0)
	{
		return;
	}
	if (!g_bFloppySaveRequest && FloppySave_Unsaved () == 0)
	{
		Reboot ();
		return;
	}
	if (!g_bFloppySaveRequest || CTimer::GetClockTicks () - s_nRebootStart > 30000000)
	{
		s_nRebootStart = 0;
		g_bFloppySaveRequest = 0;
		CLogger::Get ()->Write (From, LogError, "serie: disquette non enregistrée, pas de"
					" redémarrage (« reboot force » : perdre les modifications)");
	}
}
#endif	// DEV_TOOLS

#ifdef DIAG_TRACE
// traces envoyées ligne par ligne, une toutes les 12 ms au plus (115200 bauds)
static void DiagPoll (void)
{
	static unsigned nLast;
	char Line[240];
	if (CTimer::GetClockTicks () - nLast >= 12000 && !Profiler_IsDumping ()
	    && Diag_NextLine (Line, sizeof Line))
	{
		nLast = CTimer::GetClockTicks ();
		CLogger::Get ()->Write ("", LogNotice, "%s", Line);
	}
}
#endif

void HostCore0_Poll (void)
{
#ifdef DIAG_TRACE
	DiagPoll ();
#endif
	HostInput_Flush ();
	UpdateHostClock ();
	HostAudio_Poll ();
#ifdef DEV_TOOLS
	WatchCore1 ();
	PollReboot ();
	Profiler_Poll ([] () { HOST_BEAT0 ("Profiler_Poll"); });

	static CDevice *pSerial = CDeviceNameService::Get ()->GetDevice ("ttyS1", FALSE);
	static char Line[32];
	static unsigned nLen;

	if (pSerial == 0)
	{
		return;
	}

	char Buffer[16];
	int nRead;
	while ((nRead = pSerial->Read (Buffer, sizeof Buffer)) > 0)
	{
		for (int i = 0; i < nRead; i++)
		{
			char c = Buffer[i];
			if (c == '\r' || c == '\n')
			{
				Line[nLen] = '\0';
				if (strcmp (Line, "reboot") == 0)
				{
					RequestReboot ();
				}
				else if (strcmp (Line, "reboot force") == 0)
				{
					Reboot (TRUE);
				}
				else if (strcmp (Line, "etat") == 0)
				{
					LogCore1State ("(etat)");
					FatProxy_LogCache ();
				}
				else if (strncmp (Line, "profil", 6) == 0)
				{
					Profiler_Command (Line + 6, PROFILER_CORE (1));
				}
				else if (strcmp (Line, "megaste 8") == 0 || strcmp (Line, "megaste 16") == 0
					 || strcmp (Line, "megaste 16c") == 0)
				{
					// $ff8e21 : bit 1 = 16 MHz, bit 0 = cache ; écrit par le cœur 1
					g_nMegaSteRequest = 0x100 | (Line[8] == '8' ? 0 : Line[10] == 'c' ? 3 : 2);
				}
#ifdef DIAG_TRACE
				else if (Diag_Command (Line))
				{
				}
#endif
				else if (nLen > 0)
				{
					CLogger::Get ()->Write (From, LogNotice, "serie: commande inconnue « %s »"
								" (reboot, reboot force, etat,"
								" profil [cœurs] [secondes],"
								" megaste 8|16|16c)", Line);
				}
				nLen = 0;
			}
			else if (nLen < sizeof Line - 1)
			{
				Line[nLen++] = c;
			}
		}
	}
#endif	// DEV_TOOLS
}

// --- écran -------------------------------------------------------------------------------

static CBcmFrameBuffer *s_pFrameBuffer;
extern "C" int BenchInfo_UseVsync (void);	// benchinfo.c
static int s_nVideoBuffers = 1;
static const unsigned VideoBuffers = 3;		// voir compat/sdl_fake.c
static volatile unsigned s_nShowSum, s_nShowMax, s_nShowCount;	// demandes au firmware (µs)

// CBcmPropertyTags::GetTags remplit une page commune à tous les cœurs avant de prendre le
// verrou de la boîte aux lettres : deux cœurs peuvent mélanger leurs demandes (cœur 0 :
// température et fréquence chaque seconde ; cœur 2 : HostVideo_Show à chaque image). Verrou
// autour des deux fonctions par --wrap (GetTag appelle GetTags dans le même fichier : cet
// appel-là n'est pas redirigé). Jamais appelées sous interruption, comme la boîte aux lettres
// de Circle (TASK_LEVEL). Inactif tant qu'un seul cœur tourne : appels d'avant la MMU.
static volatile int s_bTagsLock;
static int s_nTagsLock;

void HostTags_EnableLock (void)
{
	s_bTagsLock = 1;
}

static int TagsLock (void)
{
	if (!s_bTagsLock)
	{
		return 0;
	}
	while (__atomic_exchange_n (&s_nTagsLock, 1, __ATOMIC_ACQUIRE))
	{
	}
	return 1;
}

static void TagsUnlock (int bLocked)
{
	if (bLocked)
	{
		__atomic_store_n (&s_nTagsLock, 0, __ATOMIC_RELEASE);
	}
}

extern "C"
{
	boolean __real__ZN16CBcmPropertyTags6GetTagEjPvjj (CBcmPropertyTags *, u32, void *, unsigned, unsigned);
	boolean __wrap__ZN16CBcmPropertyTags6GetTagEjPvjj (CBcmPropertyTags *, u32, void *, unsigned, unsigned);
	boolean __real__ZN16CBcmPropertyTags7GetTagsEPvj (CBcmPropertyTags *, void *, unsigned);
	boolean __wrap__ZN16CBcmPropertyTags7GetTagsEPvj (CBcmPropertyTags *, void *, unsigned);
}

boolean __wrap__ZN16CBcmPropertyTags6GetTagEjPvjj (CBcmPropertyTags *pThis, u32 nTagId, void *pTag,
						   unsigned nTagSize, unsigned nRequestParmSize)
{
	int bLocked = TagsLock ();
	boolean bOK = __real__ZN16CBcmPropertyTags6GetTagEjPvjj (pThis, nTagId, pTag, nTagSize,
								 nRequestParmSize);
	TagsUnlock (bLocked);
	return bOK;
}

boolean __wrap__ZN16CBcmPropertyTags7GetTagsEPvj (CBcmPropertyTags *pThis, void *pTags, unsigned nTagsSize)
{
	int bLocked = TagsLock ();
	boolean bOK = __real__ZN16CBcmPropertyTags7GetTagsEPvj (pThis, pTags, nTagsSize);
	TagsUnlock (bLocked);
	return bOK;
}

// largeur du panneau de la barre d'état à droite de l'image (panel.c)
static const unsigned PanelWidth = 128;

void *HostVideo_SetMode (int nWidth, int nHeight, int *pPitch, int *pBand)
{
	if (s_pFrameBuffer != 0)
	{
		delete s_pFrameBuffer;
		s_pFrameBuffer = 0;
	}

	// rapport 16:9 de l'écran : bandes noires de part et d'autre de l'image ST. En couleur,
	// une ligne de l'image = deux lignes du framebuffer (patch 0003) : la ligne de l'image
	// sur les lignes paires, les impaires sont remplies par le faux SDL (copie, ou assombries en TV) ; le pas
	// annoncé au faux SDL est double. Le firmware agrandit le framebuffer en gardant ses
	// proportions (vu le 2026-12-13) : il ne peut pas doubler la hauteur seul.
	unsigned nLineScale = BenchInfo_LinesHalved () ? 2 : 1;
	unsigned nFBHeight = nHeight * nLineScale;
	unsigned nFBWidth = (nFBHeight * 16 / 9 + 15) & ~15u;
	unsigned nTop = 0;		// lignes au-dessus de l'image
	// place pour le panneau de la barre d'état à droite (monochrome 640x400 : framebuffer
	// 768x432, image centrée en hauteur) ; couleur : 960 = 832 + 128, rien ne change
	if (nFBWidth < nWidth + PanelWidth)
	{
		nFBWidth = (nWidth + PanelWidth + 15) & ~15u;
		unsigned nH = nFBWidth * 9 / 16;
		if (nH > nFBHeight)
		{
			nTop = (nH - nFBHeight) / 2;
			nFBHeight = nH;
		}
	}

	// trois images l'une sous l'autre, utilisées si la case VSync est cochée (compat/sdl_fake.c) ;
	// une seule si le firmware refuse (mémoire du GPU)
	bool bTriple = true;
	s_nVideoBuffers = VideoBuffers;
	s_pFrameBuffer = new CBcmFrameBuffer (nFBWidth, nFBHeight, 32,
					      nFBWidth, nFBHeight * s_nVideoBuffers);
	if (   bTriple && s_pFrameBuffer != 0
	    && (   !s_pFrameBuffer->Initialize ()
		|| s_pFrameBuffer->GetSize () < s_pFrameBuffer->GetPitch () * nFBHeight * VideoBuffers))
	{
		CLogger::Get ()->Write (From, LogWarning, "écran : une seule image (triple refusé)");
		delete s_pFrameBuffer;
		s_nVideoBuffers = 1;
		s_pFrameBuffer = new CBcmFrameBuffer (nFBWidth, nFBHeight, 32);
		if (s_pFrameBuffer != 0 && !s_pFrameBuffer->Initialize ())
		{
			delete s_pFrameBuffer;
			s_pFrameBuffer = 0;
		}
	}
	else if (!bTriple && s_pFrameBuffer != 0 && !s_pFrameBuffer->Initialize ())
	{
		delete s_pFrameBuffer;
		s_pFrameBuffer = 0;
	}
	if (s_pFrameBuffer == 0)
	{
		CLogger::Get ()->Write (From, LogError, "framebuffer %ux%u refusé", nFBWidth, nFBHeight);
		s_nVideoBuffers = 1;
		return 0;
	}

	u8 *pBuffer = (u8 *) (uintptr) s_pFrameBuffer->GetBuffer ();
	unsigned nPitch = s_pFrameBuffer->GetPitch ();
	memset (pBuffer, 0, nPitch * nFBHeight * s_nVideoBuffers);

	CLogger::Get ()->Write (From, LogNotice, "écran : image %dx%d dans un framebuffer %ux%u x %d%s",
				nWidth, nHeight, nFBWidth, nFBHeight, s_nVideoBuffers,
				nLineScale == 2 ? " (une ligne d'image pour deux lignes)" : "");

	*pPitch = (int) (nPitch * nLineScale);
	*pBand = (int) (nFBWidth - nWidth) / 2;
	return pBuffer + nTop * nPitch + (nFBWidth - nWidth) / 2 * 4;
}

void HostVideo_FrameBuffer (unsigned char **ppBase, int *pPitch, int *pW, int *pH)
{
	if (s_pFrameBuffer == 0)
	{
		*ppBase = 0;
		*pPitch = *pW = *pH = 0;
		return;
	}
	*ppBase = (unsigned char *) (uintptr) s_pFrameBuffer->GetBuffer ();
	*pPitch = (int) s_pFrameBuffer->GetPitch ();
	*pW = (int) s_pFrameBuffer->GetWidth ();
	*pH = (int) s_pFrameBuffer->GetHeight ();
}

int HostVideo_Buffers (void)
{
	return s_nVideoBuffers;
}

int HostVideo_Show (int n)
{
	if (s_pFrameBuffer == 0)
	{
		return 0;
	}
	DataSyncBarrier ();		// pixels écrits avant la demande
	unsigned nStart = CTimer::GetClockTicks ();
	boolean bOK = s_pFrameBuffer->SetVirtualOffset (0, n * s_pFrameBuffer->GetHeight ());
	unsigned nTime = CTimer::GetClockTicks () - nStart;
	s_nShowSum += nTime;
	s_nShowCount++;
	if (nTime > s_nShowMax)
	{
		s_nShowMax = nTime;
	}
	if (!bOK)
	{
		CLogger::Get ()->Write (From, LogError, "écran : changement d'image refusé");
	}
	return bOK;
}

// --- compteur de cycles du Cortex-A53 (AArch32, PL1) --------------------------------------

static void CycleCounterInit (void)
{
	u32 nPMCR;
	asm volatile ("mrc p15, 0, %0, c9, c12, 0" : "=r" (nPMCR));
	nPMCR |= 1 << 0;		// E : compteurs actifs
	nPMCR &= ~(1 << 3);		// D : pas de division par 64
	asm volatile ("mcr p15, 0, %0, c9, c12, 0" :: "r" (nPMCR));
	asm volatile ("mcr p15, 0, %0, c9, c12, 1" :: "r" (1u << 31));	// PMCNTENSET : PMCCNTR
	asm volatile ("isb");
}

static inline u32 Cycles (void)
{
	u32 nValue;
	asm volatile ("mrc p15, 0, %0, c9, c13, 0" : "=r" (nValue));
	return nValue;
}

// --- mesures -------------------------------------------------------------------------------

struct TStats
{
	unsigned nFrames;
	u64 nFrameSum, nVideoSum, nSoundSum, nCPUSum;	// en cycles
	u32 nFrameMax, nVideoMax, nSoundMax, nCPUMax;

	void Clear (void) { memset (this, 0, sizeof *this); }

	void Add (u32 nFrame, u32 nVideo, u32 nSound)
	{
		u32 nCPU = nFrame - nVideo - nSound;
		nFrames++;
		nFrameSum += nFrame; nVideoSum += nVideo; nSoundSum += nSound; nCPUSum += nCPU;
		if (nFrame > nFrameMax) nFrameMax = nFrame;
		if (nVideo > nVideoMax) nVideoMax = nVideo;
		if (nSound > nSoundMax) nSoundMax = nSound;
		if (nCPU > nCPUMax) nCPUMax = nCPU;
	}

	void Merge (const TStats &Other)
	{
		nFrames += Other.nFrames;
		nFrameSum += Other.nFrameSum; nVideoSum += Other.nVideoSum;
		nSoundSum += Other.nSoundSum; nCPUSum += Other.nCPUSum;
		if (Other.nFrameMax > nFrameMax) nFrameMax = Other.nFrameMax;
		if (Other.nVideoMax > nVideoMax) nVideoMax = Other.nVideoMax;
		if (Other.nSoundMax > nSoundMax) nSoundMax = Other.nSoundMax;
		if (Other.nCPUMax > nCPUMax) nCPUMax = Other.nCPUMax;
	}

	// « moy/max » en µs ; nMHz = fréquence du processeur pendant la mesure
	void Print (const char *pTitle, unsigned nMHz) const
	{
		if (nFrames == 0 || nMHz == 0)
		{
			return;
		}

		u64 nDiv = (u64) nFrames * nMHz;
		unsigned nFrameAvg = (unsigned) (nFrameSum / nDiv);
		CLogger::Get ()->Write (From, LogNotice,
			"%s %4u MHz %4u im : image %5u/%5u us (%3u %% de 20 ms)"
			" | cpu %5u/%5u | video %5u/%5u | son %5u/%5u",
			pTitle, nMHz, nFrames,
			nFrameAvg, nFrameMax / nMHz, nFrameAvg / 200,
			(unsigned) (nCPUSum / nDiv), nCPUMax / nMHz,
			(unsigned) (nVideoSum / nDiv), nVideoMax / nMHz,
			(unsigned) (nSoundSum / nDiv), nSoundMax / nMHz);
	}
};

#ifdef DEV_TOOLS
static bool s_bBench;			// mode banc (--bench-vbls)
static unsigned s_nTotalVBLs = 0;
static unsigned s_nWarmupBlocks = 3;
#else
static const bool s_bBench = false;
static const unsigned s_nTotalVBLs = 0;
static const unsigned s_nWarmupBlocks = 3;
#endif
static unsigned s_nBlockVBLs = 0;

static bool s_bMeasuring;		// faux pendant la première image (pas de départ)
static u32 s_nFrameStart;
static u32 s_nVideo, s_nSound;		// image en cours
static unsigned s_nVBLs, s_nBlock;
static unsigned s_nBlockMHz;
static TStats s_Block;
static TStats s_Total[2];		// hors démarrage : [0] 600 MHz, [1] 1200 MHz
static unsigned s_TotalMHz[2];
static u64 s_nLastVBLUs;		// régularité de la cadence (mode normal)
static u32 s_nPeriodMin = ~0u, s_nPeriodMax;

#ifdef DEV_TOOLS
// --- échantillonnage du PC du 68000 (100 Hz, interruption du timer de Circle) -------------
// Par bloc : adresses regroupées par 64 octets, les plus fréquentes affichées.

#define PC_BUCKET_SHIFT	6
#define PC_MAX_BUCKETS	128

struct TPCBucket
{
	u32 nAddress;
	unsigned nCount;
};

static volatile bool s_bSampling;
static TPCBucket s_PCBuckets[PC_MAX_BUCKETS];
static unsigned s_nPCBuckets, s_nPCSamples, s_nPCOverflow;
static unsigned s_nPCSuper, s_nPCIPL[8];

static void PCSampleHandler (void)
{
	if (!s_bSampling)
	{
		return;
	}

	u32 nPC = BenchInfo_GetPC () & 0xFFFFFF;
	int nSR = BenchInfo_GetSR ();
	s_nPCSamples++;
	if (nSR & 0x2000)
	{
		s_nPCSuper++;
	}
	s_nPCIPL[(nSR >> 8) & 7]++;

	u32 nAddress = nPC >> PC_BUCKET_SHIFT << PC_BUCKET_SHIFT;
	for (unsigned i = 0; i < s_nPCBuckets; i++)
	{
		if (s_PCBuckets[i].nAddress == nAddress)
		{
			s_PCBuckets[i].nCount++;
			return;
		}
	}

	if (s_nPCBuckets < PC_MAX_BUCKETS)
	{
		s_PCBuckets[s_nPCBuckets].nAddress = nAddress;
		s_PCBuckets[s_nPCBuckets].nCount = 1;
		s_nPCBuckets++;
	}
	else
	{
		s_nPCOverflow++;
	}
}

static void PCPrintAndClear (void)
{
	s_bSampling = false;	// le gestionnaire ne touche plus aux tableaux

	if (s_nPCSamples > 0)
	{
		CString Line;
		for (unsigned nTop = 0; nTop < 6; nTop++)
		{
			unsigned nBest = PC_MAX_BUCKETS;
			for (unsigned i = 0; i < s_nPCBuckets; i++)
			{
				if (   s_PCBuckets[i].nCount > 0
				    && (nBest == PC_MAX_BUCKETS || s_PCBuckets[i].nCount > s_PCBuckets[nBest].nCount))
				{
					nBest = i;
				}
			}
			if (nBest == PC_MAX_BUCKETS)
			{
				break;
			}

			CString Item;
			Item.Format (" %06X:%u%%", s_PCBuckets[nBest].nAddress,
				     s_PCBuckets[nBest].nCount * 100 / s_nPCSamples);
			Line.Append (Item);
			s_PCBuckets[nBest].nCount = 0;
		}

		CLogger::Get ()->Write (From, LogNotice,
			"   pc %u éch., superviseur %u%%, masque IPL 0..7 %u/%u/%u/%u/%u/%u/%u/%u%%,"
			" autres %u ; zones de 64 o :%s",
			s_nPCSamples, s_nPCSuper * 100 / s_nPCSamples,
			s_nPCIPL[0] * 100 / s_nPCSamples, s_nPCIPL[1] * 100 / s_nPCSamples,
			s_nPCIPL[2] * 100 / s_nPCSamples, s_nPCIPL[3] * 100 / s_nPCSamples,
			s_nPCIPL[4] * 100 / s_nPCSamples, s_nPCIPL[5] * 100 / s_nPCSamples,
			s_nPCIPL[6] * 100 / s_nPCSamples, s_nPCIPL[7] * 100 / s_nPCSamples,
			s_nPCOverflow, (const char *) Line);
	}

	s_nPCBuckets = s_nPCSamples = s_nPCOverflow = s_nPCSuper = 0;
	memset (s_nPCIPL, 0, sizeof s_nPCIPL);
	s_bSampling = true;
}
#endif	// DEV_TOOLS

#ifdef DEV_TOOLS
// fréquence réellement mesurée par le firmware (pas celle demandée), température et état
// de bridage (PROPTAG_GET_THROTTLED : bit 0 sous-tension, 1 fréquence plafonnée, 2 bridé,
// 3 limite douce de température ; bits 16-19 : mêmes états survenus depuis le démarrage)
static void LogClock (void)
{
	CBcmPropertyTags Tags;
	TPropertyTagClockRate Clock;
	Clock.nClockId = CLOCK_ID_ARM;
	unsigned nMeasured = Tags.GetTag (PROPTAG_GET_CLOCK_RATE_MEASURED, &Clock, sizeof Clock, 4)
			     ? (Clock.nRate + 500000) / 1000000 : 0;
	TPropertyTagSimple Throttled;
	Throttled.nValue = 0xFFFF;		// demande d'effacer les bits « depuis le démarrage »
	unsigned nThrottled = Tags.GetTag (PROPTAG_GET_THROTTLED, &Throttled, sizeof Throttled, 4)
			      ? Throttled.nValue : 0xFFFFFFFF;
	CLogger::Get ()->Write (From, LogNotice, "   horloge ARM mesurée %u MHz, %u °C,"
				" bridage 0x%05X%s", nMeasured, CCPUThrottle::Get ()->GetTemperature (),
				nThrottled, nThrottled & 0x50005 ? " (sous-tension ou bridé !)" : "");
}
#endif

static void SetBlockSpeed (void)
{
	CCPUThrottle *pThrottle = CCPUThrottle::Get ();
	bool bLow = s_bBench && s_nBlock >= s_nWarmupBlocks && ((s_nBlock - s_nWarmupBlocks) & 1) == 0;
	pThrottle->SetSpeed (bLow ? CPUSpeedLow : CPUSpeedMaximum, TRUE);
	s_nBlockMHz = (pThrottle->GetClockRate () + 500000) / 1000000;
}

bool __wrap_Screen_Draw (void)
{
	u32 nStart = Cycles ();
	VideoCore_Wait ();		// conversion précédente finie (cœur 2)
	bool bResult = __real_Screen_Draw ();
	s_nVideo += Cycles () - nStart;
	return bResult;
}

#ifdef SOUND_PROFILE
// répartition du temps du son (make SOUND_PROFILE=1, patch Hatari 0006)
extern "C" uint32_t Sound_Profile[3];		// cycles : YM 250 kHz, rééchantillonnage, DMA + filtres
static u32 s_nSoundCalls;			// appels de Sound_Update dans l'image (écritures YM, DMA)
static u64 s_nProfSum[3];
static u32 s_nProfYMMax, s_nCallsSum, s_nCallsMax, s_nProfFrames;

static void SoundProfileFrame (void)
{
	if (Sound_Profile[0] > s_nProfYMMax) s_nProfYMMax = Sound_Profile[0];
	if (s_nSoundCalls > s_nCallsMax) s_nCallsMax = s_nSoundCalls;
	s_nCallsSum += s_nSoundCalls;
	s_nSoundCalls = 0;
	for (unsigned i = 0; i < 3; i++)
	{
		s_nProfSum[i] += Sound_Profile[i];
		Sound_Profile[i] = 0;
	}
	s_nProfFrames++;
}

static void SoundProfilePrint (unsigned nMHz)
{
	if (s_nProfFrames == 0 || nMHz == 0) return;
	u64 nDiv = (u64) s_nProfFrames * nMHz;
	CLogger::Get ()->Write (From, LogNotice, "   profil son (us/image) : YM 250 kHz %u (max %u),"
				" reechantillonnage %u, DMA+filtres %u ; appels par image %u, max %u",
				(unsigned) (s_nProfSum[0] / nDiv), s_nProfYMMax / nMHz,
				(unsigned) (s_nProfSum[1] / nDiv), (unsigned) (s_nProfSum[2] / nDiv),
				s_nCallsSum / s_nProfFrames, s_nCallsMax);
	s_nProfSum[0] = s_nProfSum[1] = s_nProfSum[2] = 0;
	s_nProfYMMax = s_nCallsSum = s_nCallsMax = s_nProfFrames = 0;
}
#endif

void __wrap_Sound_Update (uint64_t CPU_Clock)
{
#ifdef SOUND_PROFILE
	s_nSoundCalls++;
#endif
	u32 nStart = Cycles ();
	__real_Sound_Update (CPU_Clock);
	s_nSound += Cycles () - nStart;
}

void __wrap_Sound_Update_VBL (void)
{
	u32 nStart = Cycles ();
	__real_Sound_Update_VBL ();
	s_nSound += Cycles () - nStart;
}

void __wrap_Main_WaitOnVbl (void)
{
	// la carte son de l'hôte : le rappel audio de Hatari rend tout ce qu'il a calculé depuis
	// l'image précédente (nGeneratedSamples, au rythme du temps émulé), poussé vers la prise
	// casque (hostaudio.cpp) ; l'écart d'horloge est rattrapé côté sortie
	if (g_bFloppySaveRequest)
	{
		FloppySave_All (0);
		g_bFloppySaveRequest = 0;
	}
	HardDiskRule_ShowPending ();		// alerte de la règle des volumes, au démarrage
#ifdef DEV_TOOLS
	int nMegaSte = __atomic_exchange_n (&g_nMegaSteRequest, 0, __ATOMIC_ACQ_REL);
	if (nMegaSte != 0)
	{
		BenchInfo_SetMegaSteCtrl (nMegaSte & 0xFF);	// commande série « megaste »
	}
#endif

#ifdef DIAG_TRACE
	Diag_Frame ();
#endif
	int nFreq = SdlFake_AudioFreq ();
#ifdef SOUND_SPLIT
	{
		// son calculé par le cœur 3 (soundcore.cpp), qui pousse lui-même dans l'anneau
		u32 nStart = Cycles ();
		Sound_SplitFrame (nFreq > 0);
		s_nSound += Cycles () - nStart;
	}
#else
	if (nFreq > 0 && nGeneratedSamples > 0)
	{
		u32 nStart = Cycles ();
		SdlFake_AudioPump (nGeneratedSamples);
		s_nSound += Cycles () - nStart;
	}
#endif

#ifdef SOUND_PROFILE
	SoundProfileFrame ();
#endif
	u32 nNow = Cycles ();
	if (s_bMeasuring)
	{
		s_Block.Add (nNow - s_nFrameStart, s_nVideo, s_nSound);
	}

	Profiler_EndWork ();
	__real_Main_WaitOnVbl ();	// --benchmark : n'attend pas ; sinon cadence à 50 Hz

	// vitesse de l'émulation en % d'un vrai ST (avance rapide), sur des fenêtres de 0,5 s
	{
		static u64 nSpeedStart;
		static unsigned nSpeedVBLs;
		u64 nUs = CTimer::GetClockTicks64 ();
		if (nSpeedStart == 0)
		{
			nSpeedStart = nUs;
		}
		nSpeedVBLs++;
		if (nUs - nSpeedStart >= 500000 && nScreenRefreshRate > 0)
		{
			g_nEmuSpeedPct = (unsigned) ((u64) nSpeedVBLs * 100000000u
						     / ((nUs - nSpeedStart) * nScreenRefreshRate));
			nSpeedStart = nUs;
			nSpeedVBLs = 0;
		}
	}

	// régularité : intervalle entre deux retours de Main_WaitOnVbl (20 ms attendues)
	u64 nNowUs = CTimer::GetClockTicks64 ();
	if (s_nLastVBLUs != 0)
	{
		u32 nPeriod = (u32) (nNowUs - s_nLastVBLUs);
		if (nPeriod < s_nPeriodMin) s_nPeriodMin = nPeriod;
		if (nPeriod > s_nPeriodMax) s_nPeriodMax = nPeriod;
	}
	s_nLastVBLUs = nNowUs;

	if (s_bMeasuring && !Profiler_IsDumping () && ++s_nVBLs % s_nBlockVBLs == 0)
	{
		// mesures périodiques au journal : version de développement seulement (version
		// publique : démarrage et événements seulement, choix de l'utilisateur du 2026-12-30)
#ifdef DEV_TOOLS
		char Title[32];
		snprintf (Title, sizeof Title, "bloc %2u %2dMHz%s", s_nBlock, BenchInfo_CpuFreq (),
			  BenchInfo_CycleExact () ? " CE" : "");
		s_Block.Print (Title, s_nBlockMHz);
		if (s_bBench)
		{
			PCPrintAndClear ();
		}
		else
		{
			CLogger::Get ()->Write (From, LogNotice, "   période entre VBL : %u à %u us"
						" (cœur %u)", s_nPeriodMin, s_nPeriodMax,
						CMultiCoreSupport::ThisCore ());
			LogClock ();
#ifdef SOUND_PROFILE
			SoundProfilePrint (s_nBlockMHz);
#endif
			unsigned nConvAvg, nConvMax, nConvs, nWaitSum, nWaitMax;
			VideoCore_Stats (&nConvAvg, &nConvMax, &nConvs, &nWaitSum, &nWaitMax);
			CLogger::Get ()->Write (From, LogNotice, "   vidéo cœur 2 : %u conversions,"
						" %u/%u us ; attente du cœur 1 : %u us en tout, max %u",
						nConvs, nConvAvg, nConvMax, nWaitSum, nWaitMax);
			unsigned nShows = s_nShowCount;
			CLogger::Get ()->Write (From, LogNotice, "   écran : %d tampon(s), VSync %s, %u changements"
						" d'image, demande au firmware %u/%u us", s_nVideoBuffers,
						BenchInfo_UseVsync () ? "oui" : "non", nShows,
						nShows ? s_nShowSum / nShows : 0, s_nShowMax);
			unsigned nLevel, nUnder, nDrop, nRep, nOver;
			HostAudio_Stats (&nLevel, &nUnder, &nDrop, &nRep, &nOver);
			CLogger::Get ()->Write (From, LogNotice, "   son : anneau %u, trous %u, retirés %u,"
						" répétés %u, débordements %u", nLevel, nUnder, nDrop,
						nRep, nOver);
#ifdef SOUND_SPLIT
			unsigned nRenderSum, nRenderMax, nSoundWait;
			SoundCore_Stats (&nRenderSum, &nRenderMax, &nSoundWait);
			CLogger::Get ()->Write (From, LogNotice, "   son cœur 3 : %u us par image, max %u"
						" d'un coup ; attente du cœur 1 : %u us en tout",
						nRenderSum / s_nBlockVBLs, nRenderMax, nSoundWait);
#endif
		}
#endif	// DEV_TOOLS
		s_nShowSum = s_nShowMax = s_nShowCount = 0;
		s_nPeriodMin = ~0u;
		s_nPeriodMax = 0;

		if (s_nBlock >= s_nWarmupBlocks)
		{
			unsigned i = s_nBlockMHz < 900 ? 0 : 1;
			s_Total[i].Merge (s_Block);
			s_TotalMHz[i] = s_nBlockMHz;
		}

		s_Block.Clear ();
		s_nBlock++;

		if (s_bBench && s_nVBLs >= s_nTotalVBLs)
		{
			Main_SetQuitValue (0);	// M68000_Start revient, puis hatari_main
		}
		else
		{
			SetBlockSpeed ();
		}
	}

	s_bMeasuring = true;
	s_nVideo = s_nSound = 0;
	Profiler_BeginWork ();
	s_nFrameStart = Cycles ();
}

// --- options -------------------------------------------------------------------------------

static char s_ArgsText[MAX_ARGS_TEXT];

static int ReadArgs (char **ppArgv)
{
	int nArgc = 0;
	ppArgv[nArgc++] = (char *) "hatari";
	ppArgv[nArgc++] = (char *) "--benchmark";	// retiré plus bas hors mode banc

	FILE *pFile = fopen (ARGS_FILE, "r");
	if (pFile != 0)
	{
		size_t nLen = fread (s_ArgsText, 1, sizeof s_ArgsText - 1, pFile);
		fclose (pFile);
		s_ArgsText[nLen] = '\0';
		CLogger::Get ()->Write (From, LogNotice, "options lues dans " ARGS_FILE);
	}
	else
	{
		// aucune option : elles l'emporteraient sur hatari.cfg. Valeurs de départ :
		// __wrap_Configuration_SetDefault (floppysave.c)
		s_ArgsText[0] = '\0';
		CLogger::Get ()->Write (From, LogNotice, ARGS_FILE " absent : aucune option");
	}

	for (char *pToken = strtok (s_ArgsText, " \t\r\n"); pToken != 0 && nArgc < MAX_ARGS - 1;
	     pToken = strtok (0, " \t\r\n"))
	{
		ppArgv[nArgc++] = pToken;
	}
	ppArgv[nArgc] = 0;

	// options du banc : retirées avant de passer la liste à Hatari
	int nOut = 1;
#ifdef DEV_TOOLS
	for (int i = 1; i < nArgc; i++)
	{
		unsigned *pValue = 0;
		if (strcmp (ppArgv[i], "--bench-vbls") == 0)		pValue = &s_nTotalVBLs;
		else if (strcmp (ppArgv[i], "--bench-block") == 0)	pValue = &s_nBlockVBLs;
		else if (strcmp (ppArgv[i], "--bench-warmup") == 0)	pValue = &s_nWarmupBlocks;

		if (pValue != 0 && i + 1 < nArgc)
		{
			*pValue = (unsigned) atoi (ppArgv[++i]);
			continue;
		}

		ppArgv[nOut++] = ppArgv[i];
	}
	ppArgv[nOut] = 0;

	s_bBench = s_nTotalVBLs > 0;
#else
	nOut = nArgc;
#endif
	if (!s_bBench)
	{
		memmove (&ppArgv[1], &ppArgv[2], (nOut - 1) * sizeof *ppArgv);	// sans --benchmark
		nOut--;
	}

	if (s_nBlockVBLs == 0)
	{
		s_nBlockVBLs = s_bBench ? 100 : 250;
	}

	return nOut;
}

int HostBench_Run (void)
{
	static char *Argv[MAX_ARGS];
	int nArgc = ReadArgs (Argv);

	CString Line;
	for (int i = 0; i < nArgc; i++)
	{
		Line.Append (Argv[i]);
		Line.Append (" ");
	}
	CLogger::Get ()->Write (From, LogNotice, "%s", (const char *) Line);
	if (s_bBench)
	{
		CLogger::Get ()->Write (From, LogNotice, "banc : %u images, blocs de %u, %u blocs de"
					" démarrage à 1200 MHz, puis 600 / 1200 MHz en alternance ;"
					" temps moy/max", s_nTotalVBLs, s_nBlockVBLs, s_nWarmupBlocks);
	}
	else
	{
		CLogger::Get ()->Write (From, LogNotice, "temps réel à 1200 MHz, mesures tous les %u VBL"
					" (moy/max)", s_nBlockVBLs);
	}

	CycleCounterInit ();
#ifdef DEV_TOOLS
	if (s_bBench)
	{
		// échantillonnage du PC du 68000 (100 Hz, cœur 0) : affiché en mode banc seulement
		CTimer::Get ()->RegisterPeriodicHandler (PCSampleHandler);
		s_bSampling = true;
	}
#endif
	s_nBlock = 0;
	SetBlockSpeed ();

	// dossier courant = dossier de Hatari sur la carte : sans $HOME, Hatari y range sa
	// configuration (SD:/data/hatari/hatari.cfg, Paths_InitHomeDirs) et y ouvre le sélecteur
	// de « Load/Save config »
	if (chdir (CONFDIR) != 0)
	{
		CLogger::Get ()->Write (From, LogWarning, "chdir %s impossible : configuration à la"
					" racine de la carte", CONFDIR);
	}

	// 20 dernières minutes de son (240 Mo), gardées pour la capture (capture.c)
	if (!SoundRec_Init (SOUNDREC_MAX_MINUTES * 60 * SOUNDREC_MAX_RATE))
	{
		CLogger::Get ()->Write (From, LogWarning, "pas assez de mémoire : pas de capture du son");
	}

	int nResult = hatari_main (nArgc, Argv);
#ifdef DEV_TOOLS
	s_bSampling = false;
#endif

	CLogger::Get ()->Write (From, LogNotice, "bilan hors démarrage :");
	s_Total[0].Print ("total  ", s_TotalMHz[0]);
	s_Total[1].Print ("total  ", s_TotalMHz[1]);
	CLogger::Get ()->Write (From, LogNotice, "température %u °C",
				CCPUThrottle::Get ()->GetTemperature ());

	return nResult;
}
