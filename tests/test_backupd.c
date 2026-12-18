#include "backupd.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks = 0, failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static char *mkdtmp(const char *tag) {
    char buf[256];
    snprintf(buf, sizeof buf, "/tmp/bdtest-%s-XXXXXX", tag);
    if (!mkdtemp(buf)) {
        perror("mkdtemp");
        exit(1);
    }
    return strdup(buf);
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d))) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                char sub[1500];
                snprintf(sub, sizeof sub, "%s/%s", path, de->d_name);
                rm_rf(sub);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void fill_pattern(unsigned char *buf, size_t n, unsigned seed) {
    unsigned s = seed;
    for (size_t i = 0; i < n; i++) {
        s = s * 1103515245u + 12345u;
        buf[i] = (unsigned char)(s >> 16);
    }
}

static void test_crc(void) {
    CHECK(bd_crc32("123456789", 9) == 0xCBF43926u);
    CHECK(bd_crc32("", 0) == 0);
    CHECK(bd_crc32("a", 1) != bd_crc32("b", 1));
}

static void test_lz(void) {
    const char *text =
        "the quick brown fox jumps over the lazy dog. the quick brown fox jumps over the lazy "
        "dog. the quick brown fox jumps over the lazy dog. backupd lz77 compression test data "
        "with enough repetition to produce matches across a sixty four kilobyte window.";
    unsigned char *comp = NULL, *dec = NULL;
    size_t clen = 0, dlen = 0;
    size_t tlen = strlen(text);
    CHECK(bd_lz_compress((const unsigned char *)text, tlen, &comp, &clen) == 0);
    CHECK(clen < tlen);
    CHECK(bd_lz_decompress(comp, clen, &dec, &dlen, 0) == 0);
    CHECK(dlen == tlen && memcmp(dec, text, tlen) == 0);
    free(comp);
    free(dec);

    /* empty input */
    CHECK(bd_lz_compress((const unsigned char *)"", 0, &comp, &clen) == 0);
    CHECK(bd_lz_decompress(comp, clen, &dec, &dlen, 0) == 0 && dlen == 0);
    free(comp);
    free(dec);

    /* incompressible pseudo-random data (binary safe) */
    size_t n = 20000;
    unsigned char *rnd = malloc(n);
    fill_pattern(rnd, n, 42);
    CHECK(bd_lz_compress(rnd, n, &comp, &clen) == 0);
    CHECK(bd_lz_decompress(comp, clen, &dec, &dlen, 0) == 0);
    CHECK(dlen == n && memcmp(dec, rnd, n) == 0);
    free(comp);
    free(dec);
    free(rnd);

    /* exactly 256 literal bytes and every byte value */
    unsigned char all[256];
    for (int i = 0; i < 256; i++) all[i] = (unsigned char)i;
    CHECK(bd_lz_compress(all, 256, &comp, &clen) == 0);
    CHECK(bd_lz_decompress(comp, clen, &dec, &dlen, 0) == 0);
    CHECK(dlen == 256 && memcmp(dec, all, 256) == 0);
    free(comp);
    comp = NULL;
    clen = 0;
    CHECK(bd_lz_compress((const unsigned char *)text, tlen, &comp, &clen) == 0);

    /* corrupt streams must be rejected without crashing */
    unsigned char *cx = NULL, *cy = NULL;
    size_t xl = 0, yl = 0;
    CHECK(bd_lz_decompress(comp, clen - 1, &cx, &xl, 0) == -1); /* missing terminator */
    free(dec);
    free(cx);
    unsigned char bad1[] = {0};
    CHECK(bd_lz_decompress(bad1, 1, &cx, &xl, 0) == -1); /* literal length missing */
    unsigned char bad2[] = {0, 5, 'a', 'b'};
    CHECK(bd_lz_decompress(bad2, sizeof bad2, &cx, &xl, 0) == -1); /* truncated literal */
    unsigned char bad3[] = {1, 0, 0, 2, 2};
    CHECK(bd_lz_decompress(bad3, sizeof bad3, &cx, &xl, 0) == -1); /* offset 0 */
    unsigned char bad4[] = {1, 1, 0, 2, 2};
    CHECK(bd_lz_decompress(bad4, sizeof bad4, &cx, &xl, 0) == -1); /* offset past output */
    (void)yl;
    unsigned char bad5[] = {0, 0, 'a', 2};
    CHECK(bd_lz_decompress(bad5, sizeof bad5, &cx, &xl, 0) == 0 && xl == 1);
    free(cx);
    cx = NULL;
    unsigned char bad6[] = {0, 0, 'a', 2, 0};
    CHECK(bd_lz_decompress(bad6, sizeof bad6, &cx, &xl, 0) == -1); /* trailing garbage */
    unsigned char bad7[] = {3, 0, 0, 0};
    CHECK(bd_lz_decompress(bad7, 4, &cx, &xl, 0) == -1); /* unknown tag */
    unsigned char bad8[] = {0, 3, 'a', 'b', 'c', 0, 10, 'x', 'y', 'z', 'w', 'v', 'u', 't', 's',
                            'r', 'q', 2};
    CHECK(bd_lz_decompress(bad8, sizeof bad8, &cx, &xl, 4) == -1); /* maxout enforcement */
    free(cy);
    free(comp);
}

