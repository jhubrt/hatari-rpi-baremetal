//
// watchdog.cpp : surveillance des cœurs 0 et 1 par le cœur 3 (diagnostic des blocages)
//
// Les cœurs 0 et 1 laissent des traces (HOST_BEAT / HOST_BEAT0 : compteur + lieu). Si le
// compteur de l'un d'eux reste figé 3 s, le cœur 3 écrit les traces directement dans les
// registres de l'UART (PL011, ttyS1), sans pilote ni verrou : utilisable même quand le
// cœur 0 (journal, pilotes) est bloqué. Un rapport par blocage.
//
#include "hostglue.h"
#include "profiler.h"
#include "rawuart.h"
#include <circle/timer.h>
#include <stdio.h>

volatile unsigned g_nCore0Beat;
const char *volatile g_pCore0Where = "démarrage";

// appelé en boucle par le cœur 3 (SoundCore_Run) ; un contrôle toutes les 100 ms
void Watchdog_Poll (void)
{
	static unsigned nLast[2], nSince[2], nLastCheck;
	static bool bReported[2], bStarted;
	char Line[256];

	unsigned nNow = CTimer::GetClockTicks ();
	if (!bStarted)
	{
		bStarted = true;
		nSince[0] = nSince[1] = nLastCheck = nNow;
	}
	if (nNow - nLastCheck < 100000)
	{
		return;
	}
	nLastCheck = nNow;

	Profiler_BeginWork ();
	{
		unsigned nBeat[2] = { g_nCore0Beat, g_nCore1Beat };
		for (unsigned i = 0; i < 2; i++)
		{
			if (nBeat[i] != nLast[i])
			{
				if (bReported[i])
				{
					snprintf (Line, sizeof Line, "\n[cœur 3] cœur %u reparti\n", i);
					RawPrint (Line);
				}
				nLast[i] = nBeat[i];
				nSince[i] = nNow;
				bReported[i] = false;
			}
			else if (!bReported[i] && nNow - nSince[i] > 3000000)
			{
				bReported[i] = true;
				snprintf (Line, sizeof Line, "\n[cœur 3] cœur %u figé depuis 3 s ; cœur 0 : « %s »"
					  " (%u), cœur 1 : « %s » (%u)\n", i, g_pCore0Where, g_nCore0Beat,
					  g_pCore1Where, g_nCore1Beat);
				RawPrint (Line);
				FatProxy_FormatState (Line, sizeof Line);
				RawPrint ("[cœur 3] ");
				RawPrint (Line);
				RawPrint ("\n");
			}
		}
	}
	Profiler_EndWork ();
}
