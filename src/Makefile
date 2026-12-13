CC ?= cc
CFLAGS ?= -O2
WARNINGS := -std=c11 -Wall -Wextra -Werror -Wpedantic
PYTHON ?= python3

BUILD := ../build
CACHE := ../.toolchain

COMMON := flight.c runway.c
GAME_COMMON := flight.c game_flight_tick.c ps5_injector.c
HEADERS := flight.h fmath.h runway.h cave_ipc.h gta6_offsets.h \
           game_flight_tick.h ps5_injector.h

SDK_RELEASE := v0.50
SDK_HASH := 2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2
SDK_COMMIT := 4122b714c7e7a9449d403812b9d640bf7a55af3f
SDK_SOURCE_HASH := 8c89615413d5d39624d8474c3dc414c45158a95e32107599163a2c71c4e280b4
SDK_SOURCE := $(CACHE)/sdk-$(SDK_COMMIT).tar.gz
LOCAL_CC := $(CACHE)/ps5-payload-sdk/bin/prospero-clang
PS5_PAYLOAD_SDK ?= $(abspath $(CACHE)/ps5-payload-sdk)
PS5_CC := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
PS5_LD := $(PS5_PAYLOAD_SDK)/bin/ld.lld
PS5_OBJCOPY := $(PS5_PAYLOAD_SDK)/bin/llvm-objcopy
PS5_NM := $(PS5_PAYLOAD_SDK)/bin/llvm-nm
CAVE_CC := clang

CAVE_CFLAGS := -std=c11 -Oz -ffunction-sections -fdata-sections -Wall -Wextra -Werror \
               -I. -target x86_64-sie-ps5 -fPIC -fvisibility=hidden -ffreestanding \
               -fno-builtin -fno-stack-protector -fno-plt -fno-jump-tables \
               -mno-red-zone -mno-avx -msse2

CAVE_BLOB_HDR := $(BUILD)/game_cave_blob.h
ELF := $(BUILD)/gta6-flying-cars.elf
SOURCE_BUNDLE := $(BUILD)/gta6-flying-cars-source.tar.gz

.PHONY: all sdk cave ps5 inspect source run demo test clean
.DELETE_ON_ERROR:

all: ps5

$(BUILD) $(CACHE):
	mkdir -p $@

$(CACHE)/sdk-$(SDK_RELEASE).zip: | $(CACHE)
	curl -fLsS --connect-timeout 10 --max-time 90 --retry 2 https://github.com/ps5-payload-dev/sdk/releases/download/$(SDK_RELEASE)/ps5-payload-sdk.zip -o $@
	echo '$(SDK_HASH)  $@' | sha256sum -c -

$(SDK_SOURCE): | $(CACHE)
	curl -fLsS --connect-timeout 10 --max-time 90 --retry 2 https://github.com/ps5-payload-dev/sdk/archive/$(SDK_COMMIT).tar.gz -o $@
	echo '$(SDK_SOURCE_HASH)  $@' | sha256sum -c -

# Verify cached downloads too. Only package the inputs needed to rebuild and test.
source: $(SDK_SOURCE) | $(BUILD)
	echo '$(SDK_SOURCE_HASH)  $<' | sha256sum -c -
	tar -xOzf $< sdk-$(SDK_COMMIT)/LICENSE | cmp ../COPYING.GPLv3 -
	tar -czf $(SOURCE_BUNDLE).tmp -C .. --transform='s,^,gta6-flying-cars/,' \
		--owner=0 --group=0 --mtime=@0 --mode='u+rwX,go+rX,go-w' \
		README.md LICENSE COPYING.GPLv3 NOTICES.md .toolchain/$(notdir $(SDK_SOURCE)) \
		src/Makefile src/build.sh src/ps5.c src/game_cave.c src/http.c src/http.h src/replay.c \
		$(addprefix src/,$(sort $(COMMON) $(GAME_COMMON) $(HEADERS))) \
		src/scripts/bin2header.py src/scripts/cave.ld \
		src/tests/test_flight.c src/tests/test_http.c src/tests/test_game_tick.c
	mv $(SOURCE_BUNDLE).tmp $(SOURCE_BUNDLE)

$(LOCAL_CC): $(CACHE)/sdk-$(SDK_RELEASE).zip
	echo '$(SDK_HASH)  $<' | sha256sum -c -
	unzip -qo $< -d $(CACHE)
	touch $@

