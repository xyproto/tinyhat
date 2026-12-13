CFLAGS += $(TINYHAT_CFLAGS)
LDFLAGS += $(TINYHAT_LDFLAGS)

tiny386_sdl3: sdl3.c $(OBJS)
	$(CC) $(LDFLAGS) $(CFLAGS) $(shell pkg-config --cflags sdl3 libpipewire-0.3) -o $@ $^ $(shell pkg-config --libs sdl3 libpipewire-0.3) $(LIBS)
