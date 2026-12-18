#ifndef BACKUPD_H
#define BACKUPD_H

#include <stddef.h>
#include <stdint.h>

#define BD_VERSION "0.2.0"

/* Chunking parameters (content-defined, gear hash). */
#define BD_MIN_CHUNK 2048
#define BD_AVG_CHUNK 8192
#define BD_MAX_CHUNK 65536

#define BD_MAX_PATH 1024
#define BD_MAX_SNAPS 256

typedef struct {
    char repo[BD_MAX_PATH];
    char pass[256];
    unsigned char key[32];
    unsigned char salt[16];
    int has_key;
} bd_ctx_t;

typedef struct {
    char path[BD_MAX_PATH];
    long size;
    uint32_t crc;
    char *hashes; /* n * 1024 bytes, null-terminated hex */
    int nchunks;
    int cap;
} bd_tmp_unused_t;

typedef struct {
    char path[BD_MAX_PATH];
    long size;
    uint32_t crc;
    char *hashes; /* nchunks * 65 bytes, null-terminated hex */
    int nchunks;
} bd_file_t;

typedef struct {
    char name[128];
    bd_file_t *files;
    int nfiles;
    int cap;
} bd_manifest_t;

/* util.c */
uint32_t bd_crc32(const void *data, size_t len);
void bd_hex(const unsigned char *in, size_t n, char *out);
int bd_unhex(const char *hex, unsigned char *out, size_t n);
int bd_mkdir_p(const char *path);
char *bd_slurp(const char *path, size_t *len);
int bd_write_file_atomic(const char *path, const void *data, size_t len);
int bd_is_hex64(const char *s);

/* crypto.c */
int bd_crypto_init(bd_ctx_t *ctx, const char *repo, const char *pass);
void bd_crypto_key(bd_ctx_t *ctx);
int bd_sha256(const void *data, size_t len, unsigned char out[32]);
int bd_random(unsigned char *out, size_t n);
int bd_encrypt(const unsigned char key[32], const unsigned char *pt, size_t ptlen,
               unsigned char **out, size_t *outlen);
int bd_decrypt(const unsigned char key[32], const unsigned char *in, size_t inlen,
               unsigned char **out, size_t *outlen);

/* cdc.c */
void bd_chunk_bounds(const unsigned char *buf, size_t len, size_t *pos, size_t *clen);

/* lz.c */
int bd_lz_compress(const unsigned char *in, size_t inlen, unsigned char **out, size_t *outlen);
int bd_lz_decompress(const unsigned char *in, size_t inlen, unsigned char **out, size_t *outlen,
                     size_t maxout);

/* repo.c */
int bd_repo_init(const char *repo);
int bd_chunk_store(bd_ctx_t *ctx, const unsigned char *data, size_t len, char hash[65], int *stored);
int bd_chunk_get(bd_ctx_t *ctx, const char *hash, unsigned char **out, size_t *outlen);
int bd_chunk_exists(const char *repo, const char *hash);

/* manifest.c */
void bd_manifest_free(bd_manifest_t *m);
int bd_manifest_add_file(bd_manifest_t *m, const char *path, long size, uint32_t crc,
                         const char *hashes, int nchunks);
char *bd_manifest_serialize(const bd_manifest_t *m, size_t *outlen);
int bd_manifest_parse(const char *buf, size_t len, bd_manifest_t *out);
char *bd_snap_path(const char *repo, const char *name, char *buf, size_t cap);
int bd_valid_snapname(const char *name);

/* snapshot.c */
int bd_backup(const char *src, const char *repo, const char *snapname, const char *pass);
int bd_restore(const char *repo, const char *snapname, const char *outdir, const char *pass);
int bd_verify(const char *repo, const char *snapname, const char *pass);
int bd_prune(const char *repo, const char *pass, int dry_run);
int bd_list(const char *repo);
int bd_stats(const char *repo);
int bd_serve(const char *repo, int port);

#endif