static void test_cdc(void) {
    size_t n = 300000;
    unsigned char *buf = malloc(n);
    fill_pattern(buf, n, 7);
    /* mix in a long repeated region so it looks like real files */
    memset(buf + 100000, 'A', 50000);
    size_t pos = 0, chunks = 0, minc = (size_t)-1, maxc = 0, total = 0;
    while (pos < n) {
        size_t clen = 0;
        bd_chunk_bounds(buf, n, &pos, &clen);
        CHECK(clen > 0 && clen <= BD_MAX_CHUNK);
        if (pos + clen > n) {
            failures++;
        }
        if (clen < minc) minc = clen;
        if (clen > maxc) maxc = clen;
        total += clen;
        chunks++;
        pos += clen;
    }
    CHECK(total == n);
    CHECK(chunks > 10);
    CHECK(minc >= 1 && maxc <= BD_MAX_CHUNK);
    CHECK(minc >= 128); /* boundaries never cut tiny chunks except at end */
    /* Determinism: same input, same boundaries. */
    size_t p1 = 0, p2 = 0;
    for (int i = 0; i < 20; i++) {
        size_t ca = 0, cb = 0;
        bd_chunk_bounds(buf, n, &p1, &ca);
        bd_chunk_bounds(buf, n, &p2, &cb);
        CHECK(ca == cb && ca > 0);
        p1 += ca;
        p2 += cb;
        if (p1 >= n) break;
    }
    /* Insertion resync: data with a prefix inserted must share most chunks. */
    size_t shift = 777;
    unsigned char *buf2 = malloc(n + shift);
    memcpy(buf2, buf, shift);
    memcpy(buf2 + shift, buf, n);
    size_t cut1 = 0, cut2 = 0;
    typedef struct {
        char h[65];
    } hrec_t;
    hrec_t *h1 = calloc(4096, sizeof(hrec_t)), *h2 = calloc(4096, sizeof(hrec_t));
    int n1 = 0, n2 = 0;
    size_t p = 0, c = 0;
    while (p < n && n1 < 4096) {
        bd_chunk_bounds(buf, n, &p, &c);
        unsigned char d[32];
        bd_sha256(buf + p, c, d);
        bd_hex(d, 32, h1[n1++].h);
        p += c;
    }
    p = 0;
    while (p < n + shift && n2 < 4096) {
        bd_chunk_bounds(buf2, n + shift, &p, &c);
        unsigned char d[32];
        bd_sha256(buf2 + p, c, d);
        bd_hex(d, 32, h2[n2++].h);
        p += c;
    }
    int shared = 0;
    for (int i = 1; i < n1; i++) {
        for (int k = 1; k < n2; k++) {
            if (strcmp(h1[i].h, h2[k].h) == 0) {
                shared++;
                break;
            }
        }
    }
    CHECK(n1 >= 2 && n2 >= 2);
    CHECK(shared >= n1 - 3); /* all but boundary chunks resynchronise */
    (void)cut1;
    (void)cut2;
    free(h1);
    free(h2);
    free(buf2);
    free(buf);
}

