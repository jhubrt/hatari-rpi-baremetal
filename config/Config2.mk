#
# Config2.mk : réglages locaux, lus par Rules.mk de Circle après son Config.mk.
# Lien symbolique depuis circle-stdlib/libs/circle/Config2.mk (créé par tools/setup.sh).
#

# taille maximale du noyau (_end, BSS comprise) : 8 Mo. Bibliothèques et projet doivent être
# compilés avec la même valeur.
DEFINE := $(filter-out -DKERNEL_MAX_SIZE=%,$(DEFINE)) -DKERNEL_MAX_SIZE=0x800000
