/*
 * disksave.h : remplacement sûr d'un fichier par FatFs (images de disquettes, floppysave.c)
 *
 * Ne dépend ni de Hatari ni de Circle (testé sur PC avec le vrai FatFs et des coupures de
 * courant simulées). Aucun enum dans l'interface : Hatari est compilé avec -fno-short-enums,
 * FatFs sans.
 */
#ifndef DISKSAVE_H
#define DISKSAVE_H

#ifdef __cplusplus
extern "C" {
#endif

#define DISKSAVE_OK		0
#define DISKSAVE_MISSING	1	/* fichier absent (clé retirée ou autre clé) */
#define DISKSAVE_CHANGED	2	/* le fichier n'est plus celui qui a été lu */
#define DISKSAVE_READONLY	3	/* attribut lecture seule */
#define DISKSAVE_FULL		4
#define DISKSAVE_IO		5	/* erreur de lecture ou d'écriture */
#define DISKSAVE_VERIFY		6	/* relecture différente */

/* ce que l'on sait du fichier en place (bKnown = 0 : rien, pas de contrôle) */
typedef struct
{
	int bKnown;
	unsigned nSize;
	unsigned nCRC;
} TDiskSaveRecord;

unsigned DiskSave_CRC32 (unsigned nCRC, const void *pData, unsigned nSize);	/* 0 au départ */

/* Remplace pPath par les nSize octets de pData :
 *   1. contrôle que le fichier en place est celui de pRecord (taille et CRC-32) ;
 *   2. écrit pPath.tmp, le ferme, le relit et le compare ;
 *   3. pPath devient pPath.bak (l'ancien .bak est supprimé), pPath.tmp devient pPath.
 * À tout moment, une version complète existe sur le support. Contenu déjà identique : rien
 * n'est écrit. En cas d'erreur, le fichier en place n'a pas bougé. pRecord est mis à jour.
 * Renvoie DISKSAVE_* */
int DiskSave_Replace (const char *pPath, const void *pData, unsigned nSize,
		      TDiskSaveRecord *pRecord);

/* pPath absent à cause d'une coupure entre les deux renommages : remet la nouvelle version
 * (.tmp, déjà relue) ; 1 si le fichier a été remis */
int DiskSave_Recover (const char *pPath);

/* fourni par l'hôte (fatproxy.cpp) : autorise l'écriture sur la clé USB, le temps d'un
 * enregistrement seulement */
void DiskSave_AllowWrite (int bAllow);

#ifdef __cplusplus
}
#endif

#endif
