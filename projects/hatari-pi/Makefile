#
# hatari-pi : Hatari (émulateur Atari ST) en bare metal sur le Pi 3, avec Circle
#
# Image, son, clavier, souris, disquettes et disque dur ; répartition sur les quatre cœurs dans
# hostglue.cpp, videocore.cpp et soundcore.cpp. Options du banc de mesure : hostglue.cpp.
#
# Sources de Hatari : sous-module third_party/hatari (tag v2.6.1), avec les patches de
# patches/hatari/ appliqués dans l'ordre. Le code CPU (cpuemu_*.c) est régénéré dans
# gen/ par build68k et gencpu, compilés pour le PC.
#
ROOT	:= $(abspath ../..)
include $(ROOT)/circle-stdlib/Config.mk

HATARI	:= $(ROOT)/third_party/hatari/src
GEN	:= gen
HOSTCC	?= gcc

# --- sources de Hatari (CMakeLists.txt de v2.6.1) ----------------------------------------
# main.c est compilé avec main renommé en hatari_main (appelé par le noyau).
HATARI_SRCS = \
	acia.c audio.c avi_record.c bios.c blitter.c cart.c cfgopts.c clocks_timings.c \
	configuration.c options.c change.c control.c cycInt.c cycles.c dialog.c dmaSnd.c \
	fdc.c file.c floppy.c floppy_ipf.c floppy_stx.c gemdos.c hdc.c ide.c ikbd.c ioMem.c \
	ioMemTabST.c ioMemTabSTE.c ioMemTabTT.c ioMemTabFalcon.c joy.c keymap.c m68000.c \
	main.c midi.c memorySnapShot.c mfp.c nf_scsidrv.c ncr5380.c paths.c psg.c printer.c \
	resolution.c rs232.c reset.c rtc.c scandir.c scc.c scu_vme.c stMemory.c screen.c \
	screenConvert.c screenSnapShot.c shortcut.c sound.c spec512.c statusbar.c str.c tos.c \
	utils.c vdi.c inffile.c video.c xbios.c ymFormat.c lilo.c \
	createBlankImage.c dim.c msa.c st.c zip.c

DEBUG_SRCS = \
	log.c debugui.c breakcond.c debugcpu.c debugInfo.c evaluate.c history.c symbols.c \
	vars.c profile.c profilecpu.c profiledsp.c natfeats.c console.c 68kDisass.c

FALCON_SRCS = crossbar.c microphone.c nvram.c videl.c dsp.c

GUI_SRCS = \
	dlgAbout.c dlgAlert.c dlgCpu.c dlgDevice.c dlgFileSelect.c dlgFloppy.c dlgHalt.c \
	dlgHardDisk.c dlgJoystick.c dlgKeyboard.c dlgMain.c dlgMemory.c dlgNewDisk.c dlgRom.c \
	dlgScreen.c dlgSound.c dlgSystem.c sdlgui.c

CPU_SRCS = \
	cpudefs.c cpummu.c cpummu030.c debug.c disasm.c newcpu_common.c newcpu.c readcpu.c \
	writelog.c fpp.c fpp_native.c fpp_softfloat.c softfloat.c softfloat_decimal.c \
	softfloat_fpsp.c m68k.c custom.c events.c memory.c hatari-glue.c

# code généré utile au 68000 (tables 5, 45, 55, 12, 14 : voir patches/hatari/0001)
CPU_GEN_SRCS = cpuemu_0.c cpuemu_11.c cpuemu_13.c cpuemu_40.c cpuemu_50.c cpustbl.c

HATARI_OBJS = $(patsubst %.c,%.o,$(HATARI_SRCS) $(DEBUG_SRCS) $(FALCON_SRCS) $(GUI_SRCS) \
		$(CPU_SRCS) $(CPU_GEN_SRCS))

OBJS	= pimain.o kernel.o hostglue.o hostinput.o hostaudio.o videocore.o soundcore.o panel.o fatproxy.o disksave.o diskcache.o floppysave.o soundrec.o capture.o benchinfo.o sdl_fake.o posix.o $(HATARI_OBJS)

VPATH	+= $(HATARI) $(HATARI)/debug $(HATARI)/falcon $(HATARI)/gui-sdl $(HATARI)/cpu \
	   $(HATARI)/cpu/softfloat $(HATARI)/cpu/machdep compat $(GEN) $(ROOT)/projects/common

# config.h du projet, faux SDL et assert.h (compat/) avant tout le reste
INCLUDE	+= -I . -I compat -I $(GEN) -I $(HATARI)/includes -I $(HATARI)/debug -I $(HATARI)/falcon \
	   -I $(HATARI)/cpu -I $(HATARI)/cpu/softfloat -I $(HATARI)/gui-sdl -I $(HATARI) \
	   $(CIRCLE_STDLIB_INCLUDES) -I $(ROOT)/projects/common

