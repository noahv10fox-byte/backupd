#include "bd_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---------------- manifest loading ---------------- */

static int load_manifest(const char *repo, const char *name, bd_manifest_t *m) {
    char path[BD_MAX_PATH + 160];
    if (!bd_snap_path(repo, name, path, sizeof path)) return -1;
    size_t len = 0;
    char *buf = bd_slurp(path, &len);
    if (!buf) return -1;
    int rc = bd_manifest_parse(buf, len, m);
    free(buf);
    return rc;
}

/* ---------------- backup ---------------- */

typedef struct {
    char **paths;
    int n, cap;
} pathlist_t;

static void pl_add(pathlist_t *pl, const char *p) {
    if (pl->n == pl->cap) {
        int nc = pl->cap ? pl->cap * 2 : 32;
        char **np = realloc(pl->paths, sizeof(char *) * (size_t)nc);
        if (!np) return;
        pl->paths = np;
        pl->cap = nc;
    }
    pl->paths[pl->n++] = strdup(p);
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void walk(const char *base, const char *cur, pathlist_t *pl) {
    char dirpath[BD_MAX_PATH];
    if (cur[0])
        snprintf(dirpath, sizeof dirpath, "%s/%s", base, cur);
    else
        snprintf(dirpath, sizeof dirpath, "%s", base);
    DIR *d = opendir(dirpath);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char rel[BD_MAX_PATH], full[BD_MAX_PATH + 300];
        if (cur[0])
            snprintf(rel, sizeof rel, "%s/%s", cur, de->d_name);
        else
            snprintf(rel, sizeof rel, "%s", de->d_name);
        snprintf(full, sizeof full, "%s/%s", base, rel);
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            walk(base, rel, pl);
        } else if (S_ISREG(st.st_mode)) {
            pl_add(pl, rel);
        }
    }
    closedir(d);
}

static int backup_file(bd_ctx_t *ctx, const char *src, const char *rel, bd_manifest_t *m,
                       int *new_chunks, int *total_chunks) {
    char full[BD_MAX_PATH + 300];
    snprintf(full, sizeof full, "%s/%s", src, rel);
    size_t len = 0;
    char *data = bd_slurp(full, &len);
    if (!data) return -1;
    uint32_t crc = bd_crc32(data, len);
    size_t pos = 0, clen = 0;
    int n = 0, cap = 0;
    char *hashes = NULL;
    while (pos < len) {
        bd_chunk_bounds((const unsigned char *)data, len, &pos, &clen);
        if (clen == 0) break;
        char h[65];
        int stored = 0;
        if (bd_chunk_store(ctx, (const unsigned char *)data + pos, clen, h, &stored) != 0) {
            free(hashes);
            free(data);
            return -1;
        }
        if (stored) (*new_chunks)++;
        (*total_chunks)++;
        if (n == cap) {
            cap = cap ? cap * 2 : 8;
            char *nh = realloc(hashes, (size_t)cap * 65);
            if (!nh) {
                free(hashes);
                free(data);
                return -1;
            }
            hashes = nh;
        }
        memcpy(hashes + (size_t)n * 65, h, 65);
        n++;
        pos += clen;
    }
    int rc = bd_manifest_add_file(m, rel, (long)len, crc, hashes, n);
    free(hashes);
    free(data);
    return rc;
}

