/* oupatch: applies a byte delta of tools/macos/mac_ou_delta.py to OldUnreal's file on the player's Mac (docs/MACOS.md,
 * "First start"). The Mac apps carry no file of OldUnreal's: the first start downloads OldUnreal's disk image and this
 * turns each file our port changes into the changed one.
 *
 *   oupatch <delta> <file>     checks the file's SHA-256 (the one the delta was made from), writes the changed file next
 *                              to it, checks its SHA-256 and moves it into place (mode kept). A file that already is the
 *                              changed one is left alone. Exit status 0 on success, 1 with a message otherwise.
 *
 * Delta format (little endian): "OUD1", old SHA-256 (32 bytes), new SHA-256 (32), new size (u64), run count (u32), then each
 * run: offset (u64), length (u32), the new bytes. The new file is the old one cut or zero-extended to the new size with
 * every run written over it. The runs hold our bytes only, none of OldUnreal's. */
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static unsigned char *slurp(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseeko(f, 0, SEEK_END);
	off_t n = ftello(f);
	fseeko(f, 0, SEEK_SET);
	unsigned char *b = malloc(n > 0 ? (size_t)n : 1);
	if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
		free(b);
		b = NULL;
	}
	fclose(f);
	*size = (size_t)n;
	return b;
}

static void sha(const unsigned char *b, size_t n, unsigned char out[32])
{
	CC_SHA256_CTX c;
	CC_SHA256_Init(&c);
	while (n) {
		CC_LONG k = n > 0x40000000 ? 0x40000000 : (CC_LONG)n;
		CC_SHA256_Update(&c, b, k);
		b += k;
		n -= k;
	}
	CC_SHA256_Final(out, &c);
}

static uint64_t u64(const unsigned char *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | p[i]; return v; }
static uint32_t u32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static int fail(const char *file, const char *why)
{
	fprintf(stderr, "oupatch: %s: %s\n", file, why);
	return 1;
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: oupatch <delta> <file>\n");
		return 2;
	}
	size_t dn, on;
	unsigned char *d = slurp(argv[1], &dn), *old = slurp(argv[2], &on), h[32];
	if (!d)
		return fail(argv[1], strerror(errno));
	if (!old)
		return fail(argv[2], strerror(errno));
	if (dn < 80 || memcmp(d, "OUD1", 4))
		return fail(argv[1], "not a delta");
	sha(old, on, h);
	if (!memcmp(h, d + 36, 32)) {
		printf("%s: already changed\n", argv[2]);
		return 0;
	}
	if (memcmp(h, d + 4, 32))
		return fail(argv[2], "not the file the delta was made for (another OldUnreal release?)");
	uint64_t nn = u64(d + 68);
	uint32_t runs = u32(d + 76);
	unsigned char *b = calloc(nn ? nn : 1, 1);
	if (!b)
		return fail(argv[2], "out of memory");
	memcpy(b, old, on < nn ? on : nn);
	size_t p = 80;
	for (uint32_t i = 0; i < runs; i++) {
		if (p + 12 > dn)
			return fail(argv[1], "cut short");
		uint64_t off = u64(d + p);
		uint32_t len = u32(d + p + 8);
		p += 12;
		if (p + len > dn || off + len > nn)
			return fail(argv[1], "a run outside the file");
		memcpy(b + off, d + p, len);
		p += len;
	}
	if (p != dn)
		return fail(argv[1], "trailing bytes");
	sha(b, nn, h);
	if (memcmp(h, d + 36, 32))
		return fail(argv[2], "the result is not the expected file");
	char tmp[4096];
	snprintf(tmp, sizeof tmp, "%s.ou-new", argv[2]);
	FILE *f = fopen(tmp, "wb");
	if (!f || fwrite(b, 1, nn, f) != nn || fclose(f))
		return fail(tmp, strerror(errno));
	struct stat st;
	if (!stat(argv[2], &st))
		chmod(tmp, st.st_mode & 07777);
	if (rename(tmp, argv[2]))
		return fail(argv[2], strerror(errno));
	printf("%s: changed\n", argv[2]);
	return 0;
}
