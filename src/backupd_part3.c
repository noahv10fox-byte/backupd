    fclose(snap);
    printf("snapshot %s created\n",snapname);
    return 0;
}

int backupd_restore(const char *repo, const char *snapname, const char *outdir){
    derive_key();
    char snapPath[1024];
    snprintf(snapPath,sizeof snapPath,"%s/snapshots/%s",repo,snapname);
    FILE *snap=fopen(snapPath,"r");
    if(!snap){ fprintf(stderr,"snapshot not found\n"); return -1; }
    mkdir(outdir,0777);
    char line[65536];
    while(fgets(line,sizeof line,snap)){
        if(strncmp(line,"file ",5)==0){
            char rel[1024]; long sz; sscanf(line,"file %1023s %ld",rel,&sz);
            char cline[65536];
            if(!fgets(cline,sizeof cline,snap)) break;
            char *tok=strtok(cline," \n");
            char outpath[2048];
            snprintf(outpath,sizeof outpath,"%s/%s",outdir,rel);
            char parent[2048]; strcpy(parent,outpath);
            char *sl=strrchr(parent,'/'); if(sl){ *sl=0; mkdir(parent,0777);}
            FILE *out=fopen(outpath,"wb");
            tok=strtok(NULL," \n");
            while(tok){
                if(strcmp(tok,"chunks")==0){ tok=strtok(NULL," \n"); continue; }
                char cpath[1024];
                snprintf(cpath,sizeof cpath,"%s/chunks/%s",repo,tok);
                FILE *cf=fopen(cpath,"rb");
                if(cf){
                    fseek(cf,0,SEEK_END); long csz=ftell(cf); fseek(cf,0,SEEK_SET);
                    unsigned char *buf=malloc(csz);
                    fread(buf,1,csz,cf); fclose(cf);
                    unsigned char *pt; size_t ptlen;
                    if(aes_decrypt(buf,csz,&pt,&ptlen)==0){
                        fwrite(pt,1,ptlen,out);
                        free(pt);
                    }
                    free(buf);
                }
                tok=strtok(NULL," \n");
            }
            if(out) fclose(out);
        }
    }
    fclose(snap);
    printf("restored %s\n",snapname);
    return 0;
}

static void http_serve_one(int fd,const char *repo){
    char req[65536];
    ssize_t r=read(fd,req,sizeof req-1);
    if(r<=0) return;
    req[r]=0;
    char method[16], path[1024];
    sscanf(req,"%15s %1023s",method,path);
    if(strcmp(method,"GET")==0 && strncmp(path,"/chunks/",8)==0){
        char fpath[2048];
        snprintf(fpath,sizeof fpath,"%s/chunks/%s",repo,path+8);
        FILE *f=fopen(fpath,"rb");
        if(!f){ const char *r4="HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"; write(fd,r4,strlen(r4)); return;}
        fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
        char hdr[256];
        snprintf(hdr,sizeof hdr,"HTTP/1.1 200 OK\r\nContent-Length: %ld\r\n\r\n",sz);
        write(fd,hdr,strlen(hdr));
        char buf[4096]; size_t n;
        while((n=fread(buf,1,sizeof buf,f))>0) write(fd,buf,n);
        fclose(f);
    } else if(strcmp(method,"PUT")==0 && strncmp(path,"/chunks/",8)==0){
        char *body=strstr(req,"\r\n\r\n");
        int hdr_len = body? body-req+4 : r;
        long cl=0;
        char *clh=strstr(req,"Content-Length:");