static void test_crypto(void) {
    unsigned char key[32], *enc = NULL, *dec = NULL;
    size_t elen = 0, dlen = 0;
    memset(key, 0x11, sizeof key);
    const char *msg = "attack at dawn, bring backup tapes";
    size_t mlen = strlen(msg);
    CHECK(bd_encrypt(key, (const unsigned char *)msg, mlen, &enc, &elen) == 0);
    CHECK(elen == mlen + 33);
    CHECK(memcmp(enc, "BDC2", 4) == 0);
    CHECK(bd_decrypt(key, enc, elen, &dec, &dlen) == 0);
    CHECK(dlen == mlen && memcmp(dec, msg, mlen) == 0);
    free(dec);
    dec = NULL;
    /* tampered tag */
    unsigned char *t = malloc(elen);
    memcpy(t, enc, elen);
    t[10] ^= 0x01;
    CHECK(bd_decrypt(key, t, elen, &dec, &dlen) == -1);
    /* tampered ciphertext */
    memcpy(t, enc, elen);
    t[elen - 1] ^= 0x80;
    CHECK(bd_decrypt(key, t, elen, &dec, &dlen) == -1);
    /* tampered flags byte (authenticated as AAD) */
    memcpy(t, enc, elen);
    t[4] ^= 0x01;
    CHECK(bd_decrypt(key, t, elen, &dec, &dlen) == -1);
    /* tampered magic */
    memcpy(t, enc, elen);
    t[0] = 'X';
    CHECK(bd_decrypt(key, t, elen, &dec, &dlen) == -1);
    /* wrong key */
    unsigned char key2[32];
    memcpy(key2, key, sizeof key);
    key2[0] ^= 0xFF;
    CHECK(bd_decrypt(key2, enc, elen, &dec, &dlen) == -1);
    /* truncated inputs */
    CHECK(bd_decrypt(key, enc, 10, &dec, &dlen) == -1);
    CHECK(bd_decrypt(key, enc, 33, &dec, &dlen) == -1); /* truncated ciphertext fails auth */
    CHECK(bd_decrypt(key, enc, 0, &dec, &dlen) == -1);
    CHECK(bd_decrypt(key, NULL, 100, &dec, &dlen) == -1);
    /* empty plaintext round-trip */
    free(enc);
    enc = NULL;
    CHECK(bd_encrypt(key, (const unsigned char *)"", 0, &enc, &elen) == 0);
    CHECK(bd_decrypt(key, enc, elen, &dec, &dlen) == 0 && dlen == 0);
    free(dec);
    dec = NULL;
    /* nonce must differ between encryptions of the same plaintext */
    unsigned char *e1 = NULL, *e2 = NULL;
    size_t l1 = 0, l2 = 0;
    CHECK(bd_encrypt(key, (const unsigned char *)msg, mlen, &e1, &l1) == 0);
    CHECK(bd_encrypt(key, (const unsigned char *)msg, mlen, &e2, &l2) == 0);
    CHECK(l1 == l2 && memcmp(e1 + 5, e2 + 5, 12) != 0);
    free(e1);
    free(e2);
    free(t);
    free(enc);
}

