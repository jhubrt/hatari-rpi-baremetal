//
// profiler.cpp : où passe le temps d'un ou plusieurs cœurs (mode d'emploi : profiler.h)
//
// Chaque cœur mesuré s'interrompt lui-même (son minuteur virtuel, intervalle variable pour
// ne pas se caler sur un travail périodique) et note l'adresse du code interrompu. Aucun
// autre cœur n'intervient pendant la mesure.
// C'est une FIQ et non une IRQ : le gestionnaire d'IRQ de Circle ne connaît pas les minuteurs
// des cœurs 1 à 3, et la FIQ relève aussi le code des interruptions ordinaires (cœur 0).
//
#include "profiler.h"
#include "rawuart.h"
#include <circle/bcm2836.h>
#include <circle/exceptionstub.h>
#include <circle/logger.h>
#include <circle/memorymap.h>
#include <circle/multicore.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <new>

#if AARCH != 32 || RASPPI < 2 || RASPPI > 3
	#error profiler.cpp : Raspberry Pi 2 ou 3 en 32 bits seulement
#endif

static const char From[] = "profil";

extern "C" unsigned char _start, _etext;

// compteurs matériels (numéros d'événements : Cortex-A53 TRM, chapitre PMU)
static const struct { u32 nEvent; const char *pName; } Events[] =
{
	{ 0x08, "instructions" },
	{ 0x01, "defauts L1 instructions" },
	{ 0x03, "defauts L1 donnees" },
	{ 0x17, "defauts L2" },
	{ 0x10, "branchements mal predits" },
	{ 0xE7, "cycles d'attente de lecture memoire" },
};
static const unsigned EventCount = sizeof Events / sizeof Events[0];

enum { StateIdle, StateArmed, StateRunning, StateDone };

// État d'un cœur : écrit par ce cœur pendant la mesure, par le cœur 0 avant et après.
// Aligné : pas de ligne de cache partagée entre deux cœurs.
struct alignas (64) TCoreProfile
{
	volatile unsigned nState;
	volatile bool bWorking;		// entre BeginWork et EndWork
	bool bCounting;			// travail commencé pendant la mesure
	u16 *pCount;			// un compteur par instruction du noyau, gardé ensuite
	unsigned nTicks, nStart, nEnd;	// durée demandée, début et fin de la mesure (µs)
	unsigned nRandom;

	unsigned nSamples;		// travail (adresses relevées)
	unsigned nIRQ;			// dont dans une interruption ordinaire
	unsigned nIdle;			// attente
	unsigned nOutside;		// adresses hors du noyau

	unsigned nUnits;		// travaux mesurés
	u64 nWorkTicks, nCycles, nEvents[EventCount];
	u32 nWorkStart, nCycleStart, nEventStart[EventCount];
};
static TCoreProfile s_Core[CORES];

static unsigned s_nMask;		// cœurs de la mesure en cours (cœur 0 seulement)
static unsigned s_nStartTicks, s_nSeconds;
static unsigned s_nWords;
static volatile bool s_bDumping;

// --- registres du cœur courant ---------------------------------------------------------------

// IRQ et FIQ ensemble : une IRQ reçue avec la seule FIQ coupée arrête Circle sur une
// assertion dès que son traitement prend un verrou (EnterCritical, vu sur le cœur 0)
static inline u32 MaskInterrupts (void)
{
	u32 nCPSR;
	asm volatile ("mrs %0, cpsr" : "=r" (nCPSR));
	asm volatile ("cpsid if" ::: "memory");
	return nCPSR;
}

static inline void UnmaskInterrupts (u32 nCPSR)
{
	asm volatile ("msr cpsr_c, %0" :: "r" (nCPSR) : "memory");
}

static u32 ReadEvent (unsigned i)
{
	u32 nValue;
	asm volatile ("mcr p15, 0, %0, c9, c12, 5" :: "r" (i));		// PMSELR
	asm volatile ("isb");
	asm volatile ("mrc p15, 0, %0, c9, c13, 2" : "=r" (nValue));	// PMXEVCNTR
	return nValue;
}

static u32 ReadCycles (void)
{
	u32 nValue;
	asm volatile ("mrc p15, 0, %0, c9, c13, 0" : "=r" (nValue));	// PMCCNTR
	return nValue;
}

