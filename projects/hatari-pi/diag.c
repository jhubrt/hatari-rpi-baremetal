/*
 * diag.c : traces de la machine émulée, pour chercher pourquoi un programme s'arrête
 * (make DIAG=1 ; rien n'est compilé sinon). L'émulation n'est pas modifiée.
 *
 * Cœur 1 : chaque exception du 68000 est notée (Diag_Exception, crochet DIAG_TRACE dans
 * ExceptionX de newcpu.c). À chaque image, Diag_Frame regarde les registres du YM2149 : après
 * une musique, 10 images sans changement → copie des dernières exceptions et de l'état ; si le
 * silence dure 150 images, la copie est envoyée sur le port série par le cœur 0.
 * Cœur 0 : Diag_NextLine rend la ligne suivante à envoyer ; commandes « st » (état actuel) et
 * « mem adresse longueur » (hexadécimal, mémoire du ST).
 */
#include "main.h"
#include "configuration.h"
#include "sysdeps.h"
#include "newcpu.h"
#include "hatari-glue.h"
#include "m68000.h"
#include "cycles.h"
#include "cycInt.h"
#include "mfp.h"
#include "psg.h"
#include "stMemory.h"
#include "video.h"
#include "diag.h"
#include "floppy.h"
#include "dialog.h"
#include <stdio.h>
#include <string.h>

typedef struct
{
	uint32_t cycles, oldpc, newpc, usp;	/* usp : pile active */
	uint16_t sr;
	uint16_t w;				/* mot en $1613c (code chiffré de 0913) */
	uint8_t nr, ipra, iprb, isra, isrb, pend;
} TEntry;

#define RING	8192
#define SNAP	2048

static TEntry s_Ring[RING], s_Snap[SNAP];
static uint32_t s_nRing;
static unsigned s_nFrame;

typedef struct
{
	unsigned frame;
	uint64_t clock, when[MAX_INTERRUPTS];
	uint8_t active[MAX_INTERRUPTS];
	uint32_t r[16], pc, spc, flag;
	uint16_t sr;
	int intmask, pend, stopped, hbl;
	MFP_STRUCT mfp;
	uint8_t psg[16];
	unsigned entries;
} TState;

static TState s_State, s_Live;
static const TState *s_pOut;			/* état en cours d'envoi */
static volatile int s_nReady;			/* 1 : s_Snap, 2 : s_Live */
static volatile int s_bLive;			/* demande du cœur 0 */
static int s_nLine;
static uint32_t s_nMem, s_nMemEnd;

static void Capture (TState *s)
{
	s->frame = s_nFrame;
	s->clock = CyclesGlobalClockCounter;
	for (int i = 1; i < MAX_INTERRUPTS; i++)
	{
		s->active[i] = CycInt_InterruptActive ((interrupt_id) i);
		s->when[i] = CycInt_GetInterruptCycles ((interrupt_id) i);
	}
	memcpy (s->r, regs.regs, sizeof s->r);
	s->pc = M68000_GetPC ();
	s->sr = M68000_GetSR ();
	s->spc = regs.spcflags;
	s->intmask = regs.intmask;
	s->stopped = regs.stopped;
	s->pend = pendingInterrupts;
	s->hbl = nHBL;
	s->mfp = *pMFP_Main;
	memcpy (s->psg, PSGRegisters, 16);
	s->entries = 0;
}

