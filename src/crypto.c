#include "bd_internal.h"

#include <unistd.h>

/* Minimal OpenSSL 3 ABI declarations: works with or without dev headers. */
typedef struct evp_md_ctx_st EVP_MD_CTX;
typedef struct evp_cipher_ctx_st EVP_CIPHER_CTX;
typedef struct evp_md_st EVP_MD;
typedef struct evp_cipher_st EVP_CIPHER;
extern EVP_MD_CTX *EVP_MD_CTX_new(void);
extern void EVP_MD_CTX_free(EVP_MD_CTX *);
extern const EVP_MD *EVP_sha256(void);
extern int EVP_DigestInit_ex(EVP_MD_CTX *, const EVP_MD *, void *);
extern int EVP_DigestUpdate(EVP_MD_CTX *, const void *, size_t);
extern int EVP_DigestFinal_ex(EVP_MD_CTX *, unsigned char *, unsigned int *);
extern EVP_CIPHER_CTX *EVP_CIPHER_CTX_new(void);
extern void EVP_CIPHER_CTX_free(EVP_CIPHER_CTX *);
extern const EVP_CIPHER *EVP_aes_256_gcm(void);
extern int EVP_EncryptInit_ex(EVP_CIPHER_CTX *, const EVP_CIPHER *, void *, const unsigned char *,
                              const unsigned char *);
extern int EVP_EncryptUpdate(EVP_CIPHER_CTX *, unsigned char *, int *, const unsigned char *, int);
extern int EVP_EncryptFinal_ex(EVP_CIPHER_CTX *, unsigned char *, int *);
extern int EVP_DecryptInit_ex(EVP_CIPHER_CTX *, const EVP_CIPHER *, void *, const unsigned char *,
                              const unsigned char *);
extern int EVP_DecryptUpdate(EVP_CIPHER_CTX *, unsigned char *, int *, const unsigned char *, int);
extern int EVP_DecryptFinal_ex(EVP_CIPHER_CTX *, unsigned char *, int *);
extern int EVP_CIPHER_CTX_ctrl(EVP_CIPHER_CTX *, int, int, void *);
extern int PKCS5_PBKDF2_HMAC(const char *pass, int passlen, const unsigned char *salt,
                             int saltlen, int iter, const EVP_MD *digest, int keylen,
                             unsigned char *out);
extern int RAND_bytes(unsigned char *buf, int num);

#define EVP_CTRL_GCM_SET_IVLEN 0x9
#define EVP_CTRL_GCM_GET_TAG 0x10
#define EVP_CTRL_GCM_SET_TAG 0x11

#define BD_KDF_ITER 20000
#define BD_NONCE 12
#define BD_TAG 16

int bd_sha256(const void *data, size_t len, unsigned char out[32]) {
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx) return -1;
    unsigned int l = 0;
    int ok = EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) == 1 &&
             EVP_DigestUpdate(ctx, data, len) == 1 && EVP_DigestFinal_ex(ctx, out, &l) == 1;
    EVP_MD_CTX_free(ctx);
    return ok ? 0 : -1;
}

int bd_random(unsigned char *out, size_t n) {
    if (RAND_bytes(out, (int)n) == 1) return 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return -1;
    size_t got = fread(out, 1, n, f);
    fclose(f);
    return got == n ? 0 : -1;
}

int bd_crypto_init(bd_ctx_t *ctx, const char *repo, const char *pass) {
    memset(ctx, 0, sizeof *ctx);
    snprintf(ctx->repo, sizeof ctx->repo, "%s", repo);
    snprintf(ctx->pass, sizeof ctx->pass, "%s", pass ? pass : "");
    if (bd_repo_init(repo) != 0) return -1;
    char saltpath[BD_MAX_PATH + 32];
    snprintf(saltpath, sizeof saltpath, "%s/salt", repo);
    size_t slen = 0;
    char *sdata = bd_slurp(saltpath, &slen);
    if (sdata && slen == 32 && bd_unhex(sdata, ctx->salt, 16) == 0) {
        free(sdata);
    } else {
        free(sdata);
        if (bd_random(ctx->salt, 16) != 0) return -1;
        char hex[33];
        bd_hex(ctx->salt, 16, hex);
        if (bd_write_file_atomic(saltpath, hex, 32) != 0) return -1;
    }
    bd_crypto_key(ctx);
    return 0;
}