static void StartCounters (void)
{
	u32 nPMCR;
	asm volatile ("mrc p15, 0, %0, c9, c12, 0" : "=r" (nPMCR));
	nPMCR |= 1 << 0;		// E : compteurs actifs
	nPMCR &= ~(1 << 3);		// D : pas de division des cycles par 64
	asm volatile ("mcr p15, 0, %0, c9, c12, 0" :: "r" (nPMCR));
	for (unsigned i = 0; i < EventCount; i++)
	{
		asm volatile ("mcr p15, 0, %0, c9, c12, 5" :: "r" (i));			// PMSELR
		asm volatile ("isb");
		asm volatile ("mcr p15, 0, %0, c9, c13, 1" :: "r" (Events[i].nEvent));	// PMXEVTYPER
	}
	asm volatile ("mcr p15, 0, %0, c9, c12, 1"					// PMCNTENSET
		      :: "r" (1u << 31 | ((1u << EventCount) - 1)));
	asm volatile ("isb");
}

#define TIMER_CONTROL(core)	(ARM_LOCAL_TIMER_INT_CONTROL0 + 4 * (core))
#define TIMER_VIRTUAL_FIQ	(1 << 7)		// minuteur virtuel (CNTV) vers la FIQ

static void StartTimer (TCoreProfile *p)		// prochaine interruption dans ~1 ms
{
	p->nRandom = p->nRandom * 1103515245 + 12345;
	// le compteur avance à 1 MHz (réglage vérifié par CTimer::Initialize)
	asm volatile ("mcr p15, 0, %0, c14, c3, 0" :: "r" (850 + ((p->nRandom >> 16) & 0xFF)));	// CNTV_TVAL
	asm volatile ("mcr p15, 0, %0, c14, c3, 1" :: "r" (1));		// CNTV_CTL : en marche
	asm volatile ("isb");
}

static void StopTimer (void)
{
	asm volatile ("mcr p15, 0, %0, c14, c3, 1" :: "r" (0));
	asm volatile ("isb");
}

// --- cœur mesuré (interruptions coupées ou dans la FIQ) ------------------------------------------------

static void CloseWork (TCoreProfile *p)
{
	if (!p->bCounting)
	{
		return;
	}
	p->bCounting = false;
	p->nCycles += ReadCycles () - p->nCycleStart;
	for (unsigned i = 0; i < EventCount; i++)
	{
		p->nEvents[i] += ReadEvent (i) - p->nEventStart[i];
	}
	p->nWorkTicks += CTimer::GetClockTicks () - p->nWorkStart;
	p->nUnits++;
}

static void Finish (TCoreProfile *p, unsigned nCore)
{
	CloseWork (p);
	StopTimer ();
	write32 (TIMER_CONTROL (nCore), read32 (TIMER_CONTROL (nCore)) & ~TIMER_VIRTUAL_FIQ);
	p->nEnd = CTimer::GetClockTicks ();
	DataSyncBarrier ();
	p->nState = StateDone;
}

