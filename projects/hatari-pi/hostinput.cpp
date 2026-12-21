//
// hostinput.cpp : clavier et souris USB → file → faux SDL
//
// Cœur 0 : les pilotes USB de Circle appellent les gestionnaires ci-dessous (interruption
// de fin de transfert) ; chaque changement est poussé dans une file sans verrou.
// Cœur 1 : le faux SDL (SDL_PollEvent, sdl_fake.c) vide la file par HostInput_Pop.
// Un seul producteur (gestionnaires USB, tous au même niveau d'interruption sur le cœur 0),
// un seul consommateur (Hatari sur le cœur 1).
//
#include "hostglue.h"
#include <circle/synchronize.h>
#include "../common/spsc.h"
#include <circle/devicenameservice.h>
#include <circle/usb/usbkeyboard.h>
#include <circle/input/mouse.h>
#include <circle/input/keymap.h>
#include <circle/input/keyboardbehaviour.h>
#include <circle/logger.h>
#include <string.h>

static const char From[] = "input";

static CSpscQueue<THostInput, 256> s_Queue;
static unsigned s_nLost;		// événements perdus (file pleine)

static CUSBKeyboardDevice *s_pKeyboard;
static CMouseDevice *s_pMouse;

static void Push (const THostInput &rInput)
{
	if (!s_Queue.Push (rInput))
	{
		s_nLost++;
	}
}

static void PushKey (u8 nType, u8 nCode)
{
	THostInput Input;
	memset (&Input, 0, sizeof Input);
	Input.nType = nType;
	Input.nCode = nCode;
	Push (Input);
}

// --- clavier : rapports bruts (modificateurs + 6 touches), comparés au précédent ----------
// Codes de touche USB HID = SDL_Scancode ; modificateurs : bit n → code 0xE0 + n

static u8 s_ucModifiers;
static u8 s_RawKeys[6];
static CKeyMap *s_pKeyMap;		// créé par HostInput_UpdateDevices (pas en interruption)

// Caractère de la touche pour la saisie de texte de l'interface de Hatari (SDL_TEXTINPUT) :
// disposition de Circle (option keymap= de cmdline.txt, FR sur la carte), Maj et AltGr
// compris. ASCII imprimable seulement (noms de fichiers) ; rien avec Ctrl, Alt ou Windows
// (raccourcis). L'ST ne le reçoit pas : il lit les touches par position (KEYDOWN/KEYUP).
static void PushText (u8 nKey, u8 ucModifiers)
{
	if (s_pKeyMap == 0
	    || (ucModifiers & (KEY_LCTRL_MASK | KEY_RCTRL_MASK | KEY_ALT_MASK | KEY_LWIN_MASK
			       | KEY_RWIN_MASK)))
	{
		return;
	}
	u16 nCode = s_pKeyMap->Translate (nKey, ucModifiers);
	if (nCode == KeySpace)
	{
		nCode = ' ';
	}
	if ((nCode >= 0x21 && nCode <= 0x7E) || nCode == ' ')
	{
		PushKey (HOST_INPUT_TEXT, (u8) nCode);
	}
}

static void KeyStatusHandlerRaw (unsigned char ucModifiers, const unsigned char RawKeys[6])
{
	for (unsigned i = 0; i < 8; i++)
	{
		u8 nMask = 1 << i;
		if ((ucModifiers ^ s_ucModifiers) & nMask)
		{
			PushKey (ucModifiers & nMask ? HOST_INPUT_KEYDOWN : HOST_INPUT_KEYUP, 0xE0 + i);
		}
	}

	for (unsigned i = 0; i < 6; i++)		// relâchées
	{
		u8 nKey = s_RawKeys[i];
		if (nKey > 3 && memchr (RawKeys, nKey, 6) == 0)
		{
			PushKey (HOST_INPUT_KEYUP, nKey);
		}
	}

	for (unsigned i = 0; i < 6; i++)		// enfoncées (codes 1 à 3 : erreurs)
	{
		u8 nKey = RawKeys[i];
		if (nKey > 3 && memchr (s_RawKeys, nKey, 6) == 0)
		{
			PushKey (HOST_INPUT_KEYDOWN, nKey);
			PushText (nKey, ucModifiers);
		}
	}

	s_ucModifiers = ucModifiers;
	memcpy (s_RawKeys, RawKeys, 6);
}

static void ReleaseAllKeys (void)
{
	u8 Empty[6] = {0};
	KeyStatusHandlerRaw (0, Empty);
}

static void KeyboardRemovedHandler (CDevice *pDevice, void *pContext)
{
	s_pKeyboard = 0;
	ReleaseAllKeys ();
	CLogger::Get ()->Write (From, LogNotice, "clavier retiré");
}