void Diag_Exception (int nr, uint32_t oldpc, uint32_t newpc, uint16_t sr)
{
	TEntry *e = &s_Ring[s_nRing++ % RING];
	e->cycles = (uint32_t) CyclesGlobalClockCounter;
	e->oldpc = oldpc;
	e->newpc = newpc;
	e->usp = regs.regs[15];
	e->sr = sr;
	e->nr = (uint8_t) nr;
	e->ipra = pMFP_Main->IPRA; e->iprb = pMFP_Main->IPRB;
	e->isra = pMFP_Main->ISRA; e->isrb = pMFP_Main->ISRB;
	e->pend = (uint8_t) pendingInterrupts;
	e->w = STMemory_ReadWord (0x1613c);

	/* première erreur de bus ou d'adresse : relevé immédiat */
	static int bErr;
	/* 0913 : boucle principale ($15ed8-$15ee6) avec un masque >= 4 : la VBL n'est plus prise */
	if (   (((nr == 2 || nr == 3) && s_nRing > 64)
		|| (nr >= 0x19 && oldpc - 0x15ed8u < 0x10 && (sr & 0x700) >= 0x400))
	    && !bErr && s_nReady == 0)
	{
		bErr = 1;
		Capture (&s_State);
		unsigned n = s_nRing < SNAP ? s_nRing : SNAP;
		for (unsigned i = 0; i < n; i++)
			s_Snap[i] = s_Ring[(s_nRing - n + i) % RING];
		s_State.entries = n;
		s_pOut = &s_State;
		s_nLine = 0;
		__atomic_store_n (&s_nReady, 1, __ATOMIC_RELEASE);
	}
}

void Diag_Frame (void)
{
	static uint8_t old[14];
	static unsigned quiet, music;

	s_nFrame++;
	{
		/* marque d'image : nr 0xfe, PC et SR du 68000 */
		TEntry *e = &s_Ring[s_nRing++ % RING];
		memset (e, 0, sizeof *e);
		e->cycles = (uint32_t) CyclesGlobalClockCounter;
		e->oldpc = M68000_GetPC ();
		e->newpc = s_nFrame;
		e->sr = M68000_GetSR ();
		e->usp = regs.regs[15];
		e->nr = 0xfe;
		e->pend = (uint8_t) pendingInterrupts;
	}
	if (memcmp (old, PSGRegisters, 14) != 0)
	{
		memcpy (old, PSGRegisters, 14);
		music++;
		quiet = 0;
	}
	else
		quiet++;

	{
		/* 0913 : boucle principale avec un masque >= 4 pendant 3 images */
		static unsigned stuck;
		uint32_t pc = M68000_GetPC ();
		if (pc - 0x15ed8u < 0x10 && (M68000_GetSR () & 0x700) >= 0x400)
			stuck++;
		else
			stuck = 0;
		if (stuck == 3 && s_nReady == 0)
		{
			Capture (&s_State);
			unsigned n = s_nRing < SNAP ? s_nRing : SNAP;
			for (unsigned i = 0; i < n; i++)
				s_Snap[i] = s_Ring[(s_nRing - n + i) % RING];
			s_State.entries = n;
			s_pOut = &s_State;
			s_nLine = 0;
			__atomic_store_n (&s_nReady, 1, __ATOMIC_RELEASE);
		}
	}
	if (music > 500 && s_nReady == 0)
	{
		if (quiet == 10)
		{
			Capture (&s_State);
			unsigned n = s_nRing < SNAP ? s_nRing : SNAP;
			for (unsigned i = 0; i < n; i++)
				s_Snap[i] = s_Ring[(s_nRing - n + i) % RING];
			s_State.entries = n;
		}
		else if (quiet == 150)
		{
			music = 0;
			s_pOut = &s_State;
			s_nLine = 0;
			__atomic_store_n (&s_nReady, 1, __ATOMIC_RELEASE);
		}
	}
	if (s_bLive && s_nReady == 0)
	{
		s_bLive = 0;
		Capture (&s_Live);
		s_pOut = &s_Live;
		s_nLine = 0;
		__atomic_store_n (&s_nReady, 2, __ATOMIC_RELEASE);
	}
}

/* changement du masque par une instruction (MakeFromSR) : nr 0xff, oldpc = PC de
 * l'instruction, newpc = son code (regs.ir), sr = ancien masque << 8 | nouveau */
