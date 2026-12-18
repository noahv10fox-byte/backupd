#include "bd_internal.h"

#include <sys/stat.h>
#include <unistd.h>

int bd_repo_init(const char *repo) {
    char p[BD_MAX_PATH + 32];
    if (bd_mkdir_p(repo) != 0) return -1;
    snprintf(p, sizeof p, "%s/chunks", repo);
    if (bd_mkdir_p(p) != 0) return -1;
    snprintf(p, sizeof p, "%s/snapshots", repo);
    if (bd_mkdir_p(p) != 0) return -1;
    return 0;
}

static void chunk_path(const char *repo, const char *hash, char *buf, size_t cap) {
    snprintf(buf, cap, "%s/chunks/%c%c/%s", repo, hash[0], hash[1], hash);
}

int bd_chunk_exists(const char *repo, const char *hash) {
    char path[BD_MAX_PATH + 128];
    chunk_path(repo, hash, path, sizeof path);
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int bd_chunk_store(bd_ctx_t *ctx, const unsigned char *data, size_t len, char hash[65], int *stored) {
    unsigned char d[32];
    if (bd_sha256(data, len, d) != 0) return -1;
    bd_hex(d, 32, hash);
    if (stored) *stored = 0;
    if (bd_chunk_exists(ctx->repo, hash)) return 0;

    unsigned char *comp = NULL, *body = NULL;
    size_t clen = 0, blen = 0;
    unsigned char flags = 0;
    if (len > 16 && bd_lz_compress(data, len, &comp, &clen) == 0) {
        if (clen < len) {
            flags = BD_FLAG_COMPRESSED;
            body = comp;
            blen = clen;
        } else {
            free(comp);
        }
    }
    if (!body) {
        body = (unsigned char *)data;
        blen = len;
    }
    unsigned char *payload = malloc(blen + 1);
    if (!payload) {
        if (flags & BD_FLAG_COMPRESSED) free(body);
        return -1;
    }
    payload[0] = flags;
    if (blen) memcpy(payload + 1, body, blen);
    if (flags & BD_FLAG_COMPRESSED) free(body);

    unsigned char *enc = NULL;
    size_t enclen = 0;
    int rc = bd_encrypt(ctx->key, payload, blen + 1, &enc, &enclen);
    free(payload);
    if (rc != 0) return -1;

    char dir[BD_MAX_PATH + 64], path[BD_MAX_PATH + 128];
    snprintf(dir, sizeof dir, "%s/chunks/%c%c", ctx->repo, hash[0], hash[1]);
    if (bd_mkdir_p(dir) != 0) {
        free(enc);
        return -1;
    }
    chunk_path(ctx->repo, hash, path, sizeof path);
    rc = bd_write_file_atomic(path, enc, enclen);
    free(enc);
    if (rc != 0) return -1;
    if (stored) *stored = 1;
    return 0;
}

int bd_chunk_get(bd_ctx_t *ctx, const char *hash, unsigned char **out, size_t *outlen) {
    if (!bd_is_hex64(hash)) return -1;
    char path[BD_MAX_PATH + 128];
    chunk_path(ctx->repo, hash, path, sizeof path);
    size_t len = 0;
    char *raw = bd_slurp(path, &len);
    if (!raw) return -1;
    unsigned char *pt = NULL;
    size_t ptlen = 0;
    int rc = bd_decrypt(ctx->key, (const unsigned char *)raw, len, &pt, &ptlen);
    free(raw);
    if (rc != 0 || ptlen < 1) {
        free(pt);
        return -1;
    }
    unsigned char flags = pt[0];
    unsigned char *data = NULL;
    size_t dlen = 0;
    if (flags & BD_FLAG_COMPRESSED) {
        if (bd_lz_decompress(pt + 1, ptlen - 1, &data, &dlen, BD_MAX_CHUNK) != 0) {
            free(pt);
            return -1;
        }
    } else {
        data = malloc(ptlen - 1 ? ptlen - 1 : 1);
        if (!data) {
            free(pt);
            return -1;
        }
        memcpy(data, pt + 1, ptlen - 1);
        dlen = ptlen - 1;
    }
    free(pt);
    if (dlen > BD_MAX_CHUNK) {
        free(data);
        return -1;
    }
    unsigned char h[32];
    char hx[65];
    if (bd_sha256(data, dlen, h) != 0) {
        free(data);
        return -1;
    }
    bd_hex(h, 32, hx);
    if (strcmp(hx, hash) != 0) {
        free(data);
        return -1;
    }
    *out = data;
    *outlen = dlen;
    return 0;
}
