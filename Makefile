# Adapted from q2-attune v1.2.0 (Makefile).
# Ear Lab for the Shanling Q2 (Q2 Pod card app). `make` builds dist/.ear-lab/, the folder to
# copy to the card's root, and dist/ear-lab.zip; it needs the Q2 sysroot (tools/sysroot.sh) and
# FFmpeg 4.2's headers (tools/ffmpeg.sh, run by make when they are missing). `make check` runs the
# host checks under ASan and UBSan; `make check-q2` runs the Q2's build under qemu-mipsel.
SYSROOT ?= $(HOME)/.cache/q2/sysroot
VERSION := $(shell cat VERSION)
CC_Q2 = clang -D_GNU_SOURCE --target=mipsel-linux-gnu --sysroot=$(SYSROOT) -march=mips32r2 -mabi=32 -mfp64 -mnan=2008 -mabs=2008
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fno-strict-aliasing -DVERSION='"$(VERSION)"'
LDFLAGS_Q2 = -m elf32ltsmip -e __start --dynamic-linker /lib/ld-linux-mipsn8.so.1 --image-base=0x400000 -z noexecstack \
             --hash-style=sysv --build-id=none -s
# what the host checks build too; then what needs the Q2's screen, ALSA or FFmpeg
SRC = src/common.c src/log.c src/store.c src/serve.c src/dsp.c src/loud.c src/ab.c src/handover.c src/theme.c \
      src/stair.c src/bands.c src/modes.c src/words.c src/fix.c src/results.c src/rest.c src/material.c src/history.c src/help.c \
      src/pcmwrite.c src/calib.c src/eq.c src/profile.c src/import.c src/old_sliders.c
Q2_SRC = src/main.c $(SRC) src/run.c src/listen.c src/train.c src/fixit.c src/tuning.c src/calibrate.c src/chart.c src/helpview.c src/ui.c src/screen.c src/output.c src/sound.c src/preview.c src/excerpt.c src/source.c
FFMPEG ?= $(HOME)/.cache/q2/ffmpeg-4.2
DIST = dist/.ear-lab

all: dist/ear-lab.zip

LIBS_Q2 = libc.so.6 libm.so.6 libpthread.so.0 libasound.so.2 libavformat.so.58 libavcodec.so.58 \
          libavutil.so.56 libswresample.so.3 libgcc_s.so.1 ld-linux-mipsn8.so.1

