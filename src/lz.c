#include "bd_internal.h"

/* Small LZ77 codec.
 * Token stream:
 *   0x00 <len-1:u8> <len literal bytes>       literal run, 1..256 bytes
 *   0x01 <off:u16le> <len-4:u8>                match, offset 1..65535, len 4..259
 *   0x02                                       end of stream
 */

#define LZ_MIN_MATCH 4
#define LZ_MAX_MATCH 259
#define LZ_WINDOW 65535
#define LZ_HASH_BITS 15
#define LZ_HASH_SIZE (1 << LZ_HASH_BITS)

static uint32_t lz_hash(const unsigned char *p) {
    uint32_t v = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    return (v * 2654435761u) >> (32 - LZ_HASH_BITS);
}

int bd_lz_compress(const unsigned char *in, size_t inlen, unsigned char **out, size_t *outlen) {
    if (inlen == 0) {
        unsigned char *z = malloc(1);
        if (!z) return -1;
        z[0] = 2;
        *out = z;
        *outlen = 1;
        return 0;
    }
    size_t cap = inlen + inlen / 64 + 32;
    unsigned char *buf = malloc(cap);
    int32_t *head = malloc(sizeof(int32_t) * LZ_HASH_SIZE);
    if (!buf || !head) {
        free(buf);
        free(head);
        return -1;
    }
    for (int i = 0; i < LZ_HASH_SIZE; i++) head[i] = -1;
    size_t o = 0, pos = 0;
    while (pos < inlen) {
        /* literal run until a useful match is found */
        size_t lit_start = pos;
        size_t lit_len = 0;
        while (pos < inlen && lit_len < 256) {
            if (pos + LZ_MIN_MATCH <= inlen) {
                uint32_t h = lz_hash(in + pos);
                int32_t cand = head[h];
                head[h] = (int32_t)pos;
                if (cand >= 0 && pos - (size_t)cand <= LZ_WINDOW &&
                    memcmp(in + cand, in + pos, LZ_MIN_MATCH) == 0) {
                    /* emit the literal run and the match */
                    if (lit_len > 0) {
                        if (o + 2 + lit_len > cap) {
                            free(buf);
                            free(head);
                            return -1;
                        }
                        buf[o++] = 0;
                        buf[o++] = (unsigned char)(lit_len - 1);
                        memcpy(buf + o, in + lit_start, lit_len);
                        o += lit_len;
                    }
                    size_t off = pos - (size_t)cand;
                    size_t mlen = LZ_MIN_MATCH;
                    while (mlen < LZ_MAX_MATCH && pos + mlen < inlen &&
                           in[cand + mlen] == in[pos + mlen]) {
                        mlen++;
                    }
                    if (o + 4 > cap) {
                        free(buf);
                        free(head);
                        return -1;
                    }
                    buf[o++] = 1;
                    buf[o++] = (unsigned char)(off & 0xFF);
                    buf[o++] = (unsigned char)((off >> 8) & 0xFF);
                    buf[o++] = (unsigned char)(mlen - LZ_MIN_MATCH);
                    /* insert skipped positions into the hash table */
                    for (size_t k = 1; k < mlen && pos + k + LZ_MIN_MATCH <= inlen; k++) {
                        head[lz_hash(in + pos + k)] = (int32_t)(pos + k);
                    }
                    pos += mlen;
                    lit_len = 0;
                    lit_start = pos;
                    continue;
                }
            }
            pos++;
            lit_len++;
        }
        if (lit_len > 0) {
            if (o + 2 + lit_len > cap) {
                free(buf);
                free(head);
                return -1;
            }
            buf[o++] = 0;
            buf[o++] = (unsigned char)(lit_len - 1);
            memcpy(buf + o, in + lit_start, lit_len);
            o += lit_len;
        }
    }
    if (o + 1 > cap) {
        free(buf);
        free(head);
        return -1;
    }
    buf[o++] = 2;
    free(head);
    *out = buf;
    *outlen = o;
    return 0;
}

int bd_lz_decompress(const unsigned char *in, size_t inlen, unsigned char **out, size_t *outlen,
                     size_t maxout) {
    if (!in || inlen == 0) return -1;
    size_t cap = maxout ? (maxout < 4096 ? maxout : 4096) : 4096;
    unsigned char *buf = malloc(cap ? cap : 1);
    if (!buf) return -1;
    size_t o = 0, p = 0;
    int ended = 0;
    while (p < inlen) {
        unsigned char tag = in[p++];
        if (tag == 2) {
            ended = 1;
            break;
        }
        if (tag == 0) {
            if (p >= inlen) goto fail;
            size_t n = (size_t)in[p++] + 1;
            if (p + n > inlen) goto fail;
            if (maxout && o + n > maxout) goto fail;
            if (o + n > cap) {
                while (o + n > cap) cap *= 2;
                unsigned char *nb = realloc(buf, cap);
                if (!nb) goto fail;
                buf = nb;
            }
            memcpy(buf + o, in + p, n);
            o += n;
            p += n;
        } else if (tag == 1) {
            if (p + 3 > inlen) goto fail;
            size_t off = (size_t)in[p] | ((size_t)in[p + 1] << 8);
            p += 2;
            size_t n = (size_t)in[p++] + LZ_MIN_MATCH;
            if (off == 0 || off > o) goto fail;
            if (maxout && o + n > maxout) goto fail;
            if (o + n > cap) {
                while (o + n > cap) cap *= 2;
                unsigned char *nb = realloc(buf, cap);
                if (!nb) goto fail;
                buf = nb;
            }
            for (size_t i = 0; i < n; i++) {
                buf[o + i] = buf[o + i - off];
            }
            o += n;
        } else {
            goto fail;
        }
    }
    if (!ended || p != inlen) goto fail;
    *out = buf;
    *outlen = o;
    return 0;
fail:
    free(buf);
    return -1;
}
