// A sound buffer with one writer (network thread) and one reader (audio interrupt).
#pragma once
#include <stdint.h>
#include <string.h>

#define RING_SIZE (1u << 18) // about 1.4 seconds
#define RING_BARRIER() __atomic_thread_fence(__ATOMIC_SEQ_CST)

typedef struct {
	uint8_t data[RING_SIZE];
	volatile uint32_t head; // total bytes written
	volatile uint32_t tail; // total bytes read
} Ring;

static inline uint32_t ring_used(const Ring *r) { return r->head - r->tail; }
static inline uint32_t ring_free(const Ring *r) { return RING_SIZE - ring_used(r); }

// The caller checks ring_free() first.
static inline void ring_write(Ring *r, const void *src, uint32_t len) {
	uint32_t at = r->head % RING_SIZE;
	uint32_t first = len < RING_SIZE - at ? len : RING_SIZE - at;
	memcpy(r->data + at, src, first);
	memcpy(r->data, (const uint8_t *)src + first, len - first);
	RING_BARRIER();
	r->head += len;
}

// The caller checks ring_used() first.
static inline void ring_read(Ring *r, void *dst, uint32_t len) {
	uint32_t at = r->tail % RING_SIZE;
	uint32_t first = len < RING_SIZE - at ? len : RING_SIZE - at;
	RING_BARRIER();
	memcpy(dst, r->data + at, first);
	memcpy((uint8_t *)dst + first, r->data, len - first);
	RING_BARRIER();
	r->tail += len;
}
