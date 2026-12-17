    *outlen=inlen-28;
    *out=malloc(*outlen?*outlen:1);
    EVP_CIPHER_CTX *ctx=EVP_CIPHER_CTX_new();
    EVP_DecryptInit_ex(ctx,EVP_aes_256_gcm(),NULL,KEY,in);
    int len=0,tlen=0;
    EVP_DecryptUpdate(ctx,*out,&len,in+28,inlen-28);
    EVP_CIPHER_CTX_ctrl(ctx,EVP_CTRL_GCM_SET_TAG,16,(void*)(in+12));
    int ok=EVP_DecryptFinal_ex(ctx,*out+len,&tlen);
    EVP_CIPHER_CTX_free(ctx);
    if(ok!=1){ free(*out); *out=NULL; return -1;}
    return 0;
}

static void ensure_repo(const char *repo){
    char p[1024];
    snprintf(p,sizeof p,"%s",repo); mkdir(p,0777);
    snprintf(p,sizeof p,"%s/chunks",repo); mkdir(p,0777);
    snprintf(p,sizeof p,"%s/snapshots",repo); mkdir(p,0777);
}

static int store_chunk(const char *repo,const void *data,size_t len,char *hashhex){
    unsigned char h[32]; sha256(data,len,h);
    char *hx=hexstr(h,32);
    strcpy(hashhex,hx);
    char path[1024];
    snprintf(path,sizeof path,"%s/chunks/%s",repo,hx);
    if(access(path,F_OK)==0){ free(hx); return 0; }
    unsigned char *enc; size_t enclen;
    aes_encrypt(data,len,&enc,&enclen);
    FILE *f=fopen(path,"wb");
    if(!f){ free(enc); free(hx); return -1;}
    fwrite(enc,1,enclen,f); fclose(f);
    free(enc); free(hx);
    return 0;
}

static void backup_file(const char *repo, const char *fullpath, const char *relpath, FILE *snap){
    FILE *f=fopen(fullpath,"rb");
    if(!f) return;
    fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
    unsigned char *buf=malloc(sz>0?sz:1);
    fread(buf,1,sz,f); fclose(f);
    size_t pos=0;
    fprintf(snap,"file %s %ld\n",relpath,sz);
    fprintf(snap,"chunks");
    while(pos < (size_t)sz){
        size_t clen = sz-pos; if(clen>4096) clen=4096;
        char hashhex[65];
        store_chunk(repo,buf+pos,clen,hashhex);
        fprintf(snap," %s",hashhex);
        pos+=clen;
    }
    fprintf(snap,"\n");
    free(buf);
}

static void walk_dir(const char *repo,const char *base,const char *cur,FILE *snap){
    char path[1024];
    if(cur[0]) snprintf(path,sizeof path,"%s/%s",base,cur); else snprintf(path,sizeof path,"%s",base);
    DIR *d=opendir(path);
    if(!d) return;
    struct dirent *de;
    while((de=readdir(d))){
        if(de->d_name[0]=='.') continue;
        char rel[1024];
        if(cur[0]) snprintf(rel,sizeof rel,"%s/%s",cur,de->d_name); else snprintf(rel,sizeof rel,"%s",de->d_name);
        char full[1024];
        snprintf(full,sizeof full,"%s/%s",base,rel);
        struct stat st;
        if(stat(full,&st)!=0) continue;
        if(S_ISDIR(st.st_mode)) walk_dir(repo,base,rel,snap);
        else if(S_ISREG(st.st_mode)) backup_file(repo,full,rel,snap);
    }
    closedir(d);
}

int backupd_backup(const char *src, const char *repo, const char *snapname){
    derive_key();
    ensure_repo(repo);
    char snapPath[1024];
    snprintf(snapPath,sizeof snapPath,"%s/snapshots/%s",repo,snapname);
    FILE *snap=fopen(snapPath,"w");
    if(!snap) return -1;
    fprintf(snap,"snapshot %s\n",snapname);
    walk_dir(repo,src,"",snap);
