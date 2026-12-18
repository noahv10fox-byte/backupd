# backupd

A content-defined chunking backup tool in C11: content-defined chunking,
SHA-256 addressed deduplication, AES-256-GCM encryption with a passphrase or key
file, LZ77 compression, incremental snapshots with CRC-protected manifests,
restore, verify, prune, and a small HTTP repository server.

## Features

- **Content-defined chunking** (`src/cdc.c`): FastCDC-style gear hash with a
  deterministic 256-entry table. Min chunk 2 KiB, target average 8 KiB, max
  chunk 64 KiB. After the minimum size, a stricter 13-bit mask is used up to the
  average and an 11-bit mask up to the maximum so cuts depend on content, not
  offsets: inserting bytes only changes the chunks around the insertion point.
- **Deduplication** (`src/repo.c`): every chunk is named by the SHA-256 of its
  plaintext and stored under `chunks/<2 hex>/<hash>`. Existing chunks are never
  rewritten, so repeated files and repeated snapshots store almost nothing new.
- **Compression** (`src/lz.c`): built-in LZ77 codec (64 KiB window, matches of
  4..259 bytes) with no external dependency. A chunk is stored compressed only
  when that makes it smaller (flag bit in the encrypted payload).
- **Encryption** (`src/crypto.c`): AES-256-GCM via `libcrypto.so.3`. The key is
  derived with PBKDF2-HMAC-SHA256 (20,000 iterations) from the passphrase and a
  random 16-byte per-repository salt stored in `salt`. Each chunk gets a random
  12-byte nonce and a 16-byte GCM tag; the format magic, flags and nonce are
  authenticated as associated data. Chunk layout: `BDC2` magic, flags, nonce,
  tag, ciphertext.
- **Snapshots** (`src/manifest.c`, `src/snapshot.c`): a snapshot is a text
  manifest listing each file with size, CRC32, chunk count, relative path and
  the ordered chunk hashes. The manifest ends with a CRC32 line over the whole
  body, so truncation or a flipped byte is rejected before anything is restored.
  Manifests are written atomically (temp file + rename). Existing snapshot names
  are refused.
- **Restore and verification**: `restore` decrypts and authenticates every
  chunk, re-checks the SHA-256 of each chunk, writes to a `.part` file and only
  renames it into place after the file CRC matches; failed restores leave no
  partial files. `verify` checks every chunk and file CRC in a snapshot.
- **Prune**: `prune` collects every chunk hash referenced by any snapshot
  manifest and removes unreachable chunk files (with `--dry-run` to preview).
  `ls` and `stats` inspect snapshots and the store.
- **HTTP server** (`src/http.c`): `GET /chunks/<sha256>` and
  `GET /snapshots/<name>` serve repository files; hashes and snapshot names are
  validated (64 lowercase hex, no path separators) and every other path is a
  404.

## Layout

```
include/backupd.h     public API, chunking constants, types
src/bd_internal.h     internal format constants
src/util.c            CRC32, hex, mkdir -p, atomic writes
src/crypto.c          SHA-256, PBKDF2 key derivation, AES-256-GCM chunks
src/cdc.c             FastCDC-style gear chunker
src/lz.c              LZ77 compressor and safe decompressor
src/repo.c            chunk store (store/get/exists), compressed+encrypted chunks
src/manifest.c        manifest build, serialize, parse, validation
src/snapshot.c        backup, restore, verify, prune, ls, stats
src/http.c            HTTP repository server
src/main.c            CLI
tests/test_backupd.c  170 unit checks (CRC, LZ, CDC, crypto, manifest, end-to-end)
tests/test_fuzz.c     deterministic fuzzing of LZ, manifest and chunk parsers
tests/integration.sh  50 CLI checks: dedup, corruption, wrong key, HTTP, prune
tests/bench.py        reproducible benchmark
```

## Build and test

Requires a C11 compiler, `libcrypto.so.3`, Python 3 and bash. No OpenSSL
development headers are needed (stable OpenSSL 3 ABI declarations are used).

```
make                    # builds ./backupd
make test               # unit tests + real CLI integration tests
make ASAN=1 test fuzz   # AddressSanitizer + UBSan run + 400 fuzz iterations
make bench              # benchmark against a temporary repository
```

