CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Iinclude
LDFLAGS ?= -l:libssl.so.3 -l:libcrypto.so.3
all: backupd
backupd: src/backupd.c src/main.c include/backupd.h
	$(CC) $(CFLAGS) src/backupd.c src/main.c -o backupd $(LDFLAGS)
clean:
	rm -f backupd