void Diag_MaskChange (int oldmask, int newmask)
{
	TEntry *e = &s_Ring[s_nRing++ % RING];
	e->cycles = (uint32_t) CyclesGlobalClockCounter;
	e->oldpc = regs.instruction_pc;
	e->newpc = regs.ir;
	e->usp = regs.regs[15];
	e->sr = (uint16_t) (oldmask << 8 | newmask);
	e->nr = 0xff;
	e->ipra = pMFP_Main->IPRA; e->iprb = pMFP_Main->IPRB;
	e->isra = pMFP_Main->ISRA; e->isrb = pMFP_Main->ISRB;
	e->pend = (uint8_t) pendingInterrupts;
	e->w = STMemory_ReadWord (0x1613c);
}

/* double erreur de bus : relevé avant le dialogue de Hatari */
void __real_Dialog_HaltDlg (void);
void __wrap_Dialog_HaltDlg (void);

void __wrap_Dialog_HaltDlg (void)
{
	if (s_nReady == 0)
	{
		Capture (&s_State);
		unsigned n = s_nRing < SNAP ? s_nRing : SNAP;
		for (unsigned i = 0; i < n; i++)
			s_Snap[i] = s_Ring[(s_nRing - n + i) % RING];
		s_State.entries = n;
		s_pOut = &s_State;
		s_nLine = 0;
		__atomic_store_n (&s_nReady, 1, __ATOMIC_RELEASE);
	}
	__real_Dialog_HaltDlg ();
}

static uint32_t Crc (const uint8_t *p, unsigned n)
{
	uint32_t c = ~0u;
	while (n--)
	{
		c ^= *p++;
		for (int k = 0; k < 8; k++)
			c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
	}
	return ~c;
}

static unsigned s_nDisk = ~0u;		/* prochain secteur du lecteur A à contrôler */

/* --- cœur 0 -------------------------------------------------------------------------------- */

int Diag_Command (const char *line)
{
	unsigned a, n;
	if (strcmp (line, "st") == 0)
	{
		s_bLive = 1;
		return 1;
	}
	if (strcmp (line, "disk") == 0)
	{
		s_nDisk = 0;			/* CRC-32 de chaque secteur de l'image en mémoire */
		return 1;
	}
	if (sscanf (line, "mem %x %x", &a, &n) == 2)
	{
		s_nMem = a & ~15u;
		s_nMemEnd = a + n > 0x400000 ? 0x400000 : a + n;
		return 1;
	}
	return 0;
}