## Usage

```
./backupd backup /srv/data daily-2024-12-18 --repo /backups/repo --pass 'secret'
./backupd verify daily-2024-12-18 --repo /backups/repo --pass 'secret'
./backupd restore daily-2024-12-18 /tmp/restore --repo /backups/repo --pass 'secret'
./backupd ls --repo /backups/repo
./backupd stats --repo /backups/repo
./backupd prune --repo /backups/repo --pass 'secret' --dry-run
./backupd serve --repo /backups/repo --port 8080
./backupd version
```

`--key <file>` reads the passphrase from the first line of a file (trailing
whitespace trimmed); `BACKUPD_PASS` is used when neither `--pass` nor `--key` is
given. `backup` refuses missing sources and duplicate snapshot names.

## Showcase

```
$ make test
./build/test_backupd
verify OK: snapshot snap1, 4 files, 9 chunks
backupd unit tests: 170 checks, 0 failures
bash tests/integration.sh ./backupd
http checks: 9, failures: 0
backupd integration checks: 50, failures: 0
backupd integration passed

$ make ASAN=1 test fuzz
...
backupd unit tests: 170 checks, 0 failures
backupd integration checks: 50, failures: 0
backupd integration passed
backupd fuzz passed: 400 iterations (lz=622 manifest=401 chunk=400)
```

The integration test backs up a tree with a 1.5 MiB text file and a 200 KiB
random file (six files, several chunks), checks that a second snapshot only
adds a handful of chunks, restores both snapshots and compares them with
`diff -r`, verifies that wrong passphrases, a corrupted chunk file, a flipped
manifest byte and a truncated manifest are all rejected, checks that prune
removes an injected orphan chunk while keeping referenced ones, and queries the
HTTP server for manifests, chunks and 404 paths.

## Benchmark

Measured with `make bench` (`tests/bench.py`) on a 2 vCPU sandbox, gcc 13.3
`-O2`, local disk: 23 files / 21.06 MiB (about 13 MiB compressible text and 8
MiB random bytes).

```
backup_full: 21.06 MiB in 0.255s -> 82.7 MiB/s, repo 13.44 MiB, 1857 chunks (1857 new)
backup_incremental: 0.086s, repo 13.56 MiB -> +0.12 MiB, 2 new chunks
verify: 21.06 MiB in 0.103s -> 205.3 MiB/s
restore: 21.06 MiB in 0.119s -> 177.6 MiB/s
snap1_files: 23, snap1_chunks: 1857, avg_chunks_per_file: 80.7
```

The repository is 64% of the input size: the random 8 MiB file is incompressible
and still takes its full size plus per-chunk overhead (33 bytes header + 1 byte
payload flag in each encrypted chunk). The incremental snapshot after changing
one small file and appending ~57 KiB to a log added only 2 chunks / 0.12 MiB.

## Limits

- Local repository only: no remote push/pull client, no cloud backends, no
  concurrency/locking between simultaneous writers, no snapshot deletion
  command (delete the manifest file, then run `prune`).
- The whole file is read into memory for backup, restore and verify; a single
  file is capped at 1 GiB (`BD_MAX_FILE_SIZE`) and a snapshot at 100,000 files.
- Compression is a simple LZ77 with a 64 KiB window and no entropy coding; it
  helps on text and logs, not on already-compressed data.
- Key derivation is PBKDF2-HMAC-SHA256 with 20,000 iterations (fast, not
  memory-hard). There is no key rotation and no per-snapshot key.
- No preservation of timestamps, permissions, ownership, symlinks or hard
  links: only relative paths, sizes, contents and a CRC32 per file.
- Chunk hashes are keyed by plaintext SHA-256, which leaks equality of chunks
  across snapshots by design (needed for dedup); nonces are random per chunk.
- `prune` scans all snapshots and all chunk files linearly; it does not repair
  or quarantine corrupt chunks, it only deletes unreferenced ones.
- The HTTP server is single-threaded, read-only (GET only) and has no auth or
  TLS; run it behind a reverse proxy if exposed.
- Fuzzing is a deterministic 400-iteration in-process run over the LZ,
  manifest and chunk parsers, not coverage-guided libFuzzer.

## License

MIT, see `LICENSE`.
