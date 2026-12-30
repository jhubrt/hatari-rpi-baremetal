#!/bin/bash
# setup.sh [MODELE] : à lancer une fois après le clone. Récupère les sous-modules, applique les
# patches, configure et compile circle-stdlib (newlib et Circle) en 32 bits pour un modèle de
# Raspberry Pi : 2, 3 (défaut) ou 4. Un clone ne sert qu'à un modèle : pour un autre, en faire
# un second. Peut être relancé : les patches déjà appliqués sont ignorés.
set -e
model=${1:-3}
case $model in 2|3|4) ;; *) echo "modèle 2, 3 ou 4 attendu : $model" >&2; exit 1 ;; esac
cd "$(dirname "$0")/.."
root=$PWD

for t in arm-none-eabi-gcc arm-none-eabi-g++ gcc make git; do
	command -v $t > /dev/null || { echo "outil absent : $t (voir README.md)" >&2; exit 1; }
done

git submodule update --init circle-stdlib third_party/hatari
git -C circle-stdlib submodule update --init libs/circle libs/circle-newlib

# applique une série de patches, dans l'ordre, si elle ne l'est pas déjà. Le témoin est dans le
# dossier git du sous-module : il ne salit pas les sources.
apply_patches ()
{
	local dir=$1 mark; shift
	mark=$(git -C "$dir" rev-parse --absolute-git-dir)/hatari-pi-patches
	if [ -e "$mark" ]; then
		[ "$(cat "$@" | cksum)" = "$(cat "$mark")" ] || {
			echo "$dir : patches différents de ceux déjà appliqués ; remettre le" \
			     "sous-module à neuf, effacer $mark et relancer" >&2
			exit 1
		}
		echo "$dir : patches déjà appliqués"
		return
	fi
	# d'un seul coup : en cas d'échec, rien n'est modifié
	git -C "$dir" apply --whitespace=nowarn "$@"
	cat "$@" | cksum > "$mark"
	echo "$dir : $# patches appliqués"
}
apply_patches circle-stdlib/libs/circle "$root"/patches/circle/000[12]-*.patch
apply_patches third_party/hatari "$root"/patches/hatari/*.patch

ln -sfn ../../../config/Config2.mk circle-stdlib/libs/circle/Config2.mk

cd circle-stdlib
# -o ajoute « -D... » aux options de compilation de newlib et de Circle ; on y joint
# -fmacro-prefix-map, pour que les messages d'assertion (donc l'image) ne contiennent pas le
# chemin de ce dossier. Le chemin du dépôt ne doit pas contenir d'espace.
if [ -f Config.mk ]; then
	conf=$(sed -n 's/^RASPPI *= *//p' libs/circle/Config.mk)
	[ "$conf" = "$model" ] || {
		echo "circle-stdlib est déjà configuré pour le Pi $conf : utiliser un autre clone" \
		     "pour le Pi $model" >&2
		exit 1
	}
else
	./configure -r "$model" -p arm-none-eabi- -o "HATARI_PI -fmacro-prefix-map=$root/="
fi
make -j"$(nproc)" MAKEINFO=true -f Makefile -f ../tools/circle.mk circle-sans-wlan

echo
echo "Prêt : make -C projects/hatari-pi -j$(nproc)"
