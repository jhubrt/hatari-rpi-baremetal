//
// kernel.cpp : noyau de hatari-pi (écran par le framebuffer, sans son ni clavier)
//
// Initialise Circle, monte la carte (SD:), branche stdin/stdout/stderr de la libc sur le
// port série, puis lance Hatari (hatari_main, voir hostglue.cpp) sur le cœur 1 ; le cœur 0
// garde les interruptions, les pilotes et les commandes du port série.
// Pas de CScreenDevice : l'écran appartient à Hatari (HostVideo_SetMode) ; le journal va
// sur le port série (logdev=ttyS1 dans cmdline.txt, sinon ttyS1 quand même).
//
#include "kernel.h"
#include "hostglue.h"
#include <circle_glue.h>

static const char FromKernel[] = "kernel";

CKernel::CKernel (void)
:	m_Serial (&m_Interrupt, FALSE),	// par interruption : écriture tamponnée (2 Ko)
	m_Timer (&m_Interrupt),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
	m_CPUThrottle (CPUSpeedMaximum),
	m_EMMC (&m_Interrupt, &m_Timer, &m_ActLED),
	m_USBHCI (&m_Interrupt, &m_Timer, TRUE),
	m_Console (&m_Serial, &m_Serial),
	m_Cores (CMemorySystem::Get ())
{
	m_ActLED.Blink (5);	// signe de vie
}

CKernel::~CKernel (void)
{
}

boolean CKernel::Initialize (void)
{
	boolean bOK = TRUE;

	if (bOK)
	{
		bOK = m_Interrupt.Initialize ();
	}

	if (bOK)
	{
		bOK = m_Serial.Initialize (115200);
	}

	if (bOK)
	{
		CDevice *pTarget = m_DeviceNameService.GetDevice (m_Options.GetLogDevice (), FALSE);
		if (pTarget == 0)
		{
			pTarget = &m_Serial;
		}

		bOK = m_Logger.Initialize (pTarget);
	}

	if (bOK)
	{
		bOK = m_Timer.Initialize ();
	}

	if (bOK)
	{
		bOK = m_EMMC.Initialize ();
	}

	if (bOK)
	{
		if (f_mount (&m_FileSystem, "SD:", 1) != FR_OK)
		{
			m_Logger.Write (FromKernel, LogError, "carte SD: non montée");
			bOK = FALSE;
		}
	}

	if (bOK)
	{
		bOK = m_Console.Initialize ();
	}

	if (bOK)
	{
		bOK = m_USBHCI.Initialize ();
	}

	if (bOK)
	{
		CGlueStdioInit (m_Console);
	}

	return bOK;		// m_Cores est démarré dans Run (après le reste de l'initialisation)
}

TShutdownMode CKernel::Run (void)
{
	m_Logger.Write (FromKernel, LogNotice, "hatari-pi (compilé le " __DATE__ " " __TIME__ ")");

	HostTags_EnableLock ();		// demandes au firmware depuis plusieurs cœurs

	if (!m_Cores.Initialize ())	// lance CEmulatorCores::Run sur les cœurs 1 à 3
	{
		m_Logger.Write (FromKernel, LogError, "cœurs 1 à 3 non démarrés");
		return ShutdownHalt;
	}

	while (!m_Cores.IsDone ())
	{
		HOST_BEAT0 ("UpdatePlugAndPlay");
		if (m_USBHCI.UpdatePlugAndPlay ())
		{
			HOST_BEAT0 ("UpdateDevices");
			HostInput_UpdateDevices ();
			FatProxy_UpdateDevices ();
		}
		HOST_BEAT0 ("HostCore0_Poll");
		HostCore0_Poll ();
		FatProxy_Serve (10);	// accès aux fichiers demandés par le cœur 1
		FatProxy_PollHardDisk ();
	}
	FatProxy_FlushHardDiskNow ();

	int nResult = m_Cores.GetResult ();
	m_Logger.Write (FromKernel, LogNotice, "fin (code %d), redémarrage dans 2 s", nResult);
	m_Timer.MsDelay (2000);		// laisse partir le journal sur le port série

	return ShutdownReboot;
}

CEmulatorCores::CEmulatorCores (CMemorySystem *pMemorySystem)
:	CMultiCoreSupport (pMemorySystem),
	m_bDone (FALSE),
	m_nResult (0)
{
}

void CEmulatorCores::Run (unsigned nCore)
{
	if (nCore == 2)
	{
		VideoCore_Run ();		// conversion vidéo, ne revient pas
	}
	if (nCore == 3)
	{
		SoundCore_Run ();		// son et surveillant, ne revient pas
	}
	if (nCore == 1)
	{
		m_nResult = HostBench_Run ();
		m_bDone = TRUE;
	}
}
