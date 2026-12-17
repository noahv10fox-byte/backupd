#ifndef BACKUPD_H
#define BACKUPD_H
int backupd_backup(const char *src, const char *repo, const char *snapname);
int backupd_restore(const char *repo, const char *snapname, const char *outdir);
int backupd_serve(const char *repo, int port);
#endif
