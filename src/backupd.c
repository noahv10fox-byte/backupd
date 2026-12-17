#define _GNU_SOURCE
#include "backupd.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>

typedef struct evp_md_ctx_st EVP_MD_CTX;
typedef struct evp_cipher_ctx_st EVP_CIPHER_CTX;
typedef struct evp_md_st EVP_MD;
typedef struct evp_cipher_st EVP_CIPHER;
extern EVP_MD_CTX *EVP_MD_CTX_new(void);
extern void EVP_MD_CTX_free(EVP_MD_CTX*);
extern const EVP_MD *EVP_sha256(void);
extern int EVP_DigestInit_ex(EVP_MD_CTX*,const EVP_MD*,void*);
extern int EVP_DigestUpdate(EVP_MD_CTX*,const void*,size_t);
extern int EVP_DigestFinal_ex(EVP_MD_CTX*,unsigned char*,unsigned int*);
extern EVP_CIPHER_CTX *EVP_CIPHER_CTX_new(void);
extern void EVP_CIPHER_CTX_free(EVP_CIPHER_CTX*);
extern const EVP_CIPHER *EVP_aes_256_gcm(void);
extern int EVP_EncryptInit_ex(EVP_CIPHER_CTX*,const EVP_CIPHER*,void*,const unsigned char*,const unsigned char*);
extern int EVP_EncryptUpdate(EVP_CIPHER_CTX*,unsigned char*,int*,const unsigned char*,int);
extern int EVP_EncryptFinal_ex(EVP_CIPHER_CTX*,unsigned char*,int*);
extern int EVP_DecryptInit_ex(EVP_CIPHER_CTX*,const EVP_CIPHER*,void*,const unsigned char*,const unsigned char*);
extern int EVP_DecryptUpdate(EVP_CIPHER_CTX*,unsigned char*,int*,const unsigned char*,int);
extern int EVP_DecryptFinal_ex(EVP_CIPHER_CTX*,unsigned char*,int*);
extern int EVP_CIPHER_CTX_ctrl(EVP_CIPHER_CTX*,int,int,void*);

#define EVP_CTRL_GCM_GET_TAG 0x10
#define EVP_CTRL_GCM_SET_TAG 0x11

static unsigned char KEY[32] = {0};
static void derive_key(void){
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    EVP_DigestInit_ex(ctx,EVP_sha256(),NULL);
    const char *p="backupd-secret";
    EVP_DigestUpdate(ctx,p,strlen(p));
    unsigned int l; EVP_DigestFinal_ex(ctx,(unsigned char*)KEY,&l);
    EVP_MD_CTX_free(ctx);
}
static int sha256(const void *d,size_t n,unsigned char out[32]){
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    EVP_DigestInit_ex(ctx,EVP_sha256(),NULL);
    EVP_DigestUpdate(ctx,d,n);
    unsigned int l; EVP_DigestFinal_ex(ctx,out,&l);
    EVP_MD_CTX_free(ctx);
    return 0;
}
static char *hexstr(const unsigned char *d,size_t n){
    char *s=malloc(n*2+1);
    for(size_t i=0;i<n;i++) sprintf(s+i*2,"%02x",d[i]);
    s[n*2]=0;
    return s;
}

static int aes_encrypt(const unsigned char *pt,size_t ptlen,unsigned char **out,size_t *outlen){
    *outlen=12+16+ptlen;
    *out=malloc(*outlen);
    unsigned char *iv=*out;
    memset(iv,0,12);
    EVP_CIPHER_CTX *ctx=EVP_CIPHER_CTX_new();
    EVP_EncryptInit_ex(ctx,EVP_aes_256_gcm(),NULL,KEY,iv);
    int len=0, tlen=0;
    EVP_EncryptUpdate(ctx,*out+28,&len,pt,ptlen);
    EVP_EncryptFinal_ex(ctx,*out+28+len,&tlen);
    EVP_CIPHER_CTX_ctrl(ctx,EVP_CTRL_GCM_GET_TAG,16,*out+12);
    EVP_CIPHER_CTX_free(ctx);
    return 0;
}
static int aes_decrypt(const unsigned char *in,size_t inlen,unsigned char **out,size_t *outlen){
    if(inlen<28) return -1;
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
        close(fd);
    }
    return 0;
}
