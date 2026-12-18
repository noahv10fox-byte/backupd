#!/usr/bin/env python3
"""Reproducible benchmark for backupd: full backup, incremental backup, verify, restore."""
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time

BIN = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./backupd")
TMP = tempfile.mkdtemp(prefix="backupd-bench-")
SRC = os.path.join(TMP, "src")
REPO = os.path.join(TMP, "repo")
OUT = os.path.join(TMP, "out")
os.makedirs(os.path.join(SRC, "logs"))
os.makedirs(os.path.join(SRC, "docs"))

random.seed(20241218)
# ~24 MiB of mixed data: compressible text, repeated logs, incompressible binary.
words = [b"backup", b"chunk", b"dedup", b"snapshot", b"manifest", b"crc32", b"aes-gcm", b"lz77"]
with open(os.path.join(SRC, "docs", "manual.txt"), "wb") as f:
    for i in range(60000):
        f.write(b" ".join(random.choice(words) for _ in range(18)) + b"\n")
with open(os.path.join(SRC, "logs", "app.log"), "wb") as f:
    for i in range(80000):
        f.write(b"2024-12-18T00:00:%02d INFO request id=%d path=/api/v1/items/%d status=200\n"
                % (i % 60, i, i % 1000))
with open(os.path.join(SRC, "random.bin"), "wb") as f:
    size = 8 * 1024 * 1024
    f.write(random.randbytes(size))
for i in range(20):
    with open(os.path.join(SRC, "docs", "note%02d.txt" % i), "wb") as f:
        f.write(("note %d\n" % i).encode() * 500)


def run(*args, check=True):
    t0 = time.perf_counter()
    p = subprocess.run([BIN, *args], capture_output=True, text=True)
    dt = time.perf_counter() - t0
    if check and p.returncode != 0:
        print("command failed:", args, p.stdout, p.stderr)
        raise SystemExit(1)
    return dt, p.stdout.strip()


total_in = 0
for root, _, files in os.walk(SRC):
    for fn in files:
        total_in += os.path.getsize(os.path.join(root, fn))

dt_b1, out_b1 = run("backup", SRC, "snap1", "--repo", REPO, "--pass", "bench")
repo1 = sum(os.path.getsize(os.path.join(r, fn)) for r, _, fs in os.walk(REPO) for fn in fs)
print("backup_full: %.2f MiB in %.3fs -> %.1f MiB/s, repo %.2f MiB, %s"
      % (total_in / 1048576, dt_b1, total_in / 1048576 / dt_b1, repo1 / 1048576, out_b1))

# Incremental: modify one small file and append 64 KiB to a log.
with open(os.path.join(SRC, "docs", "note00.txt"), "ab") as f:
    f.write(b"changed line\n")
with open(os.path.join(SRC, "logs", "app.log"), "ab") as f:
    f.write(b"2024-12-18T00:01:00 INFO incremental append\n" * 1000)
dt_b2, out_b2 = run("backup", SRC, "snap2", "--repo", REPO, "--pass", "bench")
repo2 = sum(os.path.getsize(os.path.join(r, fn)) for r, _, fs in os.walk(REPO) for fn in fs)
print("backup_incremental: %.3fs, repo %.2f MiB -> %.2f MiB, %s"
      % (dt_b2, repo2 / 1048576, (repo2 - repo1) / 1048576, out_b2))

dt_v, out_v = run("verify", "snap1", "--repo", REPO, "--pass", "bench")
print("verify: %.2f MiB in %.3fs -> %.1f MiB/s, %s"
      % (total_in / 1048576, dt_v, total_in / 1048576 / dt_v, out_v))

dt_r, out_r = run("restore", "snap1", OUT, "--repo", REPO, "--pass", "bench")
print("restore: %.2f MiB in %.3fs -> %.1f MiB/s, %s"
      % (total_in / 1048576, dt_r, total_in / 1048576 / dt_r, out_r))

# Chunk statistics from the manifest.
man = open(os.path.join(REPO, "snapshots", "snap1"), "rb").read().decode()
chunks = [int(l.split()[3]) for l in man.splitlines() if l.startswith("F ")]
print("snap1_files: %d, snap1_chunks: %d, avg_chunks_per_file: %.1f"
      % (len(chunks), sum(chunks), sum(chunks) / max(1, len(chunks))))

shutil.rmtree(TMP, ignore_errors=True)
