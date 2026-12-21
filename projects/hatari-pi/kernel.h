//
// kernel.h : noyau de hatari-pi (écran par le framebuffer, sans son ni clavier)
//
#ifndef _kernel_h
#define _kernel_h

#include <circle/actled.h>
#include <circle/koptions.h>
#include <circle/devicenameservice.h>
#include <circle/serial.h>
#include <circle/exceptionhandler.h>
#include <circle/interrupt.h>
#include <circle/timer.h>
#include <circle/logger.h>
#include <circle/cputhrottle.h>
#include <circle/input/console.h>
#include <circle/multicore.h>
#include <circle/usb/usbhcidevice.h>
#include <circle/memory.h>
#include <SDCard/emmc.h>
#include <fatfs/ff.h>
#include <circle/types.h>

enum TShutdownMode
{
	ShutdownNone,
	ShutdownHalt,
	ShutdownReboot
};

// Hatari sur le cœur 1 : ni interruptions (sauf celles du profileur) ni pilotes de Circle
// sur ce cœur, ils restent sur le cœur 0 ; cœur 2 : conversion vidéo ; cœur 3 : surveillant
class CEmulatorCores : public CMultiCoreSupport
{
public:
	CEmulatorCores (CMemorySystem *pMemorySystem);

	void Run (unsigned nCore) override;

	boolean IsDone (void) const	{ return m_bDone; }
	int GetResult (void) const	{ return m_nResult; }

private:
	volatile boolean m_bDone;
	volatile int m_nResult;
};

class CKernel
{
public:
	CKernel (void);
	~CKernel (void);

	boolean Initialize (void);

	TShutdownMode Run (void);

private:
	// ordre de construction : m_Interrupt avant m_Serial (mode interruption)
	CActLED			m_ActLED;
	CKernelOptions		m_Options;
	CDeviceNameService	m_DeviceNameService;
	CExceptionHandler	m_ExceptionHandler;
	CInterruptSystem	m_Interrupt;
	CSerialDevice		m_Serial;
	CTimer			m_Timer;
	CLogger			m_Logger;
	CCPUThrottle		m_CPUThrottle;
	CEMMCDevice		m_EMMC;
	FATFS			m_FileSystem;
	CUSBHCIDevice		m_USBHCI;	// clavier et souris (plug-and-play)
	CConsole		m_Console;	// stdin/stdout/stderr de la libc : port série
	CEmulatorCores		m_Cores;	// initialisé en dernier
};

#endif