int bd_backup(const char *src, const char *repo, const char *snapname, const char *pass) {
    if (!bd_valid_snapname(snapname)) {
        fprintf(stderr, "backupd: invalid snapshot name '%s'\n", snapname ? snapname : "");
        return 1;
    }
    struct stat st;
    if (stat(src, &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "backupd: source '%s' is not a directory\n", src);
        return 1;
    }
    bd_ctx_t ctx;
    if (bd_crypto_init(&ctx, repo, pass) != 0) {
        fprintf(stderr, "backupd: cannot open repository '%s'\n", repo);
        return 1;
    }
    char spath[BD_MAX_PATH + 160];
    bd_snap_path(repo, snapname, spath, sizeof spath);
    if (access(spath, F_OK) == 0) {
        fprintf(stderr, "backupd: snapshot '%s' already exists\n", snapname);
        return 1;
    }
    pathlist_t pl;
    memset(&pl, 0, sizeof pl);
    walk(src, "", &pl);
    if (pl.n > 1) qsort(pl.paths, (size_t)pl.n, sizeof(char *), cmp_str);

    bd_manifest_t m;
    memset(&m, 0, sizeof m);
    snprintf(m.name, sizeof m.name, "%s", snapname);
    int new_chunks = 0, total_chunks = 0;
    long total_bytes = 0;
    int rc = 0;
    for (int i = 0; i < pl.n; i++) {
        if (backup_file(&ctx, src, pl.paths[i], &m, &new_chunks, &total_chunks) != 0) {
            fprintf(stderr, "backupd: failed to back up '%s'\n", pl.paths[i]);
            rc = 1;
            break;
        }
        for (int k = 0; k < m.nfiles; k++) {
            if (strcmp(m.files[k].path, pl.paths[i]) == 0) total_bytes += m.files[k].size;
        }
    }
    for (int i = 0; i < pl.n; i++) free(pl.paths[i]);
    free(pl.paths);
    if (rc == 0) {
        size_t mlen = 0;
        char *ser = bd_manifest_serialize(&m, &mlen);
        if (!ser || bd_write_file_atomic(spath, ser, mlen) != 0) {
            fprintf(stderr, "backupd: cannot write snapshot manifest\n");
            rc = 1;
        }
        free(ser);
    }
    if (rc == 0) {
        printf("snapshot %s: %d files, %ld bytes, %d chunks (%d new) -> %s\n", snapname, m.nfiles,
               total_bytes, total_chunks, new_chunks, spath);
    }
    bd_manifest_free(&m);
    return rc;
}

/* ---------------- restore ---------------- */

int bd_restore(const char *repo, const char *snapname, const char *outdir, const char *pass) {
    bd_ctx_t ctx;
    if (bd_crypto_init(&ctx, repo, pass) != 0) {
        fprintf(stderr, "backupd: cannot open repository\n");
        return 1;
    }
    bd_manifest_t m;
    if (load_manifest(repo, snapname, &m) != 0) {
        fprintf(stderr, "backupd: snapshot '%s' is missing or corrupt\n", snapname);
        return 1;
    }
    if (bd_mkdir_p(outdir) != 0) {
        fprintf(stderr, "backupd: cannot create '%s'\n", outdir);
        bd_manifest_free(&m);
        return 1;
    }
    int rc = 0;
    for (int i = 0; i < m.nfiles && rc == 0; i++) {
        bd_file_t *f = &m.files[i];
        char outpath[BD_MAX_PATH + 300];
        snprintf(outpath, sizeof outpath, "%s/%s", outdir, f->path);
        char parent[BD_MAX_PATH + 300];
        snprintf(parent, sizeof parent, "%s", outpath);
        char *sl = strrchr(parent, '/');
        if (sl) {
            *sl = 0;
            if (bd_mkdir_p(parent) != 0) {
                rc = 1;
                break;
            }
        }
        char tmp[BD_MAX_PATH + 340];
        snprintf(tmp, sizeof tmp, "%s.part.%ld", outpath, (long)getpid());
        FILE *out = fopen(tmp, "wb");
        if (!out) {
            rc = 1;
            break;
        }
        long written = 0;
        for (int k = 0; k < f->nchunks; k++) {
            unsigned char *data = NULL;
            size_t dlen = 0;
            if (bd_chunk_get(&ctx, f->hashes + (size_t)k * 65, &data, &dlen) != 0) {
                fprintf(stderr, "backupd: chunk %d of '%s' is corrupt or cannot be decrypted\n",
                        k, f->path);
                rc = 1;
                break;
            }
            if (dlen && fwrite(data, 1, dlen, out) != dlen) rc = 1;
            written += (long)dlen;
            free(data);
            if (rc) break;
        }
        fclose(out);
        if (rc == 0) {
            size_t flen = 0;
            char *all = bd_slurp(tmp, &flen);
            if (!all || (long)flen != f->size || bd_crc32(all, flen) != f->crc) {
                fprintf(stderr, "backupd: checksum mismatch for '%s'\n", f->path);
                rc = 1;
            }
            free(all);
            (void)written;
        }
        if (rc == 0) {
            if (rename(tmp, outpath) != 0) rc = 1;
        }
        if (rc != 0) unlink(tmp);
    }
    if (rc == 0) printf("restored %s: %d files -> %s\n", snapname, m.nfiles, outdir);
    bd_manifest_free(&m);
    return rc;
}

