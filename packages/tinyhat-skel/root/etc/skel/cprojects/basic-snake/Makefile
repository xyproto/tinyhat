FBC = fbc

snake: main.bas
	$(FBC) -x $@ main.bas

run: snake
	./snake

clean:
	rm -f snake

.PHONY: run clean
