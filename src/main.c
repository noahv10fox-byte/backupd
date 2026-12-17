#include "backupd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc,char **argv){
    if(argc<2){ fprintf(stderr,"usage: backupd backup <src> <snap> --repo <dir>\n  backupd restore <snap> <outdir> --repo <dir>\n  backupd serve --port <p> --repo <dir>\n"); return 2;}
    const char *repo="/tmp/backup-repo";
    if(strcmp(argv[1],"backup")==0){
        const char *src=argv[2]; const char *snap=argv[3];
        for(int i=4;i<argc;i++) if(strcmp(argv[i],"--repo")==0) repo=argv[++i];
        return backupd_backup(src,repo,snap);
    } else if(strcmp(argv[1],"restore")==0){
        const char *snap=argv[2]; const char *outdir=argv[3];
        for(int i=4;i<argc;i++) if(strcmp(argv[i],"--repo")==0) repo=argv[++i];
        return backupd_restore(repo,snap,outdir);
    } else if(strcmp(argv[1],"serve")==0){
        int port=8080;
        for(int i=2;i<argc;i++){
            if(strcmp(argv[i],"--port")==0) port=atoi(argv[++i]);
            if(strcmp(argv[i],"--repo")==0) repo=argv[++i];
        }
        return backupd_serve(repo,port);
    }
    fprintf(stderr,"unknown command\n");
    return 2;
}
