//
// profiler.h : où passe le temps d'un ou plusieurs cœurs (Raspberry Pi 2/3, 32 bits)
//
// Deux mesures en même temps, sur chaque cœur demandé :
//  - relevé de l'adresse du code en cours, ~1000 fois par seconde (pourcentage par fonction) ;
//  - compteurs matériels du Cortex-A53 (instructions, défauts de cache, etc.).
// Rien n'est interrompu ni compté tant qu'aucune mesure n'est demandée.
//
// Dans un projet :
//
//   Makefile	OBJS += profiler.o		(gles.mk et imgui-gles.mk trouvent le fichier ;
//						 sinon VPATH et INCLUDE vers projects/common)
//
//   chaque cœur à mesurer, autour de son travail (une image, un bloc de son...) :
//		attendre le travail ;
//		Profiler_BeginWork ();
//		... travail ...
//		Profiler_EndWork ();
//   L'attente est ainsi exclue. Un cœur qui n'attend jamais appelle les deux à chaque tour.
//
//   cœur 0, dans sa boucle :		Profiler_Poll ();
//   cœur 0, commande « profil » :	Profiler_Command (reste de la ligne, cœurs par défaut);
//
// Sur le PC : tools/profil-mesure.sh journal.log [cœurs] [secondes]
//	       tools/profil.py journal.log kernel8-32.elf
//
// Utilise sur les cœurs mesurés : la FIQ, le minuteur virtuel (CNTV) et les compteurs de la
// PMU. Incompatible avec les options de Circle qui prennent la FIQ (mesure alors refusée).
// Le code exécuté avec les FIQ coupées (verrous FIQ_LEVEL) est relevé juste après.
//
#ifndef _profiler_h
#define _profiler_h

#define PROFILER_CORE(n)	(1u << (n))
#define PROFILER_ALL_CORES	0xFu

// sur le cœur mesuré ; presque gratuits quand aucune mesure n'est en cours
#ifndef PROFILER_DISABLED
void Profiler_BeginWork (void);
void Profiler_EndWork (void);
#endif

#ifndef PROFILER_DISABLED

// cœur 0 : mesure les cœurs de nCoreMask ; false si elle est refusée (raison dans le journal)
bool Profiler_Start (unsigned nCoreMask, unsigned nSeconds);

// cœur 0 : arguments de la commande série : « » (cœurs par défaut, 20 s), « 10 » (10 s),
// « 2 10 » (cœur 2), « 13 10 » (cœurs 1 et 3), « tous 10 »
bool Profiler_Command (const char *pArgs, unsigned nDefaultMask);

// cœur 0, régulièrement : envoie le résultat sur le port série quand il est prêt (bloque
// alors plusieurs secondes, en appelant pAlive de temps en temps)
void Profiler_Poll (void (*pAlive) (void) = 0);

// résultat en cours d'envoi : ne rien écrire d'autre sur le port série
bool Profiler_IsDumping (void);

#else	// PROFILER_DISABLED : profileur non compilé (profiler.o absent), appels sans effet

static inline void Profiler_BeginWork (void) {}
static inline void Profiler_EndWork (void) {}
static inline bool Profiler_Start (unsigned, unsigned) { return false; }
static inline bool Profiler_Command (const char *, unsigned) { return false; }
static inline void Profiler_Poll (void (*) (void) = 0) {}
static inline bool Profiler_IsDumping (void) { return false; }

#endif
#endif