int Diag_NextLine (char *b, unsigned size)
{
	static const char *const N[] = { "", "VBL", "HBL", "ENDLINE", "TA", "TB", "TC", "TD" };

	if (__atomic_load_n (&s_nReady, __ATOMIC_ACQUIRE) != 0)
	{
		const TState *s = s_pOut;
		const MFP_STRUCT *m = &s->mfp;
		int l = s_nLine++;
		if (l == 0)
			snprintf (b, size, "DIAG %s image %u PC %06x SR %04x masque %d spcflags %x en attente %x stop %d hbl %d",
				  s_nReady == 1 ? "ARRET" : "etat", s->frame, (unsigned) s->pc, s->sr, s->intmask,
				  (unsigned) s->spc, s->pend, s->stopped, s->hbl);
		else if (l == 1 || l == 2)
		{
			const uint32_t *r = s->r + (l - 1) * 8;
			snprintf (b, size, "DIAG %c %08x %08x %08x %08x %08x %08x %08x %08x", l == 1 ? 'D' : 'A',
				  (unsigned) r[0], (unsigned) r[1], (unsigned) r[2], (unsigned) r[3],
				  (unsigned) r[4], (unsigned) r[5], (unsigned) r[6], (unsigned) r[7]);
		}
		else if (l == 3)
			snprintf (b, size, "DIAG MFP IER %02x%02x IPR %02x%02x ISR %02x%02x IMR %02x%02x VR %02x CR %02x %02x %02x"
				  " DR %02x %02x %02x %02x cpt %02x %02x %02x %02x", m->IERA, m->IERB, m->IPRA, m->IPRB,
				  m->ISRA, m->ISRB, m->IMRA, m->IMRB, m->VR, m->TACR, m->TBCR, m->TCDCR, m->TADR, m->TBDR,
				  m->TCDR, m->TDDR, m->TA_MAINCOUNTER, m->TB_MAINCOUNTER, m->TC_MAINCOUNTER, m->TD_MAINCOUNTER);
		else if (l == 4)
			snprintf (b, size, "DIAG MFP IRQ %d cpu %d courant %d dt_irq %d dt_min %d saute %d", m->IRQ, m->IRQ_CPU,
				  m->Current_Interrupt, (int) (s->clock - m->IRQ_Time),
				  m->Pending_Time_Min == UINT64_MAX ? -1 : (int) (s->clock - m->Pending_Time_Min),
#ifdef TIMERD_SKIP_UNUSED
				  m->TimerD_Skipping
#else
				  -1
#endif
				  );
		else if (l == 5)
		{
			int k = snprintf (b, size, "DIAG evenements (cycles)");
			for (int i = 1; i < MAX_INTERRUPTS && k < (int) size - 24; i++)
				if (s->active[i])
				{
					int dt = (int) (((int64_t) (s->when[i] - (s->clock << CYCINT_SHIFT))) >> CYCINT_SHIFT);
					if (i < 8)
						k += snprintf (b + k, size - k, " %s%+d", N[i], dt);
					else
						k += snprintf (b + k, size - k, " %d:%+d", i, dt);
				}
		}
		else if (l == 6)
		{
			int k = snprintf (b, size, "DIAG YM");
			for (int i = 0; i < 16; i++)
				k += snprintf (b + k, size - k, " %02x", s->psg[i]);
		}
		else if (l == 7)
			snprintf (b, size, "DIAG config machine %d mem %d Ko cycle exact %d compatible %d timings %d moniteur %d"
				  " son %d patchD %d tos %s A %s", ConfigureParams.System.nMachineType,
				  ConfigureParams.Memory.STRamSize_KB, ConfigureParams.System.bCycleExactCpu,
				  ConfigureParams.System.bCompatibleCpu, ConfigureParams.System.VideoTimingMode,
				  ConfigureParams.Screen.nMonitorType, ConfigureParams.Sound.nPlaybackFreq,
				  ConfigureParams.System.bPatchTimerD, ConfigureParams.Rom.szTosImageFileName,
				  ConfigureParams.DiskImage.szDiskFileName[0]);
		else if ((unsigned) (l - 8) < s->entries)
		{
			const TEntry *e = &s_Snap[l - 8];
			snprintf (b, size, "DIAG x %d n%02x %06x>%06x sr %04x sp %06x ip %02x%02x is %02x%02x p %02x w %04x",
				  (int) (e->cycles - (uint32_t) s->clock), e->nr, (unsigned) e->oldpc, (unsigned) e->newpc,
				  e->sr, (unsigned) e->usp, e->ipra, e->iprb, e->isra, e->isrb, e->pend, e->w);
		}
		else
		{
			snprintf (b, size, "DIAG fin");
			__atomic_store_n (&s_nReady, 0, __ATOMIC_RELEASE);
		}
		return 1;
	}

	if (s_nDisk != ~0u)
	{
		const uint8_t *p = EmulationDrives[0].pBuffer;
		unsigned sectors = p ? EmulationDrives[0].nImageBytes / 512 : 0;
		int k = snprintf (b, size, "DISK %04x/%04x", s_nDisk, sectors);
		for (int i = 0; i < 16 && s_nDisk < sectors; i++, s_nDisk++)
			k += snprintf (b + k, size - k, " %08x", (unsigned) Crc (p + s_nDisk * 512, 512));
		if (s_nDisk >= sectors)
			s_nDisk = ~0u;
		return 1;
	}

	if (s_nMem < s_nMemEnd)
	{
		int k = snprintf (b, size, "MEM %06x ", (unsigned) s_nMem);
		for (int i = 0; i < 32; i++)
			k += snprintf (b + k, size - k, "%02x", STRam[s_nMem + i]);
		s_nMem += 32;
		return 1;
	}
	return 0;
}
