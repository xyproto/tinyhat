#define _GNU_SOURCE
#define XXH_INLINE_ALL
#include <dlfcn.h>
#include <fcntl.h>
#include <lzma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xxhash.h>

typedef lzma_ret encode_fn(lzma_filter *, lzma_check, const lzma_allocator *, const uint8_t *, size_t, uint8_t *, size_t *, size_t);

static void entry_path(char *path, size_t size, const char *dir, const lzma_filter *filters, lzma_check check, const uint8_t *in,
		       size_t in_size, size_t room)
{
	uint64_t opts[4 + 10 * LZMA_FILTERS_MAX] = {lzma_version_number(), check, room, in_size};
	size_t n = 4;
	for (int i = 0; i < LZMA_FILTERS_MAX && filters[i].id != LZMA_VLI_UNKNOWN; i++) {
		opts[n++] = filters[i].id;
		if (filters[i].id == LZMA_FILTER_LZMA2) {
			const lzma_options_lzma *o = filters[i].options;
			const uint64_t v[] = {o->dict_size, o->lc, o->lp, o->pb, o->mode, o->nice_len, o->mf, o->depth, o->preset_dict_size};
			memcpy(opts + n, v, sizeof v);
			n += sizeof v / sizeof *v;
		} else if (filters[i].options) {
			opts[n++] = ((const lzma_options_bcj *)filters[i].options)->start_offset;
		}
	}
	XXH128_hash_t h = XXH3_128bits_withSeed(in, in_size, XXH3_64bits(opts, n * sizeof *opts));
	snprintf(path, size, "%s/%02x/%014llx%016llx", dir, (unsigned)(h.high64 >> 56), (unsigned long long)h.high64 & 0xffffffffffffffULL,
		 (unsigned long long)h.low64);
}

static int load(const char *path, uint8_t *out, size_t room, size_t *got)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	int ok = fstat(fd, &st) == 0 && (size_t)st.st_size <= room;
	for (*got = 0; ok && *got < (size_t)st.st_size;) {
		ssize_t n = read(fd, out + *got, (size_t)st.st_size - *got);
		ok = n > 0;
		*got += ok ? (size_t)n : 0;
	}
	if (ok)
		futimens(fd, NULL);
	close(fd);
	return ok;
}

static void store(const char *path, const uint8_t *data, size_t size)
{
	char tmp[4200], *slash;
	snprintf(tmp, sizeof tmp, "%s.XXXXXX", path);
	slash = strrchr(tmp, '/');
	*slash = '\0';
	mkdir(tmp, 0755);
	*slash = '/';
	int fd = mkostemp(tmp, O_CLOEXEC);
	if (fd < 0)
		return;
	size_t done = 0;
	while (done < size) {
		ssize_t n = write(fd, data + done, size - done);
		if (n <= 0)
			break;
		done += (size_t)n;
	}
	if (close(fd) != 0 || done != size || rename(tmp, path) != 0)
		unlink(tmp);
}

lzma_ret lzma_stream_buffer_encode(lzma_filter *filters, lzma_check check, const lzma_allocator *allocator, const uint8_t *in, size_t in_size,
				   uint8_t *out, size_t *out_pos, size_t out_size)
{
	static encode_fn *real;
	if (!real)
		real = (encode_fn *)dlsym(RTLD_NEXT, "lzma_stream_buffer_encode");
	const char *dir = getenv("XZCACHE_DIR");
	char path[4096];
	size_t got, start = *out_pos;
	if (!dir || !*dir)
		return real(filters, check, allocator, in, in_size, out, out_pos, out_size);
	entry_path(path, sizeof path, dir, filters, check, in, in_size, out_size - start);
	if (load(path, out + start, out_size - start, &got)) {
		if (!got)
			return LZMA_BUF_ERROR;
		*out_pos = start + got;
		return LZMA_OK;
	}
	lzma_ret ret = real(filters, check, allocator, in, in_size, out, out_pos, out_size);
	if (ret == LZMA_OK)
		store(path, out + start, *out_pos - start);
	else if (ret == LZMA_BUF_ERROR)
		store(path, out, 0);
	return ret;
}
