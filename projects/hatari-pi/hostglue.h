/*
 * hostglue.h : liens entre Hatari (C), le faux SDL (C) et Circle (C++)
 */
#ifndef HATARI_PI_HOSTGLUE_H
#define HATARI_PI_HOSTGLUE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* hostglue.cpp : temps de l'hôte (CTimer) */
uint32_t HostTime_TicksMs (void);
uint64_t HostTime_us (void);
void     HostTime_DelayMs (uint32_t nMs);

/* hostglue.cpp : framebuffer de l'écran pour une image ST de nWidth x nHeight pixels
 * (32 bits, 0x00RRGGBB comme SDL_PIXELFORMAT_RGB888) ; renvoie l'adresse du premier pixel
 * de l'image, le pas des lignes en octets et la largeur des bandes de part et d'autre
 * de l'image (pixels), ou NULL en cas d'échec */
void *HostVideo_SetMode (int nWidth, int nHeight, int *pPitch, int *pBand);
/* framebuffer entier (dernier HostVideo_SetMode) : début, pas réel, largeur, hauteur */
void HostVideo_FrameBuffer (unsigned char **ppBase, int *pPitch, int *pW, int *pH);
/* nombre d'images l'une sous l'autre dans le framebuffer (1 ou 3) ; affichage de l'image n au
 * prochain balayage de l'écran (0 : refusé). HostTags_EnableLock : avant de lancer les cœurs */
int HostVideo_Buffers (void);
int HostVideo_Show (int n);
void HostTags_EnableLock (void);

/* panneau de la barre d'état (panel.c) : fréquence ARM mesurée et température, relues
 * par le cœur 0 toutes les secondes ; vitesse de l'émulation en % d'un vrai ST */
extern volatile unsigned g_nHostMHz, g_nHostTempC, g_nEmuSpeedPct;

/* sdl_fake.c : fréquence de l'audio ouvert par Hatari (0 si fermé) et appel du rappel
 * audio de Hatari pour nSamples échantillons stéréo (à la place de la carte son) */
int  SdlFake_AudioFreq (void);
void SdlFake_AudioPump (int nSamples);

/* sdl_fake.c : lignes impaires de l'image couleur, 1 = copie de la ligne paire (RGB, VGA),
 * 0 = moitié d'intensité (TV) ; cœur 1, réaffiche tout si le mode change */
void SdlFake_SetLineMode (int bDoubled);

/* hostaudio.cpp : son sur la prise casque (PWM). Push : cœur 3 (1 sans SOUND_SPLIT), échantillons stéréo 16 bits
 * entrelacés ; Poll : cœur 0 (crée le pilote à la fréquence de Hatari) ; Stats : journal */
void HostAudio_Push (const short *pStereo, unsigned nFrames);
void HostAudio_Poll (void);
void HostAudio_Stats (unsigned *pLevel, unsigned *pUnderruns, unsigned *pDropped,
		      unsigned *pRepeated, unsigned *pOverflows);

/* hostinput.cpp : clavier et souris USB, du cœur 0 vers le cœur 1 */
typedef struct THostInput
{
	uint8_t nType;		/* HOST_INPUT_* */
	uint8_t nCode;		/* touche : code USB HID (= SDL_Scancode) */
	uint8_t nButtons;	/* souris : bit 0 gauche, 1 droit, 2 milieu */
	int8_t nWheel;		/* souris : molette */
	int16_t nDX, nDY;	/* souris : déplacement */
} THostInput;

enum
{
	HOST_INPUT_KEYDOWN = 1,
	HOST_INPUT_KEYUP,
	HOST_INPUT_MOUSE,
	HOST_INPUT_TEXT		/* caractère tapé (nCode, ASCII), après son KEYDOWN */
};

int HostInput_Pop (THostInput *pInput);		/* cœur 1 ; 0 si la file est vide */
void HostInput_UpdateDevices (void);		/* cœur 0, après UpdatePlugAndPlay */
unsigned HostInput_LostCount (void);
void HostInput_Flush (void);			/* cœur 0, régulièrement */

/* surveillance du cœur 1 (diagnostic des blocages) : HOST_BEAT ("lieu") dans les boucles
 * du cœur 1 ; le cœur 0 signale un cœur 1 sans battement depuis 3 s (HostCore0_Poll) */
