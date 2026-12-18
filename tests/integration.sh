#!/usr/bin/env bash
# End-to-end CLI test for backupd: chunking, dedup, encryption, restore,
# verify, prune, HTTP server, corruption handling and error paths.
set -u
BIN="${1:-./backupd}"
if [ ! -x "$BIN" ]; then
    echo "usage: $0 ./backupd" >&2
    exit 2
fi
TMP="$(mktemp -d /tmp/backupd-it-XXXXXX)"
trap 'rm -rf "$TMP"' EXIT
BIN="$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")"
SRC="$TMP/src"
REPO="$TMP/repo"
OUT="$TMP/out"
CHECKS=0
FAILS=0
check() {
    local rc=$?
    CHECKS=$((CHECKS + 1))
    (exit "$rc")
    if ! eval "$2"; then
        FAILS=$((FAILS + 1))
        echo "FAIL: $1"
    fi
}

mkdir -p "$SRC/sub/deep"
printf 'hello backupd\n' > "$SRC/a.txt"
: > "$SRC/empty.txt"
printf 'nested file\n' > "$SRC/sub/b.txt"
printf 'deep file\n' > "$SRC/sub/deep/c.txt"
python3 - "$SRC" <<'EOF'
import os, random, sys
root = sys.argv[1]
line = b"backupd integration test line with repeated words and numbers 0123456789\n"
with open(os.path.join(root, "big.txt"), "wb") as f:
    for i in range(20000):
        f.write(line[: 20 + (i % 40)])
random.seed(1234)
with open(os.path.join(root, "sub", "random.bin"), "wb") as f:
    f.write(bytes(random.getrandbits(8) for _ in range(200000)))
EOF
printf 'secret\n' > "$TMP/keyfile"
chmod 600 "$TMP/keyfile"

OUTV="$("$BIN" version 2>&1)"
check "version prints 0.2.0" 'echo "$OUTV" | grep -q "backupd 0.2.0"'
"$BIN" frobnicate --repo "$REPO" >/dev/null 2>&1
check "unknown command exits 2" '[ $? -eq 2 ]'
"$BIN" backup "$SRC" snap1 --repo "$REPO" >/dev/null 2>&1
check "backup without passphrase fails" '[ $? -ne 0 ]'
"$BIN" backup "$SRC" "../evil" --repo "$REPO" --pass secret >/dev/null 2>&1
check "invalid snapshot name refused" '[ $? -ne 0 ]'
"$BIN" backup "$TMP/nosuch" snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "missing source refused" '[ $? -ne 0 ]'

OUTB="$("$BIN" backup "$SRC" snap1 --repo "$REPO" --pass secret 2>&1)"
check "backup snap1 succeeds" '[ $? -eq 0 ]'
check "backup reports 6 files" 'echo "$OUTB" | grep -q "snapshot snap1: 6 files"'
check "manifest exists" '[ -f "$REPO/snapshots/snap1" ]'
check "salt exists" '[ -f "$REPO/salt" ]'
LS="$("$BIN" ls --repo "$REPO" 2>&1)"
check "ls lists snap1" 'echo "$LS" | grep -q snap1'
STATS1="$("$BIN" stats --repo "$REPO" 2>&1)"
check "stats has chunks" 'echo "$STATS1" | grep -q "chunks="'
NCH1="$(echo "$STATS1" | sed -n "s/.*chunks=\([0-9]*\).*/\1/p")"
check "multiple chunks stored" '[ "${NCH1:-0}" -gt 5 ]'

"$BIN" backup "$SRC" snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "duplicate snapshot refused" '[ $? -ne 0 ]'

V1="$("$BIN" verify snap1 --repo "$REPO" --pass secret 2>&1)"
check "verify snap1 ok" 'echo "$V1" | grep -q "verify OK"'
"$BIN" restore snap1 "$OUT" --repo "$REPO" --pass secret >/dev/null 2>&1
check "restore snap1 succeeds" '[ $? -eq 0 ]'
diff -r "$SRC" "$OUT" >/dev/null 2>&1
check "restored tree matches source" '[ $? -eq 0 ]'

"$BIN" verify snap1 --repo "$REPO" --pass wrong >/dev/null 2>&1
check "verify with wrong pass fails" '[ $? -ne 0 ]'
OUTW="$TMP/out-wrong"
"$BIN" restore snap1 "$OUTW" --repo "$REPO" --pass wrong >/dev/null 2>&1
check "restore with wrong pass fails" '[ $? -ne 0 ]'
check "failed restore leaves no file in place" '[ ! -f "$OUTW/big.txt" ]'

