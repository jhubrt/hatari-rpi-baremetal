/*
 * config.h de Hatari pour le Pi en bare metal (circle-stdlib / newlib)
 * Remplace celui que génère CMake (cmake/config-cmake.h) : seules les fonctions
 * présentes dans newlib sont déclarées. Pas de zlib, png, readline, capsimage,
 * portmidi, X11, udev ; pas de DSP (Falcon exclu) ; pas de traces (plus rapide).
 */

#define HAVE_STRINGS_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_GETTIMEOFDAY 1
#define HAVE_FSEEKO 1
#define HAVE_FTELLO 1
#define HAVE_STATVFS 1
#define HAVE_UTIME_H 1

/* absents de newlib, fournis par hostglue.c */
#define HAVE_SCANDIR 1
#define HAVE_ALPHASORT 1

/* chemin relatif du dossier des exécutables à celui des données */
#define BIN2DATADIR "."

/* dossier de la configuration globale (hatari.cfg) : sur la carte */
#define CONFDIR "/data/hatari"

/* newlib déclare struct utimbuf (sys/utime.h) mais pas utime() : fournie par hostglue.c */
struct utimbuf;
int utime (const char *path, const struct utimbuf *times);