void Profiler_BeginWork (void)
{
	unsigned nCore = CMultiCoreSupport::ThisCore ();
	TCoreProfile *p = &s_Core[nCore];
	if (p->nState != StateArmed && p->nState != StateRunning)
	{
		p->bWorking = true;
		return;
	}

	u32 nCPSR = MaskInterrupts ();
	p->bWorking = true;
	unsigned nArmed = StateArmed;
	if (p->nState == StateRunning)
	{
		if (CTimer::GetClockTicks () - p->nStart >= p->nTicks)
		{
			Finish (p, nCore);
		}
	}
	// le cœur 0 peut annuler une mesure qui n'a pas commencé (Profiler_Poll)
	else if (__atomic_compare_exchange_n (&p->nState, &nArmed, (unsigned) StateRunning, false,
					      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
	{
		StartCounters ();
		p->nStart = CTimer::GetClockTicks ();
		write32 (TIMER_CONTROL (nCore), read32 (TIMER_CONTROL (nCore)) | TIMER_VIRTUAL_FIQ);
		StartTimer (p);
	}
	if (p->nState == StateRunning)
	{
		p->nWorkStart = CTimer::GetClockTicks ();
		for (unsigned i = 0; i < EventCount; i++)
		{
			p->nEventStart[i] = ReadEvent (i);
		}
		p->nCycleStart = ReadCycles ();
		p->bCounting = true;
	}
	UnmaskInterrupts (nCPSR);
}

void Profiler_EndWork (void)
{
	TCoreProfile *p = &s_Core[CMultiCoreSupport::ThisCore ()];
	if (p->nState == StateRunning)
	{
		u32 nCPSR = MaskInterrupts ();
		CloseWork (p);
		p->bWorking = false;
		UnmaskInterrupts (nCPSR);
		return;
	}
	p->bWorking = false;
}

// FIQStub (Circle, lib/exceptionstub.S) empile r0-r3, r12 et l'adresse de retour en haut de
// la pile FIQ du cœur. Ni journal ni verrou ici : le code interrompu peut en tenir un.
static void SampleHandler (void *pParam)
{
	unsigned nCore = CMultiCoreSupport::ThisCore ();
	TCoreProfile *p = &s_Core[nCore];
	if (p->nState != StateRunning)
	{
		StopTimer ();
		return;
	}

	u32 nSPSR;
	asm volatile ("mrs %0, spsr" : "=r" (nSPSR));
	bool bInIRQ = (nSPSR & 0x1F) == 0x12;	// une interruption pendant l'attente est du travail
	if (p->bWorking || bInIRQ)
	{
		uintptr nTop = MEM_FIQ_STACK + EXCEPTION_STACK_SIZE * nCore;
		u32 nPC = *(volatile u32 *) (nTop - 4);
		u32 nIndex = (nPC - (u32) (uintptr) &_start) / 4;
		if (nIndex >= s_nWords)
		{
			p->nOutside++;
		}
		else if (p->pCount[nIndex] != 0xFFFF)
		{
			p->pCount[nIndex]++;
		}
		p->nSamples++;
		p->nIRQ += bInIRQ;
	}
	else
	{
		p->nIdle++;
	}

	// fin : pendant une attente, sinon au prochain BeginWork ; au pire 1 s plus tard
	unsigned nElapsed = CTimer::GetClockTicks () - p->nStart;
	if (nElapsed >= p->nTicks + (p->bWorking ? 1000000 : 0))
	{
		Finish (p, nCore);
		return;
	}
	StartTimer (p);
}

// --- cœur 0 : commande et envoi --------------------------------------------------------------

bool Profiler_IsDumping (void)
{
	return s_bDumping;
}

bool Profiler_Start (unsigned nCoreMask, unsigned nSeconds)
{
	nCoreMask &= PROFILER_ALL_CORES;
	if (nCoreMask == 0 || nSeconds == 0 || nSeconds > 60)
	{
		CLogger::Get ()->Write (From, LogError, "cœurs 0 à 3, 1 à 60 secondes");
		return false;
	}
	if (s_nMask != 0)
	{
		CLogger::Get ()->Write (From, LogError, "mesure déjà en cours");
		return false;
	}
	if (FIQData.pHandler != 0)
	{
		CLogger::Get ()->Write (From, LogError, "FIQ déjà utilisée par un pilote");
		return false;
	}

	s_nWords = (unsigned) (&_etext - &_start) / 4;
	for (unsigned i = 0; i < CORES; i++)
	{
		TCoreProfile *p = &s_Core[i];
		if (!(nCoreMask & PROFILER_CORE (i)))
		{
			continue;
		}
		if (p->pCount == 0)
		{
			p->pCount = new (std::nothrow) u16[s_nWords];
		}
		if (p->pCount == 0)
		{
			CLogger::Get ()->Write (From, LogError, "mémoire insuffisante");
			return false;
		}
	}

	FIQData.pHandler = SampleHandler;
	for (unsigned i = 0; i < CORES; i++)
	{
		TCoreProfile *p = &s_Core[i];
		if (!(nCoreMask & PROFILER_CORE (i)))
		{
			continue;
		}
		memset (p->pCount, 0, s_nWords * sizeof p->pCount[0]);
		p->nSamples = p->nIRQ = p->nIdle = p->nOutside = p->nUnits = 0;
		p->nWorkTicks = p->nCycles = 0;
		memset (p->nEvents, 0, sizeof p->nEvents);
		p->bCounting = false;
		p->nRandom = 12345 + i;
		p->nTicks = nSeconds * 1000000;
		__atomic_store_n (&p->nState, (unsigned) StateArmed, __ATOMIC_RELEASE);
	}
	s_nMask = nCoreMask;
	s_nSeconds = nSeconds;
	s_nStartTicks = CTimer::GetClockTicks ();
	CLogger::Get ()->Write (From, LogNotice, "mesure pendant %u s, cœurs :%s%s%s%s", nSeconds,
				nCoreMask & 1 ? " 0" : "", nCoreMask & 2 ? " 1" : "",
				nCoreMask & 4 ? " 2" : "", nCoreMask & 8 ? " 3" : "");
	return true;
}

bool Profiler_Command (const char *pArgs, unsigned nDefaultMask)
{
	char Cores[8], Seconds[8];
	int nArgs = sscanf (pArgs, "%7s %7s", Cores, Seconds);
	if (nArgs < 1)
	{
		return Profiler_Start (nDefaultMask, 20);
	}
	if (nArgs == 1 && strcmp (Cores, "tous") != 0)
	{
		return Profiler_Start (nDefaultMask, atoi (Cores));
	}

	unsigned nMask = 0;
	if (strcmp (Cores, "tous") == 0)
	{
		nMask = PROFILER_ALL_CORES;
	}
	else
	{
		for (const char *c = Cores; *c != '\0'; c++)
		{
			if (*c < '0' || *c > '3')
			{
				nMask = 0;		// refusé par Profiler_Start
				break;
			}
			nMask |= PROFILER_CORE (*c - '0');
		}
	}
	return Profiler_Start (nMask, nArgs == 2 ? atoi (Seconds) : 20);
}

// Totaux en milliers : la newlib de circle-stdlib n'affiche pas les entiers de 64 bits (%llu)
static void DumpCore (unsigned nCore, void (*pAlive) (void))
{
	const TCoreProfile *p = &s_Core[nCore];
	char Line[200];
	snprintf (Line, sizeof Line, "PROFIL coeur=%u echantillons=%u irq=%u attente=%u dehors=%u"
		  " travaux=%u travail_us=%u duree_us=%u kcycles=%u\n", nCore, p->nSamples, p->nIRQ,
		  p->nIdle, p->nOutside, p->nUnits, (unsigned) p->nWorkTicks, p->nEnd - p->nStart,
		  (unsigned) (p->nCycles / 1000));
	RawPrint (Line);
	for (unsigned i = 0; i < EventCount; i++)
	{
		snprintf (Line, sizeof Line, "PROFIL compteur %u %s\n",
			  (unsigned) (p->nEvents[i] / 1000), Events[i].pName);
		RawPrint (Line);
	}

	// « PH adresse:nombre écart:nombre ... », en hexadécimal, écarts en instructions
	unsigned nLen = 0, nOnLine = 0, nLast = 0;
	for (unsigned i = 0; i < s_nWords; i++)
	{
		if (p->pCount[i] == 0)
		{
			continue;
		}
		if (nOnLine == 0)
		{
			nLen = snprintf (Line, sizeof Line, "PH %x:%x",
					 (unsigned) (uintptr) &_start + i * 4, p->pCount[i]);
		}
		else
		{
			nLen += snprintf (Line + nLen, sizeof Line - nLen, " %x:%x", i - nLast,
					  p->pCount[i]);
		}
		nLast = i;
		if (++nOnLine == 12)
		{
			RawPrint (Line);
			RawPrint ("\n");
			nOnLine = 0;
			if (pAlive != 0)
			{
				(*pAlive) ();
			}
		}
	}
	if (nOnLine != 0)
	{
		RawPrint (Line);
		RawPrint ("\n");
	}
}

// écriture directe dans l'UART : rien n'est perdu si le tampon du pilote est plein
void Profiler_Poll (void (*pAlive) (void))
{
	if (s_nMask == 0)
	{
		return;
	}
	bool bLate = CTimer::GetClockTicks () - s_nStartTicks > (s_nSeconds + 2) * 1000000;
	for (unsigned i = 0; i < CORES; i++)
	{
		if (!(s_nMask & PROFILER_CORE (i)) || s_Core[i].nState == StateDone)
		{
			continue;
		}
		// ce cœur n'a jamais appelé Profiler_BeginWork
		unsigned nArmed = StateArmed;
		if (!bLate || !__atomic_compare_exchange_n (&s_Core[i].nState, &nArmed,
							    (unsigned) StateIdle, false,
							    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		{
			return;
		}
		s_nMask &= ~PROFILER_CORE (i);
		CLogger::Get ()->Write (From, LogWarning, "cœur %u : aucun travail annoncé"
					" (Profiler_BeginWork)", i);
	}

	DataMemBarrier ();
	FIQData.pHandler = 0;			// minuteurs arrêtés par leurs cœurs
	s_bDumping = true;
	CTimer::SimpleMsDelay (300);		// fin du journal déjà en file

	RawPrint ("\nPROFIL debut\n");
	for (unsigned i = 0; i < CORES; i++)
	{
		if (s_nMask & PROFILER_CORE (i))
		{
			DumpCore (i, pAlive);
			s_Core[i].nState = StateIdle;
		}
	}
	RawPrint ("PROFIL fin\n");
	s_nMask = 0;
	s_bDumping = false;
}
