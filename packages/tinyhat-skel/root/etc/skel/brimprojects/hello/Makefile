BRIM = brim
CFLAGS = $(shell pkg-config --cflags sdl3)
LDLIBS = $(shell pkg-config --libs sdl3) -lm

hello: main.b
	$(BRIM) $(CFLAGS) -o $@ main.b $(LDLIBS)

run: hello
	./hello

clean:
	rm -f hello

.PHONY: run clean
