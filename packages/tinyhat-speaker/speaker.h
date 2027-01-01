#pragma once

#include <fcntl.h>
#include <linux/input.h>
#include <sched.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

static inline int tinyhat_speaker_file(const char *name, int flags)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char path[256];
	if (!dir || snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path)
		return -1;
	return open(path, flags | O_CLOEXEC, 0600);
}

static inline int tinyhat_speaker_open(void)
{
	return tinyhat_speaker_file("tinyhat-speaker", O_WRONLY);
}

static inline bool tinyhat_speaker_write(int fd, int hz)
{
	struct input_event e;
	memset(&e, 0, sizeof e);
	e.type = EV_SND;
	e.code = SND_TONE;
	e.value = hz;
	return write(fd, &e, sizeof e) == (ssize_t)sizeof e;
}

static inline bool tinyhat_speaker_free(int fd)
{
	if (flock(fd, LOCK_SH | LOCK_NB))
		return false;
	flock(fd, LOCK_UN);
	return true;
}

static inline bool tinyhat_speaker(int hz);

static inline void tinyhat_speaker_stop(void)
{
	tinyhat_speaker(0);
}

static inline bool tinyhat_speaker(int hz)
{
	static int fd = -1, now, refused;
	static bool registered;
	if (hz < 20 || hz > 20000)
		hz = 0;
	if (hz && hz == refused)
		return false;
	refused = 0;
	if (hz == now)
		return now > 0;
	if (hz) {
		int next = tinyhat_speaker_open();
		bool ours = false;
		if (next >= 0 && now) {
			close(next);
			ours = true;
		} else if (next >= 0) {
			fd = next;
			for (int i = 0; i < 4 && !ours; i++) {
				ours = !flock(fd, LOCK_EX | LOCK_NB);
				if (!ours)
					sched_yield();
			}
		}
		if (ours && tinyhat_speaker_write(fd, hz)) {
			now = hz;
			if (!registered)
				registered = !atexit(tinyhat_speaker_stop);
			return true;
		}
		refused = hz;
	}
	if (fd >= 0) {
		if (now)
			tinyhat_speaker_write(fd, 0);
		close(fd);
	}
	fd = -1;
	now = 0;
	return false;
}
