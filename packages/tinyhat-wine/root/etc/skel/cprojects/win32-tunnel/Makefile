tunnel.exe: tunnel.c
	winegcc -b i686-w64-mingw32 -mwindows -O2 -Wall -o $@ tunnel.c

run: tunnel.exe
	./tunnel.exe

clean:
	rm -f tunnel.exe

.PHONY: run clean
