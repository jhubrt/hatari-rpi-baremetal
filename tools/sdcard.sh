#!/bin/bash
# sdcard.sh EMUTOS : prépare dans sdcard/ le contenu d'une carte SD (FAT32, table MBR) qui
# démarre directement sur Hatari. Il reste à copier ce dossier à la racine de la carte.
#   EMUTOS   image 256 Ko d'EmuTOS (etos256uk.img ou une autre langue)
set -e
cd "$(dirname "$0")/.."
tos=${1:?usage : tools/sdcard.sh chemin/etos256uk.img}
[ "$(stat -c %s "$tos")" = 262144 ] || { echo "$tos : image de 256 Ko attendue" >&2; exit 1; }
kernel=projects/hatari-pi/kernel8-32.img
[ -f $kernel ] || { echo "noyau absent : compiler d'abord projects/hatari-pi" >&2; exit 1; }
boot=circle-stdlib/libs/circle/boot
files="LICENCE.broadcom bootcode.bin start.elf fixup.dat start_cd.elf fixup_cd.dat"

# firmware du Raspberry Pi, dans la version choisie par Circle
ok=1
for f in $files; do [ -s $boot/$f ] || ok=0; done
[ $ok = 1 ] || make -C $boot firmware FILES="$files" OVERLAYS=
for f in $files; do
	[ -s $boot/$f ] || { echo "$boot/$f vide : téléchargement raté" >&2; exit 1; }
done

mkdir -p sdcard/data/hatari
for f in $files; do cp $boot/$f sdcard/; done
cp $kernel sdcard/hatari.img
cp tools/sdcard/config.txt sdcard/
echo "logdev=ttyS1 keymap=${KEYMAP:-US}" > sdcard/cmdline.txt
cp "$tos" sdcard/data/hatari/
sed "s|etos256uk.img|$(basename "$tos")|" tools/sdcard/hatari.cfg > sdcard/data/hatari/hatari.cfg
ls -lR sdcard
