# FruityMusic - PS5 payload. `make` -> fruitymusic.elf, `make release` -> release/install-fruitymusic.elf (the phone app and the radio in one installer).
# The two names below are the only place the product name lives (APP_NAME reaches the code as -DAPP_NAME).
NAME     ?= fruitymusic
APP_NAME ?= FruityMusic
FRUITBASKET ?= $(abspath FruitBasket)
export FRUITBASKET

# PS5 payload SDK: $(PS5_PAYLOAD_SDK), else the first of these that exists
SDK     ?= $(or $(PS5_PAYLOAD_SDK),$(firstword $(wildcard $(HOME)/.local/opt/ps5-payload-sdk /opt/ps5-payload-sdk)))
ifeq ($(SDK),)
ifneq ($(MAKECMDGOALS),check)
$(error PS5 payload SDK not found: set PS5_PAYLOAD_SDK)
endif
endif
# the SDK runs the host's clang/lld through llvm-config; prefer the unversioned (main) LLVM, which has its lld
LLVM_CONFIG ?= $(shell command -v llvm-config 2>/dev/null)
export LLVM_CONFIG
CC      := $(SDK)/bin/prospero-clang
CFLAGS  := -target x86_64-sie-ps5 -Wl,--build-id=sha1 -O2 -Wall -Wextra -Wno-unused-parameter -DAPP_NAME='"$(APP_NAME)"'

OUT     := $(NAME).elf
SRCS    := src/main.c \
           src/net/net.c \
           src/jellyfin/jf.c src/jellyfin/json.c src/jellyfin/jf_pcm.c \
           src/sources/sources.c src/sources/jellyfin.c src/sources/plex.c src/sources/local.c \
           src/sources/decode.c src/sources/tags.c src/sources/httpio.c \
           src/radio/passthru.c src/radio/game.c src/radio/cover.c src/radio/kwrap.c \
           src/spk/spk.c src/spk/inject.c src/spk/blob.S
# the speaker service: its own payload ELF, run inside SceShellUI (src/spk/service.c), linked in by blob.S
SPK_ELF := build/spk_service.elf
HDRS    := $(wildcard src/*.h src/*/*.h)
# every kernel_* call goes through kwrap.c's mutex (the SDK's kernel r/w primitive is not thread-safe)
WRAP    := -Wl,--wrap=kernel_copyin,--wrap=kernel_copyout,--wrap=kernel_proc_copyin,--wrap=kernel_proc_copyout,--wrap=kernel_getlong,--wrap=kernel_get_proc,--wrap=kernel_get_vmem_protection,--wrap=kernel_set_vmem_protection
LIBS    := -lSceNet -lSceSsl -lSceHttp -lkernel_sys -lpthread -lkernel

.PHONY: all check release clean

all: $(OUT)

HOST_CC ?= cc
check: build/radio_audio_test
	./build/radio_audio_test

build/radio_audio_test: tests/radio_audio.c src/radio/pcm_history.h src/spk/copy_clock.h
	mkdir -p build
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -o $@ $<

$(OUT): $(SRCS) $(HDRS) $(SPK_ELF) Makefile
	$(CC) $(CFLAGS) -DSPK_ELF='"$(SPK_ELF)"' -o $@ $(SRCS) $(WRAP) $(LIBS)

$(SPK_ELF): src/spk/service.c src/spk/proto.h Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -o $@ src/spk/service.c -lSceAudioOut -lSceUserService

release: $(OUT)
	$(MAKE) -C phone release INCLUDE_ELF=$(abspath $(OUT)) INCLUDE_JSON=$(abspath radio.json)
	mkdir -p release
	cp phone/build/install-fruitymusic-phone.elf release/install-$(NAME).elf

clean:
	rm -rf $(OUT) release build
