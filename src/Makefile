# VI-unlock PS5 Payload Makefile (ps5-payload-sdk, AMD FSR 3.1)
ifeq ($(PS5_PAYLOAD_SDK),)
    ifneq ($(MAKECMDGOALS),clean)
        $(error PS5_PAYLOAD_SDK is undefined)
    endif
else
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
endif

VIU_VERSION := $(shell sed -n 's/^\#define VIU_VERSION[ \t]*"\(.*\)"/\1/p' config/config.h)
ELF := VI-unlock_v$(VIU_VERSION).elf

CFLAGS := -Wall -Wextra -Werror -Os -I. -Ifsr3/abi/common -Ifsr3/abi/loader
SRCS := main.c \
        ps5/log.c ps5/ptwalk.c ps5/proc.c ps5/display.c ps5/tile.c \
        game/targets.c game/unlocker.c game/menu_host.c \
        fsr3/fsr3_host.c fsr3/abi/loader/uiscan.c \
        config/config.c config/web.c
LIBS := -lSceIpmi -lSceAppInstUtil -lSceRegMgr

GEN_HDRS := gen_fsr3_blobs.h gen_ui_blob.h gen_icon_blob.h gen_menu_blob.h

all: $(ELF)

gen_fsr3_blobs.h: ../tools/fetch_fsr3_blobs.py ../tools/vi_font.bin
	python3 ../tools/fetch_fsr3_blobs.py $@

gen_menu_blob.h: ../tools/build_menu_blob.py game/menu_entry.S game/menu_core.c game/menu_core.ld game/menu_abi.h
	python3 ../tools/build_menu_blob.py $@

gen_ui_blob.h: ../ui/index.html
	{ echo '/* Auto-generated from ui/index.html */'; \
	  echo 'static const uint8_t VIU_UI_HTML[] = {'; \
	  od -An -tx1 -v ../ui/index.html | awk '{ for (i=1; i<=NF; i++) printf "0x%s,", $$i; printf "\n"; }'; \
	  echo '};'; } > $@

gen_icon_blob.h: ../ui/icon.png
	{ echo '/* Auto-generated from ui/icon.png */'; \
	  echo 'static const uint8_t VIU_ICON_PNG[] = {'; \
	  od -An -tx1 -v ../ui/icon.png | awk '{ for (i=1; i<=NF; i++) printf "0x%s,", $$i; printf "\n"; }'; \
	  echo '};'; } > $@

$(ELF): $(GEN_HDRS) $(SRCS)
	$(CC) $(CFLAGS) -o "$@" $(SRCS) $(LIBS)

clean:
	rm -f $(ELF) $(GEN_HDRS) *.o

.PHONY: all clean