extern volatile unsigned g_nCore1Beat;
extern const char *volatile g_pCore1Where;
#ifdef DEV_TOOLS
#define HOST_BEAT(where)	do { g_pCore1Where = (where); g_nCore1Beat++; } while (0)
#else
#define HOST_BEAT(where)	do { } while (0)
#endif
void FatProxy_LogState (void);
void FatProxy_LogCache (void);			/* cœur 0 */
void FatProxy_PollHardDisk (void);		/* cœur 0, régulièrement : écriture différée */
int FatProxy_FlushHardDiskNow (void);		/* cœur 0 ; 1 : tout est écrit */
int FatProxy_FlushHardDisk (void);		/* cœur 1 ; idem */
int FatProxy_HardDiskSeconds (void);		/* secondes avant leur écriture, 0 : en cours */
int FatProxy_HardDiskDirty (void);		/* 1 : modifications pas encore sur le support */
int FatProxy_PathWritable (const char *pPath);
/* cœur 1, renvoient 0 ou un errno ; dates au format FAT : date << 16 | heure */
int FatProxy_RemoveDir (const char *pPath);
int FatProxy_SetReadOnly (const char *pPath, int bReadOnly);
int FatProxy_SetDate (const char *pPath, unsigned nDate);
int FatProxy_FreeSpace (const char *pPath, unsigned *pTotalKB, unsigned *pFreeKB);
unsigned FatProxy_LastDate (void);		/* du dernier stat, 0 : aucune */
void FatProxy_FormatState (char *pBuffer, unsigned nSize);
int FatProxy_MakeCaptureDir (void);	/* /usb/CAPTURE (captures) ; 0 ou errno */
int FatProxy_IsHardDiskPath (const char *pPath);	/* 1 : chemin sur /hd */
int FatProxy_HardDiskPresent (void);			/* 1 : support du disque dur monté */
int FatProxy_PathVolume (const char *pPath);		/* 0 : carte SD, 1 + support USB, -1 : absent */
void FatProxy_SetHardDiskActive (int bActive);		/* cœur 1 : émulation du disque dur dans /hd */
/* règle des volumes (benchinfo.c) : le disque dur n'est jamais sur le volume de Hatari ni sur
 * celui d'une disquette ou des captures */
int HardDiskRule_Refused (const char *pPath, const char *pWhat);	/* 1 : refusé, alerte */
void HardDiskRule_ShowPending (void);			/* cœur 1, à chaque image */
void BenchInfo_SetMegaSteCtrl (int nValue);		/* cœur 1 : écrit $ff8e21 (Mega STE) */

/* idem pour le cœur 0, surveillé par le cœur 3 (watchdog.cpp) */
extern volatile unsigned g_nCore0Beat;
extern const char *volatile g_pCore0Where;
#ifdef DEV_TOOLS
#define HOST_BEAT0(where)	do { g_pCore0Where = (where); g_nCore0Beat++; } while (0)
void Watchdog_Poll (void);
#else
#define HOST_BEAT0(where)	do { } while (0)
static inline void Watchdog_Poll (void) {}
#endif

/* soundcore.cpp : son de Hatari sur le cœur 3 (patch 0009, SOUND_SPLIT) et surveillant. Run :
 * boucle du cœur 3 ; Stats : µs de calcul (somme, maximum d'un passage) et d'attente du
 * cœur 1, remises à zéro */
void SoundCore_Run (void);
void SoundCore_Stats (unsigned *pRenderSum, unsigned *pRenderMax, unsigned *pWaitSum);

/* floppysave.c : images de disquettes modifiées (patch 0010), enregistrées à l'ouverture de
 * l'interface (F12), à l'éjection ou à la demande. Unsaved : bit 0 = A, bit 1 = B, sur
 * n'importe quel cœur ; All : cœur 1, renvoie les lecteurs encore à enregistrer.
 * Demande du cœur 0 (commande « reboot ») : g_bFloppySaveRequest, remis à 0 par le cœur 1 à la
 * fin de l'image en cours */
int FloppySave_Unsaved (void);
int FloppySave_All (int bInteractive);
extern volatile int g_bFloppySaveRequest;

/* videocore.cpp : conversion de l'image ST sur le cœur 2 (patch 0005). Wait : fin de la
 * conversion en cours (sans effet sur le cœur 2) ; Run : boucle du cœur 2 ; Stats : µs,
 * remises à zéro */
void VideoCore_Wait (void);
int VideoCore_IsCurrent (void);		/* vrai sur le cœur 2 */
void Panel_Capture (void);		/* panel.c : état des voyants pour le cœur 2 */
void Screen_DrawSplitStart (void);
void VideoCore_Run (void);
void VideoCore_Stats (unsigned *pConvAvg, unsigned *pConvMax, unsigned *pCount,
		      unsigned *pWaitSum, unsigned *pWaitMax);

#ifdef __cplusplus
}

/* hostglue.cpp : lit les options, lance Hatari, envoie les mesures sur le journal
 * (cœur 1) */
int HostBench_Run (void);

/* hostglue.cpp : travail du cœur 0 pendant l'émulation, à appeler régulièrement
 * (commandes du port série) */
void HostCore0_Poll (void);

/* fatproxy.cpp : accès aux fichiers du cœur 1 exécutés par le cœur 0 ; à appeler en boucle
 * sur le cœur 0 (sert les requêtes pendant nMaxMs) ; clé USB montée / démontée après chaque
 * changement du plug-and-play USB */
void FatProxy_Serve (unsigned nMaxMs);
void FatProxy_UpdateDevices (void);
unsigned FatProxy_RequestCount (void);
#endif

#endif
