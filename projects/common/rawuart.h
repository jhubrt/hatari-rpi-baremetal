//
// rawuart.h : texte écrit directement dans les registres de l'UART (PL011, ttyS1)
//
// Sans pilote, verrou ni interruption : utilisable depuis n'importe quel cœur, même quand le
// journal est bloqué. Attend que chaque caractère soit parti ; le texte peut se mélanger à
// celui du journal de Circle.
//
#ifndef _rawuart_h
#define _rawuart_h

#include <circle/bcm2835.h>
#include <circle/memio.h>
#include <circle/types.h>

static inline void RawPutc (char c)
{
	while (read32 (ARM_UART0_BASE + 0x18) & (1 << 5))	// FR.TXFF : FIFO pleine
	{
	}
	write32 (ARM_UART0_BASE + 0x00, (u8) c);
}

static inline void RawPrint (const char *pText)
{
	for (; *pText != '\0'; pText++)
	{
		if (*pText == '\n')
		{
			RawPutc ('\r');
		}
		RawPutc (*pText);
	}
}

#endif