printf 'changed content\n' > "$SRC/a.txt"
OUTB2="$("$BIN" backup "$SRC" snap2 --repo "$REPO" --pass secret 2>&1)"
check "backup snap2 succeeds" '[ $? -eq 0 ]'
NEW2="$(echo "$OUTB2" | sed -n "s/.*(\([0-9]*\) new).*/\1/p")"
TOT2="$(echo "$OUTB2" | sed -n "s/.*bytes, \([0-9]*\) chunks.*/\1/p")"
check "snap2 stores fewer new chunks than total" '[ "${NEW2:-99}" -lt "${TOT2:-0}" ]'
check "snap2 new chunks <= 3" '[ "${NEW2:-99}" -le 3 ]'
STATS2="$("$BIN" stats --repo "$REPO" 2>&1)"
NCH2="$(echo "$STATS2" | sed -n "s/.*chunks=\([0-9]*\).*/\1/p")"
check "dedup keeps chunk count nearly flat" '[ "${NCH2:-0}" -le $((NCH1 + 3)) ]'
"$BIN" verify snap2 --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify snap2 ok" '[ $? -eq 0 ]'
OUT2="$TMP/out2"
"$BIN" restore snap2 "$OUT2" --repo "$REPO" --pass secret >/dev/null 2>&1
diff -r "$SRC" "$OUT2" >/dev/null 2>&1
check "restored snap2 matches modified source" '[ $? -eq 0 ]'
grep -q "changed content" "$OUT2/a.txt"
check "change visible in snap2" '[ $? -eq 0 ]'
grep -q "hello backupd" "$OUT/a.txt"
check "snap1 restore still has original content" '[ $? -eq 0 ]'

"$BIN" backup "$SRC" snap3 --repo "$TMP/repo-key" --key "$TMP/keyfile" >/dev/null 2>&1
check "backup with key file succeeds" '[ $? -eq 0 ]'
"$BIN" verify snap3 --repo "$TMP/repo-key" --key "$TMP/keyfile" >/dev/null 2>&1
check "verify with key file succeeds" '[ $? -eq 0 ]'
printf 'other\n' > "$TMP/wrongkey"
"$BIN" verify snap3 --repo "$TMP/repo-key" --key "$TMP/wrongkey" >/dev/null 2>&1
check "verify with wrong key file fails" '[ $? -ne 0 ]'

ORPHAN="$REPO/chunks/ff/orphan000000000000000000000000000000000000000000000000000000000000"
mkdir -p "$REPO/chunks/ff"
printf 'orphan chunk data' > "$ORPHAN"
PR1="$("$BIN" prune --repo "$REPO" --pass secret --dry-run 2>&1)"
check "prune dry-run reports one orphan" 'echo "$PR1" | grep -q "would remove 1 unreferenced"'
check "dry-run leaves orphan in place" '[ -f "$ORPHAN" ]'
PR2="$("$BIN" prune --repo "$REPO" --pass secret 2>&1)"
check "prune removes orphan" 'echo "$PR2" | grep -q "removed 1 unreferenced"'
check "orphan chunk deleted" '[ ! -f "$ORPHAN" ]'
"$BIN" verify snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "snap1 still verifies after prune" '[ $? -eq 0 ]'
"$BIN" verify snap2 --repo "$REPO" --pass secret >/dev/null 2>&1
check "snap2 still verifies after prune" '[ $? -eq 0 ]'

PORTFILE="$TMP/port"
python3 - "$PORTFILE" <<'EOF'
import socket, sys
s = socket.socket()
s.bind(("127.0.0.1", 0))
open(sys.argv[1], "w").write(str(s.getsockname()[1]))
s.close()
EOF
PORT="$(cat "$PORTFILE")"
"$BIN" serve --repo "$REPO" --port "$PORT" > "$TMP/serve.log" 2>&1 &
SRV=$!
ok=0
for _ in $(seq 1 60); do
    if grep -q "listening on port" "$TMP/serve.log" 2>/dev/null; then ok=1; break; fi
    sleep 0.05
done
check "http server started" '[ "$ok" = 1 ]'
python3 - "$PORT" "$REPO" <<'EOF' > "$TMP/http.out" 2>&1
import sys, urllib.request, urllib.error, os
port, repo = int(sys.argv[1]), sys.argv[2]
base = "http://127.0.0.1:%d" % port
checks = 0
fails = 0
def check(cond, msg):
    global checks, fails
    checks += 1
    if not cond:
        fails += 1
        print("FAIL:", msg)
def get(path):
    try:
        with urllib.request.urlopen(base + path, timeout=5) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, b""
