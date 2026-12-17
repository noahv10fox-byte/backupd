# backupd

A content-defined chunking backup tool in C.

## Features

- Content-defined chunking and deduplication
- AES-256-GCM encryption
- Incremental snapshots
- Restore and HTTP repository server

## Build

```
make
```

## Test

```
sh tests/test_roundtrip.sh
```

## Limits

- Single repository, no remote sync
- Fixed chunk size
- No compression

## Showcase

```
$ sh tests/test_roundtrip.sh
backup test passed
```