# 64-bit file offsets, so readdir and stat take any inode number and size; crt-q2.c, which
# provides the stat wrappers in both forms, is built without them
LFS = -D_FILE_OFFSET_BITS=64
build/q2/%.o: src/%.c src/*.h VERSION $(FFMPEG)/include-q2/libavutil/avconfig.h
	@mkdir -p build/q2
	$(CC_Q2) $(LFS) $(CFLAGS) -I$(FFMPEG)/include-q2 -c $< -o $@
build/q2/crt-q2.o: src/crt-q2.c
	@mkdir -p build/q2
	$(CC_Q2) $(CFLAGS) -c $< -o $@
$(DIST)/q2-ear-lab: $(Q2_SRC:src/%.c=build/q2/%.o) build/q2/crt-q2.o
	@mkdir -p $(DIST)
	ld.lld $(LDFLAGS_Q2) -o $@ $^ $(LIBS_Q2:%=$(SYSROOT)/lib/%)
$(FFMPEG)/include-q2/libavutil/avconfig.h:
	tools/ffmpeg.sh $(FFMPEG)
$(DIST)/q2app: card/q2app
	@mkdir -p $(DIST)
	cp $< $@
$(DIST)/run: card/run
	@mkdir -p $(DIST)
	cp $< $@ && chmod 755 $@
ICONS = $(DIST)/pane.png # Home Shortcut pane art; Library → Apps rows show no icon
$(DIST)/%.png: card/%.png
	@mkdir -p $(DIST)
	cp $< $@
dist/ear-lab.zip: $(DIST)/q2-ear-lab $(DIST)/q2app $(DIST)/run $(ICONS)
	cd dist && rm -f ear-lab.zip && zip -qr ear-lab.zip .ear-lab
	@ls -l $@

check: build/host/check build/host/runs
	./build/host/check
	./build/host/runs
build/host/check: tests/check.c $(SRC) src/*.h VERSION
	@mkdir -p build/host
	cc $(CFLAGS) -O1 -g -D_GNU_SOURCE -DHOST -fsanitize=address,undefined -Isrc -o $@ tests/check.c $(SRC) -lm
# the full-screen runs, with a fake screen, sound and music
RUNS_SRC = $(filter-out src/handover.c,$(SRC)) src/run.c src/ui.c src/helpview.c src/train.c src/fixit.c src/listen.c src/tuning.c src/calibrate.c
build/host/runs: tests/runs.c $(RUNS_SRC) src/*.h VERSION
	@mkdir -p build/host
	cc $(CFLAGS) -O1 -g -D_GNU_SOURCE -DHOST -fsanitize=address,undefined -Wno-maybe-uninitialized -Isrc -Wl,--wrap=mono_ms -o $@ tests/runs.c $(RUNS_SRC) -lm -lpthread

# The Q2's build under qemu-mipsel, against Q2 Pod 2.0.0's own libraries (the sysroot's rootfs/):
# the decoders on a file of each format; the A/B output on a song ffmpeg makes here, played into
# ALSA's file output (tests/q2_ab.c); then Tuning's preview and Calibrate's tones the same way
# (tests/q2_preview.c): a 1 kHz tone after 3 s of silence, as FLAC, MP3, WavPack (50000-sample frames,
# so the seek lands mid-frame) and 96 kHz 24-bit FLAC, and three songs that change on the way (stereo
# to mono, mono to stereo, 44.1 to 48 kHz), each from 3 s on, flat and with Tuning's sliders. Each
# test has its own output file, so make -j runs them side by side.
ROOTFS = $(SYSROOT)/rootfs
QEMU = QEMU_LD_PREFIX=$(ROOTFS) QEMU_CPU=P5600 ALSA_CONFIG_PATH=$(ROOTFS)/usr/share/alsa/alsa.conf qemu-mipsel
SONGS = build/songs/t.flac build/songs/t96.flac build/songs/t.mp3 build/songs/t.m4a build/songs/t-alac.m4a \
        build/songs/t.opus build/songs/t.ogg build/songs/t.wv build/songs/noise.flac
PREVIEWS = tone.flac tone.mp3 tone.wv tone96.flac tomo.mp3 most.mp3 rate.mp3
DAMAGED = tone.mp3 tone.wv tone.wav tone.m4a
check-q2: check-q2-ab check-q2-tones check-q2-output check-q2-jack check-q2-slow check-q2-loop check-q2-fair check-q2-damaged-clip $(DAMAGED:%=check-q2-damaged-%) $(PREVIEWS:%=check-q2-%)
check-q2-ab: build/q2/q2_decoders build/q2/q2_ab $(SONGS)
	$(QEMU) build/q2/q2_decoders $(SONGS)
	$(QEMU) build/q2/q2_ab build/songs/out.raw build/songs/noise.flac
check-q2-tones: build/q2/q2_preview
	@mkdir -p build/previews
	$(QEMU) build/q2/q2_preview build/previews/tones.raw tones
check-q2-output: build/q2/q2_preview
	@mkdir -p build/previews
	$(QEMU) build/q2/q2_preview build/previews/output.raw output
check-q2-jack: build/q2/q2_preview
	@mkdir -p build/previews
	$(QEMU) build/q2/q2_preview build/previews/jack.raw jack
check-q2-slow: build/q2/q2_preview
	@mkdir -p build/previews
	$(QEMU) build/q2/q2_preview build/previews/slow.raw slow
check-q2-loop: build/q2/q2_preview build/previews/tone.flac
	$(QEMU) build/q2/q2_preview build/previews/loop.raw build/previews/tone.flac loop
# read up to about 5 s of the song's 9, then again from about 6.5
check-q2-damaged-tone.mp3: BAD = 0.55 0.72 2.5
check-q2-damaged-tone.wv: BAD = 0.35 0.55 2.5
check-q2-damaged-tone.wav check-q2-damaged-tone.m4a: BAD = 0.5503 0.72 2.5
check-q2-fair: build/q2/q2_preview build/previews/tone.flac
	$(QEMU) build/q2/q2_preview build/previews/fair.raw build/previews/tone.flac fair
check-q2-damaged-clip: build/q2/q2_preview build/songs/noise.flac
	$(QEMU) build/q2/q2_preview - build/songs/noise.flac clip
$(DAMAGED:%=check-q2-damaged-%): check-q2-damaged-%: build/q2/q2_preview build/previews/%
	$(QEMU) build/q2/q2_preview build/previews/damaged-$*.raw build/previews/$* damaged $(BAD)
$(PREVIEWS:%=check-q2-%): check-q2-%: build/q2/q2_preview build/previews/%
	@for v in "" "vocals=40 texture=-20 temp=-15" "air=-40 sib_high=-30 thickness=25"; do \
	    $(QEMU) build/q2/q2_preview build/previews/$*.raw build/previews/$* 3 -12 $$v || exit 1; \
	done
build/q2/q2_decoders: build/q2/q2_decoders.o build/q2/crt-q2.o
	ld.lld $(filter-out -s,$(LDFLAGS_Q2)) -o $@ $^ $(LIBS_Q2:%=$(SYSROOT)/lib/%)
build/q2/q2_ab: build/q2/q2_ab.o $(filter-out build/q2/main.o build/q2/listen.o build/q2/train.o build/q2/fixit.o build/q2/tuning.o build/q2/calibrate.o build/q2/chart.o build/q2/helpview.o build/q2/run.o,$(Q2_SRC:src/%.c=build/q2/%.o)) build/q2/crt-q2.o
	ld.lld $(filter-out -s,$(LDFLAGS_Q2)) -o $@ $^ $(LIBS_Q2:%=$(SYSROOT)/lib/%)
build/q2/q2_preview: build/q2/q2_preview.o $(filter-out build/q2/main.o build/q2/listen.o build/q2/train.o build/q2/fixit.o build/q2/tuning.o build/q2/calibrate.o build/q2/chart.o build/q2/helpview.o build/q2/run.o,$(Q2_SRC:src/%.c=build/q2/%.o)) build/q2/crt-q2.o
	ld.lld $(filter-out -s,$(LDFLAGS_Q2)) --wrap=snd_pcm_writei --wrap=snd_pcm_delay --wrap=snd_pcm_open --wrap=snd_pcm_set_params --wrap=snd_pcm_drop \
	    --wrap=open64 --wrap=close --wrap=ioctl -o $@ $^ $(LIBS_Q2:%=$(SYSROOT)/lib/%)
build/q2/q2_%.o: tests/q2_%.c src/*.h $(FFMPEG)/include-q2/libavutil/avconfig.h
	@mkdir -p build/q2
	$(CC_Q2) $(LFS) $(CFLAGS) -Isrc -I$(FFMPEG)/include-q2 -c $< -o $@
# 2 s of a 1 kHz tone in each format; and 60 s of pink noise, for an excerpt from its middle
TONE = -f lavfi -i sine=f=1000:d=2:r=44100 -ac 2
build/songs/t.flac:
	@mkdir -p build/songs
	ffmpeg -v error -y $(TONE) $@
build/songs/t96.flac:
	@mkdir -p build/songs
	ffmpeg -v error -y -f lavfi -i sine=f=1000:d=2:r=96000 -ac 2 -sample_fmt s32 $@
build/songs/t.mp3: build/songs/t.flac
	ffmpeg -v error -y -i $< -c:a libmp3lame $@
build/songs/t.m4a: build/songs/t.flac
	ffmpeg -v error -y -i $< -c:a aac $@
build/songs/t-alac.m4a: build/songs/t.flac
	ffmpeg -v error -y -i $< -c:a alac $@
build/songs/t.opus: build/songs/t.flac
	ffmpeg -v error -y -i $< -c:a libopus $@
build/songs/t.ogg: build/songs/t.flac
	ffmpeg -v error -y -i $< -c:a libvorbis $@
build/songs/t.wv: build/songs/t.flac
	ffmpeg -v error -y -i $< -c:a wavpack $@
build/songs/noise.flac:
	@mkdir -p build/songs
	ffmpeg -v error -y -f lavfi -i anoisesrc=c=pink:r=44100:a=0.2:d=60:s=7 -ac 2 $@

# the preview's songs: 3 s of silence, then 6 s of a 1 kHz tone at -12 dBFS
PTONE = -f lavfi -i "anullsrc=r=44100:cl=stereo:d=3" -f lavfi -i "aevalsrc=0.2511886*sin(2*PI*1000*t):s=44100:d=6:c=stereo"
build/previews/tone.flac:
	@mkdir -p build/previews
	ffmpeg -v error -y $(PTONE) -filter_complex "[0][1]concat=n=2:v=0:a=1" $@
build/previews/tone.mp3: build/previews/tone.flac
	ffmpeg -v error -y -i $< -b:a 320k $@
build/previews/tone96.flac: build/previews/tone.flac
	ffmpeg -v error -y -i $< -ar 96000 -sample_fmt s32 $@
build/previews/tone.wv: build/previews/tone.flac
	ffmpeg -v error -y -i $< -c:a wavpack -sample_fmt s16p -frame_size 50000 $@
build/previews/tone.wav: build/previews/tone.flac
	ffmpeg -v error -y -i $< $@
build/previews/tone.m4a: build/previews/tone.flac
	ffmpeg -v error -y -i $< -c:a alac $@
# The parts of the songs that change: 4 s of the tone, without the encoder's silent start, so that
# it sounds across the join.
PART = @mkdir -p build/previews; ffmpeg -v error -f lavfi -i "aevalsrc=$(1)*sin(2*PI*1000*t):s=$(2):d=4.1:c=$(3)" \
       -b:a 320k -f mp3 - | ffmpeg -v error -y -ss 0.1 -i - -c copy -id3v2_version 0 -write_xing 0 $@
build/previews/part-st.mp3:
	$(call PART,0.2511886,44100,stereo)
build/previews/part-mo.mp3:
	$(call PART,0.2511886,44100,mono)
build/previews/part-st48.mp3:
	$(call PART,0.2511886,48000,stereo)
build/previews/tomo.mp3: build/previews/part-st.mp3 build/previews/part-mo.mp3
	cat $^ > $@
build/previews/most.mp3: build/previews/part-mo.mp3 build/previews/part-st.mp3
	cat $^ > $@
build/previews/rate.mp3: build/previews/part-st.mp3 build/previews/part-st48.mp3
	cat $^ > $@

clean:
	rm -rf build dist
.PHONY: all check check-q2 check-q2-ab check-q2-tones check-q2-output check-q2-jack check-q2-slow check-q2-loop check-q2-fair check-q2-damaged-clip $(DAMAGED:%=check-q2-damaged-%) $(PREVIEWS:%=check-q2-%) clean
