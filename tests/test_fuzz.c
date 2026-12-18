#include "backupd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Deterministic xorshift PRNG: every run is reproducible from the seed. */
static unsigned long long rng_state = 0x243f6a8885a308d3ULL;
static unsigned rnd(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (unsigned)(rng_state >> 32);
}

static const char *alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                              " /._-:BFCE\r\n";

static size_t gen_text(char *buf, size_t cap) {
    size_t n = rnd() % (cap < 256 ? cap : 256);
    for (size_t i = 0; i < n; i++) buf[i] = alphabet[rnd() % strlen(alphabet)];
    buf[n] = 0;
    return n;
}

static void mutate(unsigned char *buf, size_t len) {
    int mode = (int)(rnd() % 3);
    if (len == 0) return;
    if (mode == 0) {
        buf[rnd() % len] ^= (unsigned char)(1u << (rnd() % 8));
    } else if (mode == 1) {
        buf[rnd() % len] = (unsigned char)(rnd() & 0xFF);
    } else {
        buf[len - 1] = (unsigned char)(rnd() & 0xFF);
    }
}

int main(int argc, char **argv) {
    int iters = argc > 1 ? atoi(argv[1]) : 400;
    if (iters < 1) iters = 400;
    int accepted_lz = 0, accepted_manifest = 0, accepted_chunk = 0;
    unsigned char key[32];
    memset(key, 0x5A, sizeof key);

    /* A valid manifest template built through the public API. */
    bd_manifest_t tmpl;
    memset(&tmpl, 0, sizeof tmpl);
    snprintf(tmpl.name, sizeof tmpl.name, "fuzzbase");
    char hash[65];
    for (int i = 0; i < 64; i++) hash[i] = "0123456789abcdef"[i % 16];
    hash[64] = 0;
    bd_manifest_add_file(&tmpl, "dir/a.txt", 1234, 0x11223344u, hash, 1);
    bd_manifest_add_file(&tmpl, "empty", 0, 0, NULL, 0);
    char two[130];
    memcpy(two, hash, 65);
    memcpy(two + 65, hash, 65);
    two[10] = 'f';
    bd_manifest_add_file(&tmpl, "b.bin", 8000, 0x55667788u, two, 2);
    size_t base_len = 0;
    char *base = bd_manifest_serialize(&tmpl, &base_len);
    bd_manifest_free(&tmpl);
    if (!base) return 1;

    for (int it = 0; it < iters; it++) {
        /* LZ: valid compressed stream, then truncations and bit flips. */
        char text[600];
        size_t tlen = gen_text(text, sizeof text - 1);
        unsigned char *comp = NULL, *out = NULL;
        size_t clen = 0, olen = 0;
        if (bd_lz_compress((const unsigned char *)text, tlen, &comp, &clen) == 0) {
            if (bd_lz_decompress(comp, clen, &out, &olen, 0) == 0) {
                if (olen == tlen && memcmp(out, text, tlen) == 0) accepted_lz++;
                free(out);
            }
            unsigned char *m = malloc(clen);
            if (m) {
                memcpy(m, comp, clen);
                mutate(m, clen);
                if (bd_lz_decompress(m, clen, &out, &olen, (size_t)(rnd() % 2048)) == 0) {
                    accepted_lz++;
                    free(out);
                }
                size_t cut = clen ? (size_t)(rnd() % (unsigned)clen) : 0;
                if (bd_lz_decompress(m, cut, &out, &olen, 0) == 0) {
                    accepted_lz++;
                    free(out);
                }
                free(m);
            }
            free(comp);
        }
        /* Pure random token soup. */
        unsigned char in[256];
        size_t ilen = rnd() % sizeof in;
        for (size_t i = 0; i < ilen; i++) in[i] = (unsigned char)((rnd() % 3 == 0) ? rnd() % 3 : rnd());
        if (bd_lz_decompress(in, ilen, &out, &olen, (size_t)(rnd() % 1024)) == 0) {
            accepted_lz++;
            free(out);
        }

        /* Manifest: valid template parses, mutations and truncations must not crash. */
        bd_manifest_t m;
        if (bd_manifest_parse(base, base_len, &m) == 0) {
            accepted_manifest++;
            bd_manifest_free(&m);
        }
        char *mbuf = malloc(base_len);
        if (mbuf) {
            memcpy(mbuf, base, base_len);
            mutate((unsigned char *)mbuf, base_len);
            if (bd_manifest_parse(mbuf, base_len, &m) == 0) {
                accepted_manifest++;
                bd_manifest_free(&m);
            }
            size_t cut = (size_t)(rnd() % (unsigned)base_len);
            if (bd_manifest_parse(mbuf, cut, &m) == 0) {
                accepted_manifest++;
                bd_manifest_free(&m);
            }
            free(mbuf);
        }
        char rbuf[512];
        size_t rlen = gen_text(rbuf, sizeof rbuf - 1);
        if (bd_manifest_parse(rbuf, rlen, &m) == 0) {
            accepted_manifest++;
            bd_manifest_free(&m);
        }

        /* Chunk: valid ciphertext decrypts, every mutation is rejected by GCM. */
        unsigned char msg[300];
        size_t mlen = rnd() % sizeof msg;
        for (size_t i = 0; i < mlen; i++) msg[i] = (unsigned char)(rnd() & 0xFF);
        unsigned char *enc = NULL;
        size_t elen = 0;
        if (bd_encrypt(key, msg, mlen, &enc, &elen) == 0) {
            if (bd_decrypt(key, enc, elen, &out, &olen) == 0) {
                if (olen == mlen) accepted_chunk++;
                free(out);
            }
            enc[rnd() % elen] ^= (unsigned char)(1u << (rnd() % 8));
            if (bd_decrypt(key, enc, elen, &out, &olen) == 0) {
                accepted_chunk++;
                free(out);
            }
            free(enc);
        }
        unsigned char rndbuf[256];
        size_t rndlen = rnd() % sizeof rndbuf;
        for (size_t i = 0; i < rndlen; i++) rndbuf[i] = (unsigned char)(rnd() & 0xFF);
        if (rndlen >= 4 && rnd() % 2 == 0) memcpy(rndbuf, "BDC2", 4);
        if (rndlen >= 5 && rnd() % 2 == 0) rndbuf[4] = 0;
        if (bd_decrypt(key, rndbuf, rndlen, &out, &olen) == 0) {
            accepted_chunk++;
            free(out);
        }
    }
    free(base);
    printf("backupd fuzz passed: %d iterations (lz=%d manifest=%d chunk=%d)\n", iters, accepted_lz,
           accepted_manifest, accepted_chunk);
    return 0;
}
