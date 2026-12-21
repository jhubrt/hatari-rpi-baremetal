//
// pimain.cpp : point d'entrée du noyau (main.c est celui de Hatari) (modèle des exemples de Circle)
//
#include "kernel.h"
#include <circle/startup.h>

int main (void)
{
	// on ne revient pas d'ici : certains destructeurs de CKernel ne sont pas implémentés
	CKernel Kernel;
	if (!Kernel.Initialize ())
	{
		halt ();
		return EXIT_HALT;
	}

	TShutdownMode ShutdownMode = Kernel.Run ();

	switch (ShutdownMode)
	{
	case ShutdownReboot:
		reboot ();
		return EXIT_REBOOT;

	case ShutdownHalt:
	default:
		halt ();
		return EXIT_HALT;
	}
}
