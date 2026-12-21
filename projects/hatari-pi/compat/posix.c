/*
 * posix.c : fonctions POSIX qu'utilise Hatari et que newlib / circle-stdlib n'ont pas
 * (déclarées dans config.h ou dirent.h)
 */
#include "../config.h"
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/time.h>
#include <utime.h>

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <errno.h>
#include "../hostglue.h"

static int Result (int error)
{
	if (error == 0)
		return 0;
	errno = error;
	return -1;
}

/* circle-newlib ne transmet ni les dates, ni la protection, ni l'espace libre, et son rmdir
 * est un unlink : complété ici, par fatproxy.cpp. Dates locales, sans fuseau, comme la FAT */
int utime (const char *path, const struct utimbuf *times)
{
	time_t when = times != NULL ? times->modtime : time (NULL);
	struct tm tm;
	if (localtime_r (&when, &tm) == NULL || tm.tm_year < 80 || tm.tm_year > 207)
		return Result (EINVAL);
	return Result (FatProxy_SetDate (path,
		(unsigned) ((tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday) << 16
		| (unsigned) (tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2)));
}

int __real__stat (const char *path, struct stat *st);
int __wrap__stat (const char *path, struct stat *st);
int __wrap__stat (const char *path, struct stat *st)
{
	if (__real__stat (path, st) != 0)
		return -1;
	unsigned date = FatProxy_LastDate ();
	if (date >> 16 != 0)
	{
		struct tm tm;
		memset (&tm, 0, sizeof tm);
		tm.tm_year = (int) (date >> 25) + 80;
		tm.tm_mon = (int) (date >> 21 & 15) - 1;
		tm.tm_mday = (int) (date >> 16 & 31);
		tm.tm_hour = (int) (date >> 11 & 31);
		tm.tm_min = (int) (date >> 5 & 63);
		tm.tm_sec = (int) (date & 31) * 2;
		st->st_mtime = st->st_atime = st->st_ctime = mktime (&tm);
	}
	return 0;
}

int __wrap_rmdir (const char *path);
int __wrap_rmdir (const char *path)
{
	return Result (FatProxy_RemoveDir (path));
}

int __wrap_statvfs (const char *path, struct statvfs *buf);
int __wrap_statvfs (const char *path, struct statvfs *buf)
{
	unsigned total, avail;
	int error = FatProxy_FreeSpace (path, &total, &avail);
	if (error != 0)
		return Result (error);
	memset (buf, 0, sizeof *buf);
	buf->f_bsize = buf->f_frsize = 1024;
	buf->f_blocks = total;
	buf->f_bfree = buf->f_bavail = avail;
	return 0;
}

int alphasort (const struct dirent **a, const struct dirent **b)
{
	return strcmp ((*a)->d_name, (*b)->d_name);
}

int scandir (const char *dirname, struct dirent ***namelist,
	     int (*select) (const struct dirent *),
	     int (*compar) (const struct dirent **, const struct dirent **))
{
	DIR *dir = opendir (dirname);
	if (dir == NULL)
		return -1;

	struct dirent **list = NULL;
	int count = 0, size = 0;
	struct dirent *entry;

	/* FatFs ne renvoie pas "." ni "..", que Linux renvoie toujours ; Hatari compte
	 * sur eux : GemDOS_DetermineMaxPartitions prend un dossier de 2 entrées pour
	 * un dossier vide (lecteur unique), donc un dossier ne contenant que C et D
	 * n'était pas vu comme deux lecteurs */
	static struct dirent s_Dots[2];
	strcpy (s_Dots[0].d_name, ".");
	strcpy (s_Dots[1].d_name, "..");
	int nDot = 0;

	while ((entry = nDot < 2 ? &s_Dots[nDot++] : readdir (dir)) != NULL)
	{
		if (entry != &s_Dots[0] && entry != &s_Dots[1]
		    && (strcmp (entry->d_name, ".") == 0 || strcmp (entry->d_name, "..") == 0))
			continue;	/* déjà ajoutés */
		if (select != NULL && !select (entry))
			continue;

		if (count == size)
		{
			size = size ? size * 2 : 32;
			struct dirent **bigger = realloc (list, (size_t) size * sizeof *list);
			if (bigger == NULL)
				goto error;
			list = bigger;
		}

		list[count] = malloc (sizeof *entry);
		if (list[count] == NULL)
			goto error;
		memcpy (list[count], entry, sizeof *entry);
		count++;
	}

	closedir (dir);

	if (compar != NULL && count > 1)
		qsort (list, (size_t) count, sizeof *list,
		       (int (*) (const void *, const void *)) compar);

	*namelist = list;
	return count;

error:
	while (count > 0)
		free (list[--count]);
	free (list);
	closedir (dir);
	return -1;
}

#include <unistd.h>

/* W_OK : fichier non protégé, à un endroit où fatproxy.cpp permet l'écriture. Hatari ouvre en
 * lecture seule ce qui ne l'est pas (Fopen), sinon l'ouverture échouerait */
int access (const char *path, int mode)
{
	struct stat st;
	if (stat (path, &st) != 0)
		return -1;
	if ((mode & W_OK) && (!(st.st_mode & S_IWUSR) || !FatProxy_PathWritable (path)))
		return Result (EACCES);
	return 0;
}

/* seule la protection en écriture existe sur une FAT */
int chmod (const char *path, mode_t mode)
{
	return Result (FatProxy_SetReadOnly (path, !(mode & S_IWUSR)));
}

/* tmpfile() de newlib crée /tmp/... sur la carte puis le supprime en le gardant ouvert
 * (habitude Unix) : avec FatFs sans verrou de fichiers (FF_FS_LOCK 0), les clusters du
 * fichier ouvert sont libérés et les écritures suivantes peuvent abîmer la FAT. Hatari s'en
 * sert pour réécrire hatari.cfg (update_config, cfgopts.c) : fichier en mémoire à la place
 * (--wrap=tmpfile). 256 Ko : hatari.cfg fait une quinzaine de Ko. */
#include <stdio.h>

#define TMPFILE_SIZE	(256 * 1024)

FILE *__wrap_tmpfile (void);

FILE *__wrap_tmpfile (void)
{
	return fmemopen (NULL, TMPFILE_SIZE, "w+");
}
