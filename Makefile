CC ?= cc
PYTHON ?= python3
BUILD ?= build
DIST ?= dist
TIFF_CFLAGS ?= $(shell pkg-config --cflags libtiff-4)
TIFF_LIBS ?= $(shell pkg-config --libs libtiff-4)
CUPS_LIBS ?= -lcups
CFLAGS ?= -O2
CPPFLAGS += -Isrc -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE
WARNINGS = -Wall -Wextra -Wno-deprecated-declarations
CORE_LIBS = $(TIFF_LIBS) $(CUPS_LIBS) -lz -lm
OBJECTS = $(BUILD)/target.o $(BUILD)/printer.o
APP = $(BUILD)/Profiling Print.app

.PHONY: all mac release check clean

all: $(BUILD)/profiling-print

$(BUILD):
	mkdir -p "$@"

$(BUILD)/%.o: src/%.c src/target.h src/printer.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(TIFF_CFLAGS) $(CFLAGS) $(WARNINGS) -std=c11 -c "$<" -o "$@"

$(BUILD)/profiling-print: $(OBJECTS) $(BUILD)/main.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o "$@" $^ $(CORE_LIBS)

$(BUILD)/App.o: mac/App.m src/target.h src/printer.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -fobjc-arc -c "$<" -o "$@"

$(BUILD)/ProfilingPrint: $(OBJECTS) $(BUILD)/App.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o "$@" $^ $(CORE_LIBS) -framework AppKit -framework Foundation -framework ImageIO -framework CoreGraphics

mac: $(BUILD)/ProfilingPrint $(BUILD)/profiling-print
	mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Resources"
	cp mac/Info.plist "$(APP)/Contents/Info.plist"
	cp mac/AppIcon.icns "$(APP)/Contents/Resources/AppIcon.icns"
	cp LICENSE "$(APP)/Contents/Resources/Profiling-Print-License.txt"
	cp $(BUILD)/ProfilingPrint $(BUILD)/profiling-print "$(APP)/Contents/MacOS/"
ifneq ($(strip $(TIFF_LICENSE)),)
	cp "$(TIFF_LICENSE)" "$(APP)/Contents/Resources/LibTIFF-License.md"
endif
	codesign --force --sign - "$(APP)/Contents/MacOS/profiling-print"
	codesign --force --sign - "$(APP)"

release:
	+BUILD="$(BUILD)" DIST="$(DIST)" TIFF_ARCHIVE="$(TIFF_ARCHIVE)" MAKE="$(MAKE)" /bin/sh mac/release.sh

$(BUILD)/test-printer: tests/printer.c $(OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -std=c11 $(LDFLAGS) -o "$@" $^ $(CORE_LIBS)

check: $(BUILD)/profiling-print $(BUILD)/test-printer
	$(PYTHON) tests/target.py "$(BUILD)/profiling-print"
	"$(BUILD)/test-printer"

clean:
	rm -rf "$(BUILD)"