# CPU_68000_ONLY : patches/hatari/0001 ; MACHINES_ST_STE_ONLY : 0002 et 0019 (ST, Mega ST,
# STE et Mega STE ; TT et Falcon ramenés au STE)
DEFINE	+= -DCPU_68000_ONLY -DMACHINES_ST_STE_ONLY -DST_LINES_NOT_DOUBLED -DST_MAX_LINES=270 -DSTATUSBAR_STATE_API -DSCREEN_DRAW_SPLIT

# chemins relatifs dans les messages d'assertion : sinon l'image contient le dossier personnel
DEFINE	+= -fmacro-prefix-map=$(ROOT)/=

# options sans effet sur le Pi masquées dans l'interface F12 (patches/hatari/0014)
DEFINE	+= -DGUI_HIDE_UNUSED

# (wavFormat.c de Hatari remplacé par capture.c)
# captures du son et de l'écran sur la clé des disquettes, capture.c (patches/hatari/0015)
DEFINE	+= -DCAPTURE_HOST

# divisions 64 bits répétées gardées en mémoire, mêmes résultats (patches/hatari/0007)
DEFINE	+= -DCACHED_DIVISIONS

# Timer D du MFP : expirations sautées tant que son interruption est désactivée
# (patches/hatari/0008), même résultat pour le programme émulé
DEFINE	+= -DTIMERD_SKIP_UNUSED

# images de disquettes modifiées enregistrées par floppysave.c (patches/hatari/0010) : à
# l'ouverture de l'interface (F12) et à l'éjection, .ST et .MSA seulement
DEFINE	+= -DFLOPPY_SAVE_HOST

# sortie son choisie dans le dialogue Sound : prise casque ou HDMI seul, à 48 kHz
# (patches/hatari/0018, hostaudio.cpp)
DEFINE	+= -DHOST_SOUND_OUTPUT

# Mega STE permis (patches/hatari/0019) : défini dans config.h selon le modèle (RASPPI)

# outils de développement par le port série : commandes (reboot, etat, profil), profileur,
# surveillant du cœur 3, mode banc (--bench-*), et les options SOUND_PROFILE et DIAG.
# 0 : version publique, pour un Pi sans câble série ni Ethernet ; le journal reste.
# Après un changement : make clean
DEV_TOOLS ?= 0
ifeq ($(strip $(DEV_TOOLS)),1)
DEFINE	+= -DDEV_TOOLS
OBJS	+= watchdog.o profiler.o
else
DEFINE	+= -DPROFILER_DISABLED
ifneq ($(strip $(SOUND_PROFILE)$(DIAG)),)
ifneq ($(strip $(SOUND_PROFILE)$(DIAG)),00)
ifneq ($(strip $(SOUND_PROFILE)$(DIAG)),0)
$(error SOUND_PROFILE et DIAG demandent DEV_TOOLS=1)
endif
endif
endif
endif

# répartition du temps du son dans le journal (patches/hatari/0006) :
#   make -B SOUND_PROFILE=1 sound.o hostglue.o && make SOUND_PROFILE=1
SOUND_PROFILE ?= 0
ifeq ($(strip $(SOUND_PROFILE)),1)
DEFINE	+= -DSOUND_PROFILE
SOUND_SPLIT = 0
endif

# son calculé par le cœur 3 (patches/hatari/0009) ; 0 : tout sur le cœur 1. Après un changement :
#   make -B SOUND_SPLIT=0 sound.o dmaSnd.o hostglue.o soundcore.o && make SOUND_SPLIT=0
SOUND_SPLIT ?= 1
ifeq ($(strip $(SOUND_SPLIT)),1)
DEFINE	+= -DSOUND_SPLIT
endif

# traces de la machine émulée sur le port série (diag.c) :
#   make -B DIAG=1 newcpu.o hostglue.o && make DIAG=1
DIAG ?= 0
ifeq ($(strip $(DIAG)),1)
DEFINE	+= -DDIAG_TRACE
OBJS	+= diag.o
LDFLAGS	+= --wrap=Dialog_HaltDlg
endif

LIBS	+= $(CIRCLEHOME)/lib/sound/libsound.a $(CIRCLE_STDLIB_LIBS)

# --wrap : mesure des parties CPU / vidéo / son (hostglue.cpp) et pas de SDL_Renderer
# (benchinfo.c), sans toucher à Hatari
LDFLAGS	+= --wrap=Screen_Draw --wrap=Screen_ModeChanged --wrap=Screen_Reset --wrap=Screen_UnInit \
	   --wrap=Screen_EnterFullScreen --wrap=Screen_ReturnFromFullScreen --wrap=Screen_SetTextureScale \
	   --wrap=Screen_SetGenConvSize --wrap=Screen_GenConvUpdate --wrap=Screen_Lock --wrap=Sound_Update --wrap=Sound_Update_VBL --wrap=Main_WaitOnVbl \
	   --wrap=Configuration_Apply --wrap=gettimeofday --wrap=Statusbar_Update --wrap=SDLGui_SetScreen --wrap=Screen_UpdateRect --wrap=Screen_UpdateRects --wrap=Statusbar_SetHeight --wrap=Statusbar_GetHeightForSize --wrap=tmpfile --wrap=_stat --wrap=rmdir --wrap=statvfs \
	   --wrap=File_Read --wrap=File_Save --wrap=Dialog_DoProperty --wrap=Configuration_SetDefault \
	   --wrap=f_open --wrap=f_close --wrap=f_read --wrap=f_write --wrap=f_lseek --wrap=f_truncate --wrap=f_sync --wrap=f_opendir --wrap=f_closedir --wrap=f_readdir --wrap=f_mkdir --wrap=f_unlink --wrap=f_rename --wrap=f_stat --wrap=f_chdir --wrap=f_getcwd --wrap=Paths_GetUserHome --wrap=Floppy_IsWriteProtected --wrap=Floppy_SetDiskFileName --wrap=SDLGui_DirConfSelect \
	   --wrap=Paths_GetScreenShotDir --wrap=ScreenSnapShot_SaveScreen \
	   --wrap=disk_read --wrap=disk_write --wrap=disk_ioctl \
	   --wrap=_ZN16CBcmPropertyTags6GetTagEjPvjj --wrap=_ZN16CBcmPropertyTags7GetTagsEPvj

