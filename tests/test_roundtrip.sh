#!/bin/sh
set -e
rm -rf /tmp/bsrc /tmp/brepo /tmp/bout
mkdir -p /tmp/bsrc/sub
echo hello > /tmp/bsrc/a.txt
echo world > /tmp/bsrc/sub/b.txt
./backupd backup /tmp/bsrc snap1 --repo /tmp/brepo
./backupd restore snap1 /tmp/bout --repo /tmp/brepo
diff -r /tmp/bsrc /tmp/bout
echo "backup test passed"
