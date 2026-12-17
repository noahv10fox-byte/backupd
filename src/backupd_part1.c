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
