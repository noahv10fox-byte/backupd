#include "bd_internal.h"

/* FastCDC-style content-defined chunking with a 64-bit gear table. */

static uint64_t gear[256];
static int gear_ready = 0;

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static void gear_init(void) {
    uint64_t seed = 0x6261636b75706431ULL; /* "backupd1" */
    for (int i = 0; i < 256; i++) gear[i] = splitmix64(&seed);
    gear_ready = 1;
}

/* Normalised FastCDC masks: the first half of the window (up to the 8 KiB
 * average) uses a stricter 13-bit mask and the second half a looser 11-bit
 * mask, which keeps chunk sizes tighter around the average than a single mask. */
#define MASK_S 0x1FFFu
#define MASK_L 0x07FFu

void bd_chunk_bounds(const unsigned char *buf, size_t len, size_t *pos, size_t *clen) {
    if (!gear_ready) gear_init();
    size_t p = *pos;
    if (p >= len) {
        *clen = 0;
        return;
    }
    size_t remain = len - p;
    if (remain <= BD_MIN_CHUNK) {
        *clen = remain;
        return;
    }
    size_t maxlen = remain < BD_MAX_CHUNK ? remain : BD_MAX_CHUNK;
    size_t normal = maxlen < BD_AVG_CHUNK ? maxlen : BD_AVG_CHUNK;
    uint64_t h = 0;
    size_t i = BD_MIN_CHUNK;
    for (; i < normal; i++) {
        h = (h << 1) + gear[buf[p + i]];
        if ((h & MASK_S) == 0) {
            *clen = i;
            return;
        }
    }
    for (; i < maxlen; i++) {
        h = (h << 1) + gear[buf[p + i]];
        if ((h & MASK_L) == 0) {
            *clen = i;
            return;
        }
    }
    *clen = maxlen;
}
