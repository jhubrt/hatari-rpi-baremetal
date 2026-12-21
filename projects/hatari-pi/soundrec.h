/*
 * soundrec.h : les dernières minutes de son, gardées en mémoire (capture.c les enregistre)
 *
 * Choix de l'utilisateur (2026-12-19) : tampon tournant de 20 minutes en 16 bits stéréo, rien
 * n'est écrit pendant l'émulation. Ne dépend ni de Hatari ni de Circle (testé sur PC).
 */
#ifndef SOUNDREC_H
#define SOUNDREC_H

#ifdef __cplusplus
extern "C" {
#endif

#define SOUNDREC_MAX_MINUTES	20
#define SOUNDREC_MAX_RATE	50066

int SoundRec_Init (unsigned nMaxFrames);	/* 0 : mémoire insuffisante, pas de capture */

/* cœur qui calcule le son ; un changement de fréquence vide le tampon */
void SoundRec_Push (const short *pStereo, unsigned nFrames, unsigned nRate);

/* Les suivantes : producteur à l'arrêt (Sound_SplitSync) */
void SoundRec_Clear (void);

/* Écrit tout le tampon dans un fichier WAV 16 bits, mono si les deux voies sont identiques.
 * pProgress (facultatif) reçoit un pourcentage. 1 : réussi ;
 * 0 : échec, fichier incomplet effacé */
int SoundRec_Write (const char *pPath, void (*pProgress) (unsigned nPercent));

/* taille du fichier en Ko, au plus ; 0 : tampon vide */
unsigned SoundRec_SizeKB (void);

#ifdef __cplusplus
}
#endif

#endif