/* ---------------- verify ---------------- */

int bd_verify(const char *repo, const char *snapname, const char *pass) {
    bd_ctx_t ctx;
    if (bd_crypto_init(&ctx, repo, pass) != 0) {
        fprintf(stderr, "backupd: cannot open repository\n");
        return 1;
    }
    bd_manifest_t m;
    if (load_manifest(repo, snapname, &m) != 0) {
        fprintf(stderr, "backupd: snapshot '%s' is missing or corrupt\n", snapname);
        return 1;
    }
    int rc = 0;
    long total_chunks = 0;
    for (int i = 0; i < m.nfiles && rc == 0; i++) {
        bd_file_t *f = &m.files[i];
        size_t cap = 4096, len = 0;
        unsigned char *all = malloc(cap);
        if (!all) {
            rc = 1;
            break;
        }
        long size = 0;
        for (int k = 0; k < f->nchunks; k++) {
            unsigned char *data = NULL;
            size_t dlen = 0;
            if (bd_chunk_get(&ctx, f->hashes + (size_t)k * 65, &data, &dlen) != 0) {
                fprintf(stderr, "backupd: chunk %s of '%s' failed verification\n",
                        f->hashes + (size_t)k * 65, f->path);
                rc = 1;
                break;
            }
            total_chunks++;
            while (len + dlen > cap) {
                cap *= 2;
                unsigned char *na = realloc(all, cap);
                if (!na) {
                    rc = 1;
                    break;
                }
                all = na;
            }
            if (rc) {
                free(data);
                break;
            }
            memcpy(all + len, data, dlen);
            len += dlen;
            size += (long)dlen;
            free(data);
        }
        if (rc == 0) {
            if (size != f->size || bd_crc32(all, len) != f->crc) {
                fprintf(stderr, "backupd: file '%s' checksum mismatch\n", f->path);
                rc = 1;
            }
        }
        free(all);
    }
    if (rc == 0)
        printf("verify OK: snapshot %s, %d files, %ld chunks\n", snapname, m.nfiles, total_chunks);
    bd_manifest_free(&m);
    return rc;
}

/* ---------------- prune ---------------- */

static int hash_seen(char **list, int n, const char *h) {
    for (int i = 0; i < n; i++)
        if (strcmp(list[i], h) == 0) return 1;
    return 0;
}

