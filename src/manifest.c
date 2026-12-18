#include "bd_internal.h"

#include <ctype.h>

int bd_valid_snapname(const char *name) {
    if (!name || !*name) return 0;
    size_t n = strlen(name);
    if (n > 120) return 0;
    if (name[0] == '.') return 0;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!(isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.')) return 0;
    }
    if (strstr(name, "..")) return 0;
    return 1;
}

char *bd_snap_path(const char *repo, const char *name, char *buf, size_t cap) {
    if (!bd_valid_snapname(name)) return NULL;
    snprintf(buf, cap, "%s/snapshots/%s", repo, name);
    return buf;
}

void bd_manifest_free(bd_manifest_t *m) {
    if (!m) return;
    for (int i = 0; i < m->nfiles; i++) free(m->files[i].hashes);
    free(m->files);
    memset(m, 0, sizeof *m);
}

int bd_manifest_add_file(bd_manifest_t *m, const char *path, long size, uint32_t crc,
                         const char *hashes, int nchunks) {
    if (m->nfiles == m->cap) {
        int ncap = m->cap ? m->cap * 2 : 16;
        bd_file_t *nf = realloc(m->files, sizeof(*nf) * (size_t)ncap);
        if (!nf) return -1;
        m->files = nf;
        m->cap = ncap;
    }
    bd_file_t *f = &m->files[m->nfiles];
    memset(f, 0, sizeof *f);
    snprintf(f->path, sizeof f->path, "%s", path);
    f->size = size;
    f->crc = crc;
    f->nchunks = nchunks;
    f->hashes = malloc((size_t)nchunks * 65 + 1);
    if (!f->hashes) return -1;
    if (nchunks > 0 && hashes) memcpy(f->hashes, hashes, (size_t)nchunks * 65);
    f->hashes[(size_t)nchunks * 65] = 0;
    m->nfiles++;
    return 0;
}

static void sb_add(char **buf, size_t *len, size_t *cap, const char *s, size_t n) {
    if (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 1024;
        while (nc < *len + n + 1) nc *= 2;
        char *nb = realloc(*buf, nc);
        if (!nb) return;
        *buf = nb;
        *cap = nc;
    }
    memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = 0;
}

char *bd_manifest_serialize(const bd_manifest_t *m, size_t *outlen) {
    char *buf = NULL;
    size_t len = 0, cap = 0;
    char line[BD_MAX_PATH + 128];
    int n = snprintf(line, sizeof line, BD_MANIFEST_HEADER "%s\n", m->name);
    if (n <= 0 || (size_t)n >= sizeof line) return NULL;
    sb_add(&buf, &len, &cap, line, (size_t)n);
    for (int i = 0; i < m->nfiles; i++) {
        const bd_file_t *f = &m->files[i];
        n = snprintf(line, sizeof line, "F %ld %08x %d %s\n", f->size, f->crc, f->nchunks, f->path);
        if (n <= 0 || (size_t)n >= sizeof line) {
            free(buf);
            return NULL;
        }
        sb_add(&buf, &len, &cap, line, (size_t)n);
        for (int k = 0; k < f->nchunks; k++) {
            n = snprintf(line, sizeof line, "C %s\n", f->hashes + (size_t)k * 65);
            sb_add(&buf, &len, &cap, line, (size_t)n);
        }
    }
    n = snprintf(line, sizeof line, "END %08x\n", bd_crc32(buf, len));
    sb_add(&buf, &len, &cap, line, (size_t)n);
    if (outlen) *outlen = len;
    return buf;
}

static int parse_crc_hex(const char *s, uint32_t *out) {
    if (strlen(s) != 8) return -1;
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return -1;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return 0;
}

static int safe_relpath(const char *p) {
    size_t n = strlen(p);
    if (n == 0 || n >= BD_MAX_PATH) return 0;
    if (p[0] == '/') return 0;
    if (p[n - 1] == '/') return 0;
    if (strstr(p, "//")) return 0;
    for (size_t i = 0; i + 1 < n; i++)
        if (p[i] == '.' && p[i + 1] == '.') return 0;
    return 1;
}

