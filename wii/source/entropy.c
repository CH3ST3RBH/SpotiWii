// Random numbers for encryption. The Wii gives homebrew no random number
// generator, so this mixes the tiny, unpredictable differences in how long
// memory, disc-chip and thread operations take. Each output byte is backed by
// 64 timing samples, and Mbed TLS then hashes the result.
#include <gccore.h>
#include <mbedtls/sha256.h>
#include <ogc/lwp_watchdog.h>
#include <string.h>
#include <unistd.h>

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen) {
	static u8 pool[32];
	static u32 scratch[2048];
	(void)data;
	size_t done = 0;
	while (done < len) {
		u32 samples[256];
		for (u32 i = 0; i < 256; i++) {
			u32 start = gettick();
			u32 at = (start ^ scratch[i]) % 2048;
			scratch[at] += start;
			DCFlushRange(&scratch[at], 32);
			ICInvalidateRange(&scratch[at], 32);
			if (i % 64 == 0)
				usleep(50 + (scratch[at] & 63)); // lets interrupts and threads in
			samples[i] = gettick() ^ (start << 16);
		}
		mbedtls_sha256_context sha;
		mbedtls_sha256_init(&sha);
		mbedtls_sha256_starts_ret(&sha, 0);
		mbedtls_sha256_update_ret(&sha, pool, sizeof(pool));
		mbedtls_sha256_update_ret(&sha, (const u8 *)samples, sizeof(samples));
		u64 now = gettime();
		mbedtls_sha256_update_ret(&sha, (const u8 *)&now, sizeof(now));
		mbedtls_sha256_finish_ret(&sha, pool);
		mbedtls_sha256_free(&sha);
		size_t take = len - done < 4 ? len - done : 4; // 64 samples per byte
		memcpy(output + done, pool, take);
		done += take;
	}
	*olen = done;
	return 0;
}