void bd_crypto_key(bd_ctx_t *ctx) {
    unsigned char k[32];
    memset(k, 0, sizeof k);
    if (PKCS5_PBKDF2_HMAC(ctx->pass, (int)strlen(ctx->pass), ctx->salt, 16, BD_KDF_ITER,
                          EVP_sha256(), 32, k) == 1) {
        memcpy(ctx->key, k, 32);
    }
    ctx->has_key = 1;
    memset(k, 0, sizeof k);
}

/* Format: magic "BDC2" (4) | flags (1) | nonce (12) | tag (16) | ciphertext.
 * The first 5 header bytes are authenticated as AAD. */
int bd_encrypt(const unsigned char key[32], const unsigned char *pt, size_t ptlen,
               unsigned char **out, size_t *outlen) {
    if (ptlen > (size_t)1 << 30) return -1;
    size_t total = BD_CHUNK_HDR + ptlen;
    unsigned char *buf = malloc(total);
    if (!buf) return -1;
    memcpy(buf, BD_CHUNK_MAGIC, 4);
    buf[4] = 0;
    unsigned char nonce[BD_NONCE];
    if (bd_random(nonce, BD_NONCE) != 0) {
        free(buf);
        return -1;
    }
    memcpy(buf + 5, nonce, BD_NONCE);
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    if (!c) {
        free(buf);
        return -1;
    }
    int len = 0, tlen = 0, ok = 0;
    if (EVP_EncryptInit_ex(c, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, BD_NONCE, NULL) == 1 &&
        EVP_EncryptInit_ex(c, NULL, NULL, key, nonce) == 1) {
        int aadlen = 0;
        ok = EVP_EncryptUpdate(c, NULL, &aadlen, buf, 5) == 1;
        if (ok && ptlen > 0) {
            ok = EVP_EncryptUpdate(c, buf + BD_CHUNK_HDR, &len, pt, (int)ptlen) == 1;
        }
        if (ok) ok = EVP_EncryptFinal_ex(c, buf + BD_CHUNK_HDR + len, &tlen) == 1;
        if (ok) {
            unsigned char tag[BD_TAG];
            ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, BD_TAG, tag) == 1;
            if (ok) memcpy(buf + 5 + BD_NONCE, tag, BD_TAG);
        }
    }
    EVP_CIPHER_CTX_free(c);
    if (!ok) {
        free(buf);
        return -1;
    }
    *out = buf;
    *outlen = total;
    return 0;
}

int bd_decrypt(const unsigned char key[32], const unsigned char *in, size_t inlen,
               unsigned char **out, size_t *outlen) {
    if (!in || inlen < BD_CHUNK_HDR) return -1;
    if (memcmp(in, BD_CHUNK_MAGIC, 4) != 0) return -1;
    if (in[4] != 0) return -1;
    size_t ctlen = inlen - BD_CHUNK_HDR;
    unsigned char *buf = malloc(ctlen ? ctlen : 1);
    if (!buf) return -1;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    if (!c) {
        free(buf);
        return -1;
    }
    int len = 0, tlen = 0, ok = 0;
    if (EVP_DecryptInit_ex(c, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, BD_NONCE, NULL) == 1 &&
        EVP_DecryptInit_ex(c, NULL, NULL, key, in + 5) == 1) {
        int aadlen = 0;
        ok = EVP_DecryptUpdate(c, NULL, &aadlen, in, 5) == 1;
        if (ok && ctlen > 0) ok = EVP_DecryptUpdate(c, buf, &len, in + BD_CHUNK_HDR, (int)ctlen) == 1;
        if (ok) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, BD_TAG, (void *)(in + 5 + BD_NONCE)) == 1;
        if (ok) ok = EVP_DecryptFinal_ex(c, buf + len, &tlen) == 1;
    }
    EVP_CIPHER_CTX_free(c);
    if (!ok) {
        free(buf);
        return -1;
    }
    *out = buf;
    *outlen = (size_t)len + (size_t)tlen;
    return 0;
}