int bd_prune(const char *repo, const char *pass, int dry_run) {
    (void)pass;
    char sdir[BD_MAX_PATH + 32];
    snprintf(sdir, sizeof sdir, "%s/snapshots", repo);
    DIR *d = opendir(sdir);
    if (!d) {
        fprintf(stderr, "backupd: cannot open snapshots directory\n");
        return 1;
    }
    char **refs = NULL;
    int nrefs = 0, caprefs = 0;
    struct dirent *de;
    int rc = 0;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        bd_manifest_t m;
        if (load_manifest(repo, de->d_name, &m) != 0) {
            fprintf(stderr, "backupd: skipping corrupt snapshot '%s'\n", de->d_name);
            continue;
        }
        for (int i = 0; i < m.nfiles; i++) {
            for (int k = 0; k < m.files[i].nchunks; k++) {
                const char *h = m.files[i].hashes + (size_t)k * 65;
                if (hash_seen(refs, nrefs, h)) continue;
                if (nrefs == caprefs) {
                    caprefs = caprefs ? caprefs * 2 : 256;
                    char **nr = realloc(refs, sizeof(char *) * (size_t)caprefs);
                    if (!nr) {
                        rc = 1;
                        break;
                    }
                    refs = nr;
                }
                refs[nrefs++] = strdup(h);
            }
            if (rc) break;
        }
        bd_manifest_free(&m);
        if (rc) break;
    }
    closedir(d);
    if (rc) {
        for (int i = 0; i < nrefs; i++) free(refs[i]);
        free(refs);
        return 1;
    }

    char cdir[BD_MAX_PATH + 32];
    snprintf(cdir, sizeof cdir, "%s/chunks", repo);
    DIR *cd = opendir(cdir);
    int removed = 0;
    long removed_bytes = 0;
    if (cd) {
        struct dirent *sd;
        while ((sd = readdir(cd))) {
            if (sd->d_name[0] == '.') continue;
            char sub[BD_MAX_PATH + 300];
            snprintf(sub, sizeof sub, "%s/%s", cdir, sd->d_name);
            DIR *sdd = opendir(sub);
            if (!sdd) continue;
            struct dirent *ce;
            while ((ce = readdir(sdd))) {
                if (ce->d_name[0] == '.') continue;
                if (hash_seen(refs, nrefs, ce->d_name)) continue;
                char path[BD_MAX_PATH + 400];
                snprintf(path, sizeof path, "%s/%s", sub, ce->d_name);
                struct stat st;
                if (stat(path, &st) == 0) removed_bytes += st.st_size;
                if (!dry_run) unlink(path);
                removed++;
            }
            closedir(sdd);
            if (!dry_run) rmdir(sub);
        }
        closedir(cd);
    }
    printf("prune: %s %d unreferenced chunks (%ld bytes), %d referenced chunks\n",
           dry_run ? "would remove" : "removed", removed, removed_bytes, nrefs);
    for (int i = 0; i < nrefs; i++) free(refs[i]);
    free(refs);
    return 0;
}

/* ---------------- listing and stats ---------------- */

int bd_list(const char *repo) {
    char sdir[BD_MAX_PATH + 32];
    snprintf(sdir, sizeof sdir, "%s/snapshots", repo);
    DIR *d = opendir(sdir);
    if (!d) {
        fprintf(stderr, "backupd: cannot open snapshots directory\n");
        return 1;
    }
    struct dirent *de;
    int count = 0;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char path[BD_MAX_PATH + 300];
        snprintf(path, sizeof path, "%s/%s", sdir, de->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        printf("%-32s %8ld bytes  %ld\n", de->d_name, (long)st.st_size, (long)st.st_mtime);
        count++;
    }
    closedir(d);
    if (count == 0) printf("no snapshots\n");
    return 0;
}

int bd_stats(const char *repo) {
    char cdir[BD_MAX_PATH + 32];
    snprintf(cdir, sizeof cdir, "%s/chunks", repo);
    DIR *cd = opendir(cdir);
    long nchunks = 0, cbytes = 0;
    if (cd) {
        struct dirent *sd;
        while ((sd = readdir(cd))) {
            if (sd->d_name[0] == '.') continue;
            char sub[BD_MAX_PATH + 300];
            snprintf(sub, sizeof sub, "%s/%s", cdir, sd->d_name);
            DIR *sdd = opendir(sub);
            if (!sdd) continue;
            struct dirent *ce;
            while ((ce = readdir(sdd))) {
                if (ce->d_name[0] == '.') continue;
                char path[BD_MAX_PATH + 400];
                snprintf(path, sizeof path, "%s/%s", sub, ce->d_name);
                struct stat st;
                if (stat(path, &st) == 0) {
                    nchunks++;
                    cbytes += st.st_size;
                }
            }
            closedir(sdd);
        }
        closedir(cd);
    }
    char sdir[BD_MAX_PATH + 32];
    snprintf(sdir, sizeof sdir, "%s/snapshots", repo);
    DIR *d = opendir(sdir);
    long nsnaps = 0;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (de->d_name[0] != '.') nsnaps++;
        }
        closedir(d);
    }
    printf("chunks=%ld stored_bytes=%ld snapshots=%ld\n", nchunks, cbytes, nsnaps);
    return 0;
}
