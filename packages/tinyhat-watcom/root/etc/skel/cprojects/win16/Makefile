export WATCOM = /usr/lib/watcom
export INCLUDE = $(WATCOM)/h:$(WATCOM)/h/win
export PATH := $(WATCOM)/bin:$(PATH)

main.exe: main.c
	wcl -q -bt=windows -l=windows -ms -fe=$@ main.c

run: main.exe
	tinywin16 main.exe

clean:
	rm -f main.exe main.o

.PHONY: run clean
