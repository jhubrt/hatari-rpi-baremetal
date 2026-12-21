/*
 * diskcache.h : cache de secteurs en lecture et en écriture d'un volume FatFs (disque dur
 * GEMDOS, /hd), voir diskcache.c
 *
 * Ne dépend ni de Hatari ni de Circle (testé sur PC avec le vrai FatFs). À n'appeler que
 * depuis le cœur qui exécute FatFs (cœur 0), hors d'une fonction de FatFs.
 */
#ifndef DISKCACHE_H
#define DISKCACHE_H

#include <fatfs/ff.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DISKCACHE_LINE_SECTORS	256		/* 128 Ko par ligne */
#define DISKCACHE_IDLE_MS	20000		/* vidage 20 s après la dernière écriture (choix de
						 * l'utilisateur : pas de limite si ça n'arrête pas) */

typedef struct
{
	unsigned nHits, nMisses;		/* accès à une ligne présente, absente */
	unsigned nReads, nWrites;		/* commandes envoyées au support */
	unsigned nSectorsIn, nSectorsWritten;	/* secteurs écrits par FatFs, par le cache */
	unsigned nCommits, nForced, nErrors;	/* vidages complets, dont cache plein ; erreurs */
} TDiskCacheStats;

extern TDiskCacheStats g_DiskCacheStats;

/* pFS : volume monté ; 1 si le cache est actif (0 : mémoire insuffisante, accès directs) */
int DiskCache_Enable (FATFS *pFS, unsigned nLines);

/* arrête le cache sans rien écrire (support retiré) ; nombre de secteurs perdus */
unsigned DiskCache_Disable (void);

/* à appeler souvent : vide le cache quand il est temps, une ligne au plus à la fois, puis les
 * dossiers et la FAT d'un coup ; 1 : a écrit, 0 : rien à faire, -1 : erreur (nouvel essai
 * après DISKCACHE_IDLE_MS) */
int DiskCache_Poll (unsigned nNowMs);

int DiskCache_Flush (void);			/* vide tout maintenant ; 1 si tout est écrit */
unsigned DiskCache_DirtySectors (void);
int DiskCache_IsDirty (void);			/* 1 : des modifications ne sont pas sur le support */

/* secondes avant l'écriture sur le support, au dernier DiskCache_Poll ; 0 : en cours, ou rien à
 * écrire. Lisible depuis un autre cœur */
int DiskCache_SecondsLeft (void);

/* un fichier du volume vient d'être modifié : f_write peut n'avoir rempli que le tampon du
 * fichier (FIL), sans appeler disk_write ; sans ce signal rien ne serait vidé avant f_close */
void DiskCache_Touch (void);

/* fourni par l'hôte : f_sync de tous les fichiers ouverts en écriture sur le volume */
void DiskCache_SyncFiles (void);

/* fourni par l'hôte : appelé avant chaque écriture sur le support */
void DiskCache_Progress (void);

#ifdef __cplusplus
}
#endif

#endif
