// Stand-in (botw-recomp, MIT): EVP digest API, SHA-1 only.
#pragma once
#include "openssl/sha.h"
struct EVP_MD { int type; };
struct EVP_MD_CTX;
typedef struct engine_st ENGINE;
EVP_MD_CTX* EVP_MD_CTX_new();
void EVP_MD_CTX_free(EVP_MD_CTX* ctx);
const EVP_MD* EVP_sha1();
int EVP_DigestInit(EVP_MD_CTX* ctx, const EVP_MD* type);
int EVP_DigestUpdate(EVP_MD_CTX* ctx, const void* d, size_t cnt);
int EVP_DigestFinal_ex(EVP_MD_CTX* ctx, unsigned char* md, unsigned int* s);
