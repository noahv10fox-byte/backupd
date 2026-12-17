        if(clh) sscanf(clh,"Content-Length: %ld",&cl);
        char fpath[2048];
        snprintf(fpath,sizeof fpath,"%s/chunks/%s",repo,path+8);
        FILE *f=fopen(fpath,"wb");
        size_t already = r - hdr_len;
        if(f){
            if(already>0) fwrite(req+hdr_len,1,already,f);
            long remain=cl-already;
            char buf[4096];
            while(remain>0){
                ssize_t got=read(fd,buf,remain>sizeof buf?sizeof buf:remain);
                if(got<=0) break;
                fwrite(buf,1,got,f);
                remain-=got;
            }
            fclose(f);
        }
        const char *ok="HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        write(fd,ok,strlen(ok));
    } else if(strcmp(method,"GET")==0 && strncmp(path,"/snapshots/",11)==0){
        char fpath[2048];
        snprintf(fpath,sizeof fpath,"%s/snapshots/%s",repo,path+11);
        FILE *f=fopen(fpath,"rb");
        if(!f){ const char *r4="HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"; write(fd,r4,strlen(r4)); return;}
        fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
        char hdr[256];
        snprintf(hdr,sizeof hdr,"HTTP/1.1 200 OK\r\nContent-Length: %ld\r\n\r\n",sz);
        write(fd,hdr,strlen(hdr));
        char buf[4096]; size_t n;
        while((n=fread(buf,1,sizeof buf,f))>0) write(fd,buf,n);
        fclose(f);
    } else if(strcmp(method,"PUT")==0 && strncmp(path,"/snapshots/",11)==0){
        char *body=strstr(req,"\r\n\r\n");
        int hdr_len = body? body-req+4 : r;
        long cl=0;
        char *clh=strstr(req,"Content-Length:");
        if(clh) sscanf(clh,"Content-Length: %ld",&cl);
        char fpath[2048];
        snprintf(fpath,sizeof fpath,"%s/snapshots/%s",repo,path+11);
        FILE *f=fopen(fpath,"wb");
        size_t already = r - hdr_len;
        if(f){
            if(already>0) fwrite(req+hdr_len,1,already,f);
            long remain=cl-already;
            char buf[4096];
            while(remain>0){
                ssize_t got=read(fd,buf,remain>sizeof buf?sizeof buf:remain);
                if(got<=0) break;
                fwrite(buf,1,got,f);
                remain-=got;
            }
            fclose(f);
        }
        const char *ok="HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        write(fd,ok,strlen(ok));
    } else {
        const char *r4="HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
        write(fd,r4,strlen(r4));
    }
}

int backupd_serve(const char *repo,int port){
    ensure_repo(repo);
    derive_key();
    int srv=socket(AF_INET,SOCK_STREAM,0);
    int opt=1; setsockopt(srv,SOL_SOCKET,SO_REUSEADDR,&opt,sizeof opt);
    struct sockaddr_in addr; memset(&addr,0,sizeof addr);
    addr.sin_family=AF_INET; addr.sin_addr.s_addr=htonl(INADDR_ANY); addr.sin_port=htons(port);
    if(bind(srv,(struct sockaddr*)&addr,sizeof addr)!=0){ perror("bind"); return 1;}
    listen(srv,16);
    for(;;){
        int fd=accept(srv,NULL,NULL);
        if(fd<0) continue;
        http_serve_one(fd,repo);
