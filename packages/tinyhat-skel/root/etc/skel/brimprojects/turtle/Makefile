BRIM = brim
CFLAGS = $(shell pkg-config --cflags sdl3)
LDLIBS = $(shell pkg-config --libs sdl3) -lm

turtle: main.b
	$(BRIM) $(CFLAGS) -o $@ main.b $(LDLIBS)

run: turtle
	./turtle

clean:
	rm -f turtle

.PHONY: run clean
