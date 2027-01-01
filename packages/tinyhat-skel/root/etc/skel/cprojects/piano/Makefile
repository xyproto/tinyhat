CC = tcc
CFLAGS = -std=c23 $(shell pkg-config --cflags sdl3 fluidsynth)
LDLIBS = $(shell pkg-config --libs sdl3 fluidsynth)

piano: main.c
	$(CC) $(CFLAGS) -o $@ main.c $(LDLIBS)

run: piano
	./piano

clean:
	rm -f piano

.PHONY: run clean