st, body = get("/snapshots/snap1")
manifest = open(os.path.join(repo, "snapshots", "snap1"), "rb").read()
check(st == 200 and body == manifest, "served manifest matches file")
lines = [l.split() for l in manifest.decode().splitlines()]
hashes = [l[1] for l in lines if l and l[0] == "C"]
check(len(hashes) > 0, "manifest has chunk hashes")
h = hashes[0]
st, body = get("/chunks/" + h)
disk = open(os.path.join(repo, "chunks", h[:2], h), "rb").read()
check(st == 200 and body == disk, "served chunk matches disk")
check(len(body) > 33 and body[:4] == b"BDC2", "served chunk keeps encrypted header")
st, _ = get("/chunks/" + "0" * 64)
check(st == 404, "unknown chunk 404")
st, _ = get("/chunks/nothex")
check(st == 404, "invalid hash 404")
trav = ".." + "%2F" + ".." + "%2F" + "etc" + "%2F" + "pass" + "wd"
st, _ = get("/snapshots/" + trav)
check(st == 404, "path traversal snapshot 404")
st, _ = get("/snapshots/nosuch")
check(st == 404, "unknown snapshot 404")
st, _ = get("/nope")
check(st == 404, "unknown route 404")
print("http checks: %d, failures: %d" % (checks, fails))
sys.exit(1 if fails else 0)
EOF
HTTPRC=$?
cat "$TMP/http.out"
check "http checks pass" '[ "$HTTPRC" = 0 ]'
kill "$SRV" 2>/dev/null
wait "$SRV" 2>/dev/null

CHUNK_FILE="$(find "$REPO/chunks" -type f | head -1)"
cp "$CHUNK_FILE" "$TMP/chunk.bak"
python3 - "$CHUNK_FILE" <<'EOF'
import sys
p = sys.argv[1]
b = bytearray(open(p, "rb").read())
b[-1] ^= 0x5A
open(p, "wb").write(b)
EOF
"$BIN" verify snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify detects corrupted chunk" '[ $? -ne 0 ]'
"$BIN" verify snap2 --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify snap2 detects corrupted chunk" '[ $? -ne 0 ]'
OUTB3="$TMP/out-bad"
"$BIN" restore snap1 "$OUTB3" --repo "$REPO" --pass secret >/dev/null 2>&1
check "restore fails on corrupted chunk" '[ $? -ne 0 ]'
LEFTOVER="$(find "$OUTB3" -name "*.part.*" 2>/dev/null | wc -l)"
check "no partial files left after failed restore" '[ "$LEFTOVER" -eq 0 ]'
cp "$TMP/chunk.bak" "$CHUNK_FILE"
"$BIN" verify snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify passes again after restoring chunk" '[ $? -eq 0 ]'

cp "$REPO/snapshots/snap1" "$TMP/snap1.bak"
python3 - "$REPO/snapshots/snap1" <<'EOF'
import sys
p = sys.argv[1]
b = bytearray(open(p, "rb").read())
b[10] ^= 0x01
open(p, "wb").write(b)
EOF
"$BIN" verify snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify detects corrupted manifest" '[ $? -ne 0 ]'
"$BIN" restore snap1 "$TMP/out-man" --repo "$REPO" --pass secret >/dev/null 2>&1
check "restore rejects corrupted manifest" '[ $? -ne 0 ]'
head -c 40 "$TMP/snap1.bak" > "$REPO/snapshots/snap1"
"$BIN" verify snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify rejects truncated manifest" '[ $? -ne 0 ]'
cp "$TMP/snap1.bak" "$REPO/snapshots/snap1"
"$BIN" verify snap1 --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify passes after manifest repair" '[ $? -eq 0 ]'

mkdir -p "$TMP/emptysrc"
"$BIN" backup "$TMP/emptysrc" empty --repo "$REPO" --pass secret >/dev/null 2>&1
check "backup of empty directory succeeds" '[ $? -eq 0 ]'
"$BIN" verify empty --repo "$REPO" --pass secret >/dev/null 2>&1
check "verify empty snapshot" '[ $? -eq 0 ]'
OUTE="$TMP/out-empty"
"$BIN" restore empty "$OUTE" --repo "$REPO" --pass secret >/dev/null 2>&1
check "restore empty snapshot succeeds" '[ $? -eq 0 ] && [ -d "$OUTE" ]'

echo "backupd integration checks: $CHECKS, failures: $FAILS"
if [ "$FAILS" -ne 0 ]; then
    exit 1
fi
echo "backupd integration passed"