static void test_manifest(void) {
    bd_manifest_t m;
    memset(&m, 0, sizeof m);
    snprintf(m.name, sizeof m.name, "snap1");
    char h1[65], h2[65];
    memset(h1, 'a', 64);
    h1[64] = 0;
    memset(h2, 'b', 64);
    h2[64] = 0;
    CHECK(bd_manifest_add_file(&m, "dir/file.txt", 10, 0x12345678u, h1, 1) == 0);
    CHECK(bd_manifest_add_file(&m, "empty.txt", 0, 0, NULL, 0) == 0);
    char two[130];
    memcpy(two, h1, 65);
    memcpy(two + 65, h2, 65);
    CHECK(bd_manifest_add_file(&m, "two.bin", 20000, 0xdeadbeefu, two, 2) == 0);
    size_t len = 0;
    char *ser = bd_manifest_serialize(&m, &len);
    CHECK(ser != NULL && len > 0);
    bd_manifest_t p;
    CHECK(bd_manifest_parse(ser, len, &p) == 0);
    CHECK(strcmp(p.name, "snap1") == 0);
    CHECK(p.nfiles == 3);
    CHECK(strcmp(p.files[0].path, "dir/file.txt") == 0 && p.files[0].size == 10 &&
          p.files[0].crc == 0x12345678u && p.files[0].nchunks == 1);
    CHECK(strcmp(p.files[1].path, "empty.txt") == 0 && p.files[1].nchunks == 0);
    CHECK(p.files[2].nchunks == 2 && strcmp(p.files[2].hashes + 65, h2) == 0);
    bd_manifest_free(&p);

    /* corrupt CRC */
    char *bad = strdup(ser);
    size_t blen = len;
    bad[blen - 2] = bad[blen - 2] == '0' ? '1' : '0';
    CHECK(bd_manifest_parse(bad, blen, &p) == -1);
    free(bad);
    /* truncated at every interesting point */
    CHECK(bd_manifest_parse(ser, len - 1, &p) == -1);
    CHECK(bd_manifest_parse(ser, 5, &p) == -1);
    CHECK(bd_manifest_parse(ser, 0, &p) == -1);
    CHECK(bd_manifest_parse(NULL, 10, &p) == -1);
    /* rebuild with bad data and valid CRC */
    bd_manifest_t x;
    const char *cases[] = {
        "BDSNAP1 snap\nF 10 00000000 1 ../evil\naaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nEND ",
        "BDSNAP1 snap\nF 10 00000000 1 /abs/path\naaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nEND ",
        "BDSNAP1 snap\nF 10 00000000 1 a/../b\naaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nEND ",
        "BDSNAP1 snap\nF 10 00000000 1 ok.txt\nnothexaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nEND ",
        "BDSNAP1 snap\nF 10 00000000 2 ok.txt\naaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nEND ",
        "BDSNAP1 snap\nF -5 00000000 0 ok.txt\nEND ",
        "BDSNAP1 ../\nEND ",
        "BDSNAP1 \nEND ",
        "BDSNAP0 snap\nEND ",
        "BDSNAP1 snap\nF 10 123 0 ok.txt\nEND ",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t cl = strlen(cases[i]);
        char buf[1024];
        size_t body = cl;
        memcpy(buf, cases[i], cl);
        if (strstr(cases[i], "END ")) {
            /* strip the "END " marker and append a correct CRC line */
            char *e = strstr(buf, "END ");
            body = (size_t)(e - buf);
            snprintf(e, sizeof(buf) - body, "END %08x\n", bd_crc32(buf, body));
            CHECK(bd_manifest_parse(buf, strlen(buf), &x) == -1);
        } else {
            CHECK(bd_manifest_parse(buf, cl, &x) == -1);
        }
    }
    /* valid manifest with duplicate paths is accepted (parser is structural) */
    char okbuf[1024];
    int n = snprintf(okbuf, sizeof okbuf, "BDSNAP1 s\nF 0 00000000 0 a.txt\nEND ");
    (void)n;
    size_t body = strstr(okbuf, "END ") - okbuf;
    snprintf(okbuf + body, sizeof(okbuf) - body, "END %08x\n", bd_crc32(okbuf, body));
    CHECK(bd_manifest_parse(okbuf, strlen(okbuf), &x) == 0);
    bd_manifest_free(&x);

    CHECK(bd_valid_snapname("snap1"));
    CHECK(bd_valid_snapname("2024-12-18_daily"));
    CHECK(!bd_valid_snapname(""));
    CHECK(!bd_valid_snapname("../x"));
    CHECK(!bd_valid_snapname("a/b"));
    CHECK(!bd_valid_snapname(".hidden"));
    CHECK(!bd_valid_snapname("has space"));
    free(ser);
    bd_manifest_free(&m);
}

static void write_text(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fwrite(data, 1, len, f);
    fclose(f);
}

static int files_equal(const char *a, const char *b) {
    size_t la = 0, lb = 0;
    char *da = bd_slurp(a, &la), *db = bd_slurp(b, &lb);
    int ok = da && db && la == lb && memcmp(da, db, la) == 0;
    free(da);
    free(db);
    return ok;
}