ifeq ($(abspath $(PS5_CC)),$(abspath $(LOCAL_CC)))
SDK_DEP := $(LOCAL_CC)
else
SDK_DEP := $(PS5_CC)
endif
sdk: $(SDK_DEP)

$(BUILD)/game_cave.o: game_cave.c cave_ipc.h gta6_offsets.h | $(BUILD)
	$(CAVE_CC) $(CAVE_CFLAGS) -c $< -o $@

$(BUILD)/game_cave.elf: $(BUILD)/game_cave.o scripts/cave.ld $(SDK_DEP)
	$(PS5_LD) -m elf_x86_64 --gc-sections -T scripts/cave.ld -e PadReadStateHook --no-undefined $< -o $@

$(BUILD)/game_cave.bin: $(BUILD)/game_cave.elf
	$(PS5_OBJCOPY) -O binary $< $@

$(CAVE_BLOB_HDR): $(BUILD)/game_cave.bin $(BUILD)/game_cave.elf scripts/bin2header.py
	$(PYTHON) scripts/bin2header.py $(BUILD)/game_cave.bin $(BUILD)/game_cave.elf $(PS5_NM) $@

cave: $(CAVE_BLOB_HDR)
ps5: $(ELF)

inspect: $(ELF) $(BUILD)/game_cave.elf
	file $(ELF)
	$(PS5_OBJCOPY) --dump-section .license=- $(ELF) /dev/null | cmp ../LICENSE -
	$(PS5_OBJCOPY) --dump-section .notices=- $(ELF) /dev/null | cmp ../NOTICES.md -
	$(PS5_OBJCOPY) --dump-section .gpl3=- $(ELF) /dev/null | cmp ../COPYING.GPLv3 -
	@readelf -SW $(ELF) | awk '{ sub(/^ *\[ *[0-9]+\] */, "") } \
		$$1 ~ /^\.(license|notices|gpl3)$$/ { print; count++; if ($$7 ~ /A/) exit 1 } \
		END { if (count != 3) exit 1 }'
	readelf -hW -lW -dW $(ELF)
	readelf -rW $(BUILD)/game_cave.elf
	ls -la $(BUILD)/game_cave.bin $(ELF)

$(ELF): ps5.c http.c http.h $(GAME_COMMON) $(HEADERS) $(CAVE_BLOB_HDR) $(SDK_DEP) ../LICENSE ../NOTICES.md ../COPYING.GPLv3 Makefile | $(BUILD)
	$(PS5_CC) -std=c11 -Wall -Wextra -Werror -O2 -I. -I$(BUILD) \
		ps5.c http.c $(GAME_COMMON) -o $@
	# Keep the notices in the file without allocating memory for them at runtime.
	$(PS5_OBJCOPY) --add-section .license=../LICENSE \
		--add-section .notices=../NOTICES.md \
		--add-section .gpl3=../COPYING.GPLv3 $@

run demo: $(BUILD)/replay
	$(BUILD)/replay

$(BUILD)/replay: replay.c $(COMMON) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -I. replay.c $(COMMON) $(LDFLAGS) -lm -o $@

test: $(BUILD)/test-flight $(BUILD)/test-http $(BUILD)/test-game-tick $(BUILD)/replay
	$(BUILD)/test-flight
	$(BUILD)/test-http
	$(BUILD)/test-game-tick
	$(BUILD)/replay

$(BUILD)/test-flight: tests/test_flight.c $(COMMON) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -I. tests/test_flight.c $(COMMON) $(LDFLAGS) -lm -o $@

$(BUILD)/test-http: tests/test_http.c http.c http.h $(COMMON) game_flight_tick.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -I. tests/test_http.c http.c $(COMMON) game_flight_tick.c $(LDFLAGS) -lm -o $@

$(BUILD)/test-game-tick: tests/test_game_tick.c http.c http.h $(GAME_COMMON) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -I. tests/test_game_tick.c http.c $(GAME_COMMON) $(LDFLAGS) -lm -o $@

clean:
	$(RM) $(SOURCE_BUNDLE) $(SOURCE_BUNDLE).tmp
	$(RM) $(ELF) $(BUILD)/game_cave.o $(BUILD)/game_cave.elf $(BUILD)/game_cave.bin $(CAVE_BLOB_HDR) \
	      $(BUILD)/replay $(BUILD)/test-flight $(BUILD)/test-http $(BUILD)/test-game-tick
