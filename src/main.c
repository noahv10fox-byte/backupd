#include "backupd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(void) {
    fprintf(stderr,
            "usage:\n"
            "  backupd backup <src> <snap> --repo <dir> --pass <pw>|--key <file>\n"
            "  backupd restore <snap> <outdir> --repo <dir> --pass <pw>|--key <file>\n"
            "  backupd verify <snap> --repo <dir> --pass <pw>|--key <file>\n"
            "  backupd prune --repo <dir> [--pass <pw>] [--dry-run]\n"
            "  backupd ls --repo <dir>\n"
            "  backupd stats --repo <dir>\n"
            "  backupd serve --repo <dir> --port <port>\n"
            "  backupd version\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage();
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("backupd %s\n", BD_VERSION);
        return 0;
    }
    const char *repo = NULL;
    const char *pass = NULL;
    const char *keyfile = NULL;
    int port = 8080, dry_run = 0;
    char passbuf[256] = "";
    const char *pos[4];
    int npos = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--repo") == 0 && i + 1 < argc) {
            repo = argv[++i];
        } else if (strcmp(argv[i], "--pass") == 0 && i + 1 < argc) {
            pass = argv[++i];
        } else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
            keyfile = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = 1;
        } else if (argv[i][0] == '-' && argv[i][1] == '-') {
            fprintf(stderr, "backupd: unknown option %s\n", argv[i]);
            return 2;
        } else if (npos < 4) {
            pos[npos++] = argv[i];
        } else {
            fprintf(stderr, "backupd: too many arguments\n");
            return 2;
        }
    }
    if (keyfile) {
        FILE *f = fopen(keyfile, "rb");
        if (!f) {
            fprintf(stderr, "backupd: cannot read key file '%s'\n", keyfile);
            return 1;
        }
        size_t n = fread(passbuf, 1, sizeof passbuf - 1, f);
        fclose(f);
        while (n > 0 && (passbuf[n - 1] == '\n' || passbuf[n - 1] == '\r' ||
                         passbuf[n - 1] == ' ' || passbuf[n - 1] == '\t'))
            passbuf[--n] = 0;
        if (n == 0) {
            fprintf(stderr, "backupd: key file is empty\n");
            return 1;
        }
        pass = passbuf;
    }
    if (!pass) {
        const char *env = getenv("BACKUPD_PASS");
        if (env && *env) pass = env;
    }
    if (!repo) {
        fprintf(stderr, "backupd: --repo is required\n");
        return 2;
    }
    if (strcmp(cmd, "backup") == 0) {
        if (npos != 2) {
            usage();
            return 2;
        }
        if (!pass) {
            fprintf(stderr, "backupd: --pass or --key is required\n");
            return 2;
        }
        return bd_backup(pos[0], repo, pos[1], pass);
    } else if (strcmp(cmd, "restore") == 0) {
        if (npos != 2) {
            usage();
            return 2;
        }
        if (!pass) {
            fprintf(stderr, "backupd: --pass or --key is required\n");
            return 2;
        }
        return bd_restore(repo, pos[0], pos[1], pass);
    } else if (strcmp(cmd, "verify") == 0) {
        if (npos != 1) {
            usage();
            return 2;
        }
        if (!pass) {
            fprintf(stderr, "backupd: --pass or --key is required\n");
            return 2;
        }
        return bd_verify(repo, pos[0], pass);
    } else if (strcmp(cmd, "prune") == 0) {
        if (npos != 0) {
            usage();
            return 2;
        }
        return bd_prune(repo, pass, dry_run);
    } else if (strcmp(cmd, "ls") == 0) {
        if (npos != 0) {
            usage();
            return 2;
        }
        return bd_list(repo);
    } else if (strcmp(cmd, "stats") == 0) {
        if (npos != 0) {
            usage();
            return 2;
        }
        return bd_stats(repo);
    } else if (strcmp(cmd, "serve") == 0) {
        if (npos != 0) {
            usage();
            return 2;
        }
        return bd_serve(repo, port);
    }
    fprintf(stderr, "backupd: unknown command '%s'\n", cmd);
    usage();
    return 2;
}