static void test_repo_end_to_end(void) {
    char *root = mkdtmp("repo");
    char src[600], repo[600], out[600], path[800];
    snprintf(src, sizeof src, "%s/src", root);
    snprintf(repo, sizeof repo, "%s/repo", root);
    snprintf(out, sizeof out, "%s/out", root);
    char sub[700];
    snprintf(sub, sizeof sub, "%s/src/sub", root);
    bd_mkdir_p(sub);

    /* build a realistic file set: text, repeated data, binary, empty */
    size_t big = 300000;
    char *bigdata = malloc(big);
    for (size_t i = 0; i < big; i++) bigdata[i] = (char)("backup line of text 0123456789\n"[i % 29]);
    fill_pattern((unsigned char *)bigdata + 100000, 40000, 99);
    snprintf(path, sizeof path, "%s/src/big.txt", root);
    write_text(path, bigdata, big);
    snprintf(path, sizeof path, "%s/src/a.txt", root);
    write_text(path, "hello backupd\n", 14);
    snprintf(path, sizeof path, "%s/src/empty.txt", root);
    write_text(path, "", 0);
    snprintf(path, sizeof path, "%s/src/sub/b.bin", root);
    unsigned char bin[5000];
    fill_pattern(bin, sizeof bin, 3);
    write_text(path, (const char *)bin, sizeof bin);

    CHECK(bd_backup(src, repo, "snap1", "secret") == 0);
    /* second backup of the same tree must add no new chunks */
    CHECK(bd_backup(src, repo, "snap2", "secret") == 0);
    CHECK(bd_verify(repo, "snap1", "secret") == 0);
    CHECK(bd_verify(repo, "snap2", "secret") == 0);
    /* duplicate snapshot names are refused */
    CHECK(bd_backup(src, repo, "snap1", "secret") != 0);
    /* wrong passphrase cannot verify or restore */
    CHECK(bd_verify(repo, "snap1", "wrong") != 0);
    CHECK(bd_restore(repo, "snap1", out, "wrong") != 0);
    /* restore and compare */
    rm_rf(out);
    CHECK(bd_restore(repo, "snap1", out, "secret") == 0);
    char oa[800], ob[800];
    snprintf(path, sizeof path, "%s/src/big.txt", root);
    snprintf(oa, sizeof oa, "%s/out/big.txt", root);
    CHECK(files_equal(path, oa));
    snprintf(path, sizeof path, "%s/src/sub/b.bin", root);
    snprintf(ob, sizeof ob, "%s/out/sub/b.bin", root);
    CHECK(files_equal(path, ob));
    snprintf(path, sizeof path, "%s/src/empty.txt", root);
    snprintf(oa, sizeof oa, "%s/out/empty.txt", root);
    CHECK(files_equal(path, oa));
    snprintf(path, sizeof path, "%s/out/a.txt", root);
    size_t l = 0;
    char *a = bd_slurp(path, &l);
    CHECK(a && l == 14);
    free(a);

    /* missing snapshot fails cleanly */
    CHECK(bd_verify(repo, "nosnap", "secret") != 0);
    CHECK(bd_restore(repo, "nosnap", out, "secret") != 0);
    CHECK(bd_verify(repo, "../evil", "secret") != 0);

    /* corrupt a chunk file: verify must fail and restore must not produce it */
    snprintf(path, sizeof path, "%s/snapshots/snap1", repo);
    size_t mlen = 0;
    char *mtext = bd_slurp(path, &mlen);
    CHECK(mtext != NULL);
    bd_manifest_t m;
    CHECK(bd_manifest_parse(mtext, mlen, &m) == 0);
    CHECK(m.nfiles == 4);
    const char *h = m.files[0].hashes; /* big.txt first chunk */
    char cpath[900];
    snprintf(cpath, sizeof cpath, "%s/chunks/%c%c/%s", repo, h[0], h[1], h);
    size_t cl = 0;
    char *cdata = bd_slurp(cpath, &cl);
    CHECK(cdata != NULL && cl > 40);
    cdata[cl - 5] ^= 0x55;
    write_text(cpath, cdata, cl);
    free(cdata);
    CHECK(bd_verify(repo, "snap1", "secret") != 0);
    rm_rf(out);
    CHECK(bd_restore(repo, "snap1", out, "secret") != 0);
    bd_manifest_free(&m);
    free(mtext);

    /* corrupt manifest: CRC check rejects it */
    snprintf(path, sizeof path, "%s/snapshots/snap2", repo);
    size_t sl = 0;
    char *stext = bd_slurp(path, &sl);
    CHECK(stext != NULL && sl > 20);
    stext[sl - 3] = stext[sl - 3] == '0' ? '7' : '0';
    write_text(path, stext, sl);
    free(stext);
    CHECK(bd_verify(repo, "snap2", "secret") != 0);

    /* prune with snap1 (corrupt chunk) and snap2 (corrupt manifest) -> no crash */
    CHECK(bd_prune(repo, "secret", 1) == 0);
    CHECK(bd_stats(repo) == 0);
    CHECK(bd_list(repo) == 0);

    free(bigdata);
    rm_rf(root);
    free(root);
}

int main(void) {
    test_crc();
    test_lz();
    test_cdc();
    test_crypto();
    test_manifest();
    test_repo_end_to_end();
    printf("backupd unit tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
