#!/bin/bash
# sdcard.sh EMUTOS : prépare dans sdcard/ le contenu d'une carte SD (FAT32, table MBR) qui
# démarre directement sur Hatari. Il reste à copier ce dossier à la racine de la carte.
#   EMUTOS   image 256 Ko d'EmuTOS (etos256uk.img ou une autre langue)
# Noyaux pris dans projects/hatari-pi, ceux qui sont là (tools/setup.sh MODELE puis make) :
#   kernel7.img (Pi 2), kernel8-32.img (Pi 3), kernel7l.img (Pi 4). Une seule carte pour tous
#   les modèles : config.txt choisit le noyau.
set -e
cd "$(dirname "$0")/.."
tos=${1:?usage : tools/sdcard.sh chemin/etos256uk.img}
[ "$(stat -c %s "$tos")" = 262144 ] || { echo "$tos : image de 256 Ko attendue" >&2; exit 1; }
boot=circle-stdlib/libs/circle/boot
files="LICENCE.broadcom bootcode.bin start.elf fixup.dat start_cd.elf fixup_cd.dat
       start4.elf fixup4.dat start4cd.elf fixup4cd.dat"

# firmware du Raspberry Pi, dans la version choisie par Circle
ok=1
for f in $files; do [ -s $boot/$f ] || ok=0; done
[ $ok = 1 ] || make -C $boot firmware FILES="$(echo $files)" OVERLAYS=
for f in $files; do
	[ -s $boot/$f ] || { echo "$boot/$f vide : téléchargement raté" >&2; exit 1; }
done
# Pi 4 en 32 bits : code de démarrage des cœurs fourni par Circle
if [ ! -s $boot/armstub7-rpi4.bin ]; then
	make -C $boot/armstub armstub7-rpi4.bin
	cp $boot/armstub/armstub7-rpi4.bin $boot/
fi

mkdir -p sdcard/data/hatari
n=0
for k in kernel7:2 kernel8-32:3 kernel7l:4; do
	img=projects/hatari-pi/${k%:*}.img
	[ -f $img ] || continue
	cp $img sdcard/hatari-pi${k#*:}.img
	echo "Pi ${k#*:} : $img"
	n=$((n + 1))
done
[ $n -gt 0 ] || { echo "aucun noyau : compiler d'abord projects/hatari-pi" >&2; exit 1; }

for f in $files armstub7-rpi4.bin; do cp $boot/$f sdcard/; done
cp tools/sdcard/config.txt sdcard/
echo "logdev=ttyS1 keymap=${KEYMAP:-US}" > sdcard/cmdline.txt
cp "$tos" sdcard/data/hatari/
sed "s|etos256uk.img|$(basename "$tos")|" tools/sdcard/hatari.cfg > sdcard/data/hatari/hatari.cfg
ls -lR sdcard
