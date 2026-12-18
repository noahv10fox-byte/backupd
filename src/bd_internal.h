#ifndef BD_INTERNAL_H
#define BD_INTERNAL_H

#include "backupd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BD_CHUNK_MAGIC "BDC2"
#define BD_MANIFEST_HEADER "BDSNAP1 "

/* Chunk file layout: magic(4) flags(1) nonce(12) tag(16) ciphertext */
#define BD_CHUNK_HDR 33
#define BD_FLAG_COMPRESSED 0x01

#define BD_MAX_FILE_SIZE (1024L * 1024L * 1024L)
#define BD_MAX_CHUNKS_PER_FILE (1024 * 1024)

static inline void *bd_alloc(size_t n) {
    void *p = malloc(n ? n : 1);
    return p;
}

#endif
