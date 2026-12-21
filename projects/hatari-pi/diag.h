/* diag.h : traces de la machine émulée (diag.c, make DIAG=1) */
#ifndef DIAG_H
#define DIAG_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void Diag_Exception (int nr, uint32_t oldpc, uint32_t newpc, uint16_t sr);	/* cœur 1 */
void Diag_Frame (void);								/* cœur 1 */
int Diag_Command (const char *line);		/* cœur 0 ; vrai si la commande est connue */
int Diag_NextLine (char *b, unsigned size);	/* cœur 0 ; vrai s'il y a une ligne à envoyer */
#ifdef __cplusplus
}
#endif
#endif