# code et données des autres processeurs éliminés à l'édition de liens
GC_SECTIONS = 1

include $(CIRCLEHOME)/Rules.mk

# enum de 4 octets pour tout le code C : arm-none-eabi-gcc les fait de 1 octet par défaut, or
# Hatari lit et écrit ses réglages de type enum comme des int (Int_Tag, cfgopts.c) : 3 réglages
# voisins étaient mélangés dans hatari.cfg. Pas pour le C++ : les classes de Circle contiennent
# des enum et libcircle.a est compilée avec l'option par défaut. L'éditeur de liens signale ce
# mélange (--no-enum-size-warning) : aucun enum n'est échangé entre C et C++ (hostglue.h : int).
# disksave.o et diskcache.o utilisent FatFs (FRESULT) : option par défaut, comme libfatfs.a.
$(HATARI_OBJS) panel.o floppysave.o soundrec.o capture.o benchinfo.o sdl_fake.o posix.o diag.o: CFLAGS += -fno-short-enums
LDFLAGS	+= --no-enum-size-warning

# Thumb-2 pour tout le code C (THUMB=0 : ARM ; make -B après un changement) : fonctions chaudes
# de Relapse 25 % plus petites (33,5 Ko au lieu de 44,4), pour un cache d'instructions de 32 Ko.
# Circle et le C++ restent en ARM ; l'éditeur de liens règle les passages d'un mode à l'autre.
THUMB ?= 1
ifeq ($(strip $(THUMB)),1)
$(HATARI_OBJS) panel.o floppysave.o soundrec.o capture.o benchinfo.o sdl_fake.o posix.o diag.o: CFLAGS += -mthumb
endif

# options de Hatari (CMakeLists.txt) : -fwrapv partout dans le CPU ; le code généré est
# plein de variables inutilisées
$(HATARI_OBJS): CFLAGS += -fwrapv -Wno-char-subscripts -Wno-unused-variable -Wno-unused-but-set-variable \
	-Wno-sign-compare -Wno-unused-function -Wno-missing-braces -Wno-format
main.o: DEFINE += -Dmain=hatari_main
# int32_t (long) passé pour un int : même taille sur ARM 32 bits
fpp_softfloat.o: CFLAGS += -Wno-incompatible-pointer-types

# --- génération du code CPU (outils compilés pour le PC) -------------------------------
$(GEN)/build68k: $(HATARI)/cpu/build68k.c $(HATARI)/cpu/writelog.c
	@mkdir -p $(GEN)
	@echo "  HOSTCC $@"
	@$(HOSTCC) -O1 -I $(HATARI)/cpu -I $(HATARI) -I $(HATARI)/includes -I . \
		-o $@ $^

$(GEN)/cpudefs.c: $(GEN)/build68k $(HATARI)/cpu/table68k
	@echo "  GEN   $@"
	@$(GEN)/build68k < $(HATARI)/cpu/table68k > $@

$(GEN)/gencpu: $(HATARI)/cpu/gencpu.c $(HATARI)/cpu/readcpu.c $(GEN)/cpudefs.c
	@echo "  HOSTCC $@"
	@$(HOSTCC) -O1 -I $(HATARI)/cpu -I $(HATARI) -I $(HATARI)/includes -I . \
		-o $@ $^

# gencpu écrit tous les fichiers d'un coup ; cpustbl.c sert de témoin
$(GEN)/cpustbl.c: $(GEN)/gencpu
	@echo "  GEN   cpuemu_*.c cpustbl.c cputbl.h"
	@cd $(GEN) && ./gencpu > /dev/null

$(addprefix $(GEN)/,$(filter-out cpustbl.c,$(CPU_GEN_SRCS)) cputbl.h): $(GEN)/cpustbl.c

# les fichiers de Hatari incluent cputbl.h et cpudefs.c : générés avant toute compilation
$(OBJS): | $(GEN)/cpustbl.c

.PHONY: all
all: $(TARGET).img

clean: genclean
.PHONY: genclean
genclean:
	rm -rf $(GEN)

-include $(DEPS)
