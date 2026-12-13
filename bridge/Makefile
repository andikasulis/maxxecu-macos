PREFIX_FTDI := $(shell brew --prefix libftdi)
PREFIX_USB  := $(shell brew --prefix libusb)
# the CLT linker can't always read a newer SDK's stubs; build against the running OS's SDK
OS_MAJOR := $(shell sw_vers -productVersion | cut -d. -f1)
SDK := $(lastword $(sort $(wildcard $(shell xcode-select -p)/SDKs/MacOSX$(OS_MAJOR)*.sdk)))

DLL_SRC := ftd2xx64.c client.c events.c
DLL_HDR := client.h events.h protocol.h

all: ftdi-bridge ftd2xx64.dll

# native macOS helper that owns the USB device
ftdi-bridge: ftdi-bridge.c protocol.h
	cc -O2 -Wall $(if $(SDK),-isysroot $(SDK)) -o $@ ftdi-bridge.c \
	    -I$(PREFIX_FTDI)/include/libftdi1 -I$(PREFIX_USB)/include/libusb-1.0 \
	    -L$(PREFIX_FTDI)/lib -L$(PREFIX_USB)/lib -lftdi1 -lusb-1.0

# 64-bit Windows DLL loaded by MTune (through FTD2XX_NET) under Wine.
# Reproducible: no timestamp, no build paths.
ftd2xx64.dll: $(DLL_SRC) $(DLL_HDR)
	x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-parameter -shared -o $@ $(DLL_SRC) \
	    -lws2_32 -static-libgcc -Wl,--no-insert-timestamp -ffile-prefix-map=$(CURDIR)=.

clean:
	rm -f ftdi-bridge ftd2xx64.dll



# Windows test program for ftd2xx64.dll; see test/ft-test.c
test/ft-test.exe: test/ft-test.c
	x86_64-w64-mingw32-gcc -O2 -Wall -o $@ $< -static-libgcc

.PHONY: all clean