// --- souris : un événement par rapport (boutons + déplacement + molette) -----------------

// File presque pleine (le cœur 1 ne la vide pas, par exemple pendant un long accès aux
// fichiers) : les rapports sans changement de bouton sont cumulés ici au lieu d'être mis
// dans la file, pour garder de la place aux changements de boutons et de touches (un
// relâchement perdu laissait le bouton enfoncé : défilement sans fin dans l'interface,
// 2026-12-13). Le cumul part avec le rapport suivant, ou par HostInput_Flush.
#define MOUSE_RESERVE	32

static unsigned s_nMouseButtons;		// derniers boutons mis dans la file
static int s_nAccDX, s_nAccDY, s_nAccWheel;	// déplacement cumulé, pas encore dans la file
static bool s_bAccPending;

static bool PushMouse (unsigned nButtons, int nDX, int nDY, int nWheel)
{
	THostInput Input;
	memset (&Input, 0, sizeof Input);
	Input.nType = HOST_INPUT_MOUSE;
	Input.nButtons = (u8) nButtons;		// bit 0 gauche, 1 droit, 2 milieu (Circle)
	Input.nDX = (s16) (nDX < -32768 ? -32768 : nDX > 32767 ? 32767 : nDX);
	Input.nDY = (s16) (nDY < -32768 ? -32768 : nDY > 32767 ? 32767 : nDY);
	Input.nWheel = (s8) (nWheel < -128 ? -128 : nWheel > 127 ? 127 : nWheel);
	if (!s_Queue.Push (Input))
	{
		s_nLost++;
		return false;
	}
	s_nMouseButtons = nButtons;
	return true;
}

static void MouseStatusHandler (unsigned nButtons, int nDisplacementX, int nDisplacementY,
				int nWheelMove)
{
	s_nAccDX += nDisplacementX;
	s_nAccDY += nDisplacementY;
	s_nAccWheel += nWheelMove;
	s_bAccPending = true;

	if (nButtons == s_nMouseButtons && s_Queue.Free () <= MOUSE_RESERVE)
	{
		return;				// cumulé
	}
	if (PushMouse (nButtons, s_nAccDX, s_nAccDY, s_nAccWheel))
	{
		s_nAccDX = s_nAccDY = s_nAccWheel = 0;
		s_bAccPending = false;
	}
}

// cœur 0, régulièrement : envoie le déplacement cumulé quand la file a de la place
void HostInput_Flush (void)
{
	if (!s_bAccPending || s_Queue.Free () <= MOUSE_RESERVE)
	{
		return;
	}
	EnterCritical (IRQ_LEVEL);		// le gestionnaire de la souris tourne sous interruption
	if (s_bAccPending && PushMouse (s_nMouseButtons, s_nAccDX, s_nAccDY, s_nAccWheel))
	{
		s_nAccDX = s_nAccDY = s_nAccWheel = 0;
		s_bAccPending = false;
	}
	LeaveCritical ();
}

static void MouseRemovedHandler (CDevice *pDevice, void *pContext)
{
	s_pMouse = 0;
	MouseStatusHandler (0, 0, 0, 0);	// boutons relâchés
	CLogger::Get ()->Write (From, LogNotice, "souris retirée");
}

// --- cœur 0 : après chaque changement du plug-and-play USB ---------------------------------

void HostInput_UpdateDevices (void)
{
	if (s_pKeyMap == 0)
	{
		s_pKeyMap = new CKeyMap;	// disposition : option keymap= de cmdline.txt
	}

	CDeviceNameService *pNames = CDeviceNameService::Get ();

	if (s_pKeyboard == 0)
	{
		s_pKeyboard = (CUSBKeyboardDevice *) pNames->GetDevice ("ukbd1", FALSE);
		if (s_pKeyboard != 0)
		{
			s_pKeyboard->RegisterRemovedHandler (KeyboardRemovedHandler);
			s_pKeyboard->RegisterKeyStatusHandlerRaw (KeyStatusHandlerRaw, FALSE);
			CLogger::Get ()->Write (From, LogNotice, "clavier branché");
		}
	}

	if (s_pMouse == 0)
	{
		s_pMouse = (CMouseDevice *) pNames->GetDevice ("mouse1", FALSE);
		if (s_pMouse != 0)
		{
			s_pMouse->RegisterRemovedHandler (MouseRemovedHandler);
			s_pMouse->RegisterStatusHandler (MouseStatusHandler);
			CLogger::Get ()->Write (From, LogNotice, "souris branchée");
		}
	}
}

unsigned HostInput_LostCount (void)
{
	return s_nLost;
}

// --- cœur 1 ----------------------------------------------------------------------------------

int HostInput_Pop (THostInput *pInput)
{
	return s_Queue.Pop (pInput) ? 1 : 0;
}
