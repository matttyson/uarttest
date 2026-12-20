# Linux.  make: builds uarthost.  make uarttest.img: a floppy image with the guest programs (needs mtools).
# make guest DDK=/path/to/3790.1830: builds the guest programs with the DDK in wine (see makefile).
CFLAGS ?= -O2 -Wall

uarthost: uarthost.c packet.h
	$(CC) $(CFLAGS) -o $@ uarthost.c

guest:
	@test -n "$(DDK)" || { echo "make guest DDK=/path/to/3790.1830"; exit 1; }
	env -u MAKEFLAGS -u MFLAGS -u MAKELEVEL wine "$(DDK)/bin/x86/nmake.exe" /nologo /f makefile "DDK=$$(winepath -w '$(DDK)')"

uarttest.img: UARTID.EXE UARTTEST.EXE UARTNT.EXE
	rm -f $@
	mformat -C -f 1440 -v UARTTEST -i $@ ::
	mcopy -i $@ $^ ::

clean:
	rm -f uarthost uarttest.img *.OBJ

.PHONY: guest clean