int bd_manifest_parse(const char *buf, size_t len, bd_manifest_t *out) {
    memset(out, 0, sizeof *out);
    if (!buf || len == 0 || len > 64 * 1024 * 1024) return -1;
    /* Locate the END line and verify the CRC over everything before it. */
    const char *end = NULL;
    size_t pos = 0, endpos = 0;
    while (pos < len) {
        size_t ls = pos;
        while (pos < len && buf[pos] != '\n') pos++;
        if (pos >= len) return -1; /* every line must be newline terminated */
        size_t ll = pos - ls;
        pos++;
        if (ll >= 4 && memcmp(buf + ls, "END ", 4) == 0) {
            end = buf + ls;
            endpos = ls;
            break;
        }
    }
    if (!end) return -1;
    char endline[32];
    size_t elen = (size_t)((buf + len) - end);
    if (elen != 13 || end[12] != '\n') return -1;
    memcpy(endline, end, 13);
    endline[12] = 0;
    uint32_t want = 0;
    if (parse_crc_hex(endline + 4, &want) != 0) return -1;
    if (bd_crc32(buf, endpos) != want) return -1;

    pos = 0;
    int first = 1;
    bd_file_t *cur = NULL;
    int remaining = 0;
    while (pos < endpos) {
        size_t ls = pos;
        while (pos < endpos && buf[pos] != '\n') pos++;
        size_t ll = pos - ls;
        pos++;
        if (first) {
            if (ll <= sizeof(BD_MANIFEST_HEADER) - 1 ||
                memcmp(buf + ls, BD_MANIFEST_HEADER, sizeof(BD_MANIFEST_HEADER) - 1) != 0)
                goto bad;
            char name[128];
            size_t nl = ll - (sizeof(BD_MANIFEST_HEADER) - 1);
            if (nl == 0 || nl >= sizeof name) goto bad;
            memcpy(name, buf + ls + sizeof(BD_MANIFEST_HEADER) - 1, nl);
            name[nl] = 0;
            if (!bd_valid_snapname(name)) goto bad;
            snprintf(out->name, sizeof out->name, "%s", name);
            first = 0;
            continue;
        }
        if (remaining > 0) {
            if (ll != 66 || buf[ls] != 'C' || buf[ls + 1] != ' ') goto bad;
            char h[65];
            memcpy(h, buf + ls + 2, 64);
            h[64] = 0;
            if (!bd_is_hex64(h)) goto bad;
            int k = cur->nchunks - remaining;
            memcpy(cur->hashes + (size_t)k * 65, h, 65);
            remaining--;
            continue;
        }
        if (ll < 3 || buf[ls] != 'F' || buf[ls + 1] != ' ') goto bad;
        /* F <size> <crc8> <nchunks> <path> */
        char tmp[BD_MAX_PATH];
        if (ll >= sizeof tmp) goto bad;
        memcpy(tmp, buf + ls + 2, ll - 2);
        tmp[ll - 2] = 0;
        char *sp1 = strchr(tmp, ' ');
        if (!sp1) goto bad;
        *sp1 = 0;
        char *sp2 = strchr(sp1 + 1, ' ');
        if (!sp2) goto bad;
        *sp2 = 0;
        char *sp3 = strchr(sp2 + 1, ' ');
        if (!sp3) goto bad;
        *sp3 = 0;
        char *endp = NULL;
        long size = strtol(tmp, &endp, 10);
        if (endp == tmp || *endp || size < 0 || size > BD_MAX_FILE_SIZE) goto bad;
        uint32_t crc = 0;
        if (parse_crc_hex(sp1 + 1, &crc) != 0) goto bad;
        long nc = strtol(sp2 + 1, &endp, 10);
        if (endp == sp2 + 1 || *endp || nc < 0 || nc > BD_MAX_CHUNKS_PER_FILE) goto bad;
        const char *path = sp3 + 1;
        if (!safe_relpath(path)) goto bad;
        if (out->nfiles >= 100000) goto bad;
        if (bd_manifest_add_file(out, path, size, crc, NULL, (int)nc) != 0) goto bad;
        cur = &out->files[out->nfiles - 1];
        remaining = (int)nc;
    }
    if (first || remaining != 0) goto bad;
    return 0;
bad:
    bd_manifest_free(out);
    return -1;
}
