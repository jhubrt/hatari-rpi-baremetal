#
# circle.mk : lu après le Makefile de circle-stdlib par tools/setup.sh. Même chose que sa cible
# « circle », sans addon/wlan (Wi-Fi), inutile ici et qui demande un sous-module de plus.
#
.PHONY: circle-sans-wlan
circle-sans-wlan: newlib
	+cd libs/circle && EXTRAINCLUDE="$(CIRCLE_NEWLIB_HEADERS)" ./makeall --nosample
	$(MAKE) -C libs/circle/addon/SDCard EXTRAINCLUDE="$(CIRCLE_NEWLIB_HEADERS)"
	$(MAKE) -C libs/circle/addon/fatfs EXTRAINCLUDE="$(CIRCLE_NEWLIB_HEADERS)"
	$(MAKE) -C libs/circle/addon/qemu EXTRAINCLUDE="$(CIRCLE_NEWLIB_HEADERS)"
