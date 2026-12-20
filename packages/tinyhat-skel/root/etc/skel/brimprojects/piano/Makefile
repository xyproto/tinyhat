BRIM = brim
CFLAGS = $(shell pkg-config --cflags sdl3 fluidsynth)
LDLIBS = $(shell pkg-config --libs sdl3 fluidsynth)

piano: main.b
	$(BRIM) $(CFLAGS) -o $@ main.b $(LDLIBS)

run: piano
	./piano

clean:
	rm -f piano

.PHONY: run clean
