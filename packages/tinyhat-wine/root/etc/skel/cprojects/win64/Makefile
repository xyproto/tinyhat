main.exe: main.c
	winegcc -b x86_64-w64-mingw32 -mwindows -O2 -Wall -o $@ main.c

run: main.exe
	./main.exe

clean:
	rm -f main.exe

.PHONY: run clean
