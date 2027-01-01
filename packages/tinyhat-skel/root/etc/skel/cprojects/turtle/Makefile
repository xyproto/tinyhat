CC = tcc
CFLAGS = -std=c23 $(shell pkg-config --cflags sdl3)
LDLIBS = $(shell pkg-config --libs sdl3)

turtle: main.c
	$(CC) $(CFLAGS) -o $@ main.c $(LDLIBS)

run: turtle
	./turtle

clean:
	rm -f turtle

.PHONY: run clean
