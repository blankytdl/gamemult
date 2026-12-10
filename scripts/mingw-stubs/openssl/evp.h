// Declarations only: lets MinGW syntax-check the Watch together sources in CI without a Windows OpenSSL (the real build links vcpkg OpenSSL). Never linked.
#pragma once
#define EVP_MAX_MD_SIZE 64
struct EVP_MD; struct EVP_MD_CTX;
const EVP_MD *EVP_md5(); const EVP_MD *EVP_sha256(); EVP_MD_CTX *EVP_MD_CTX_new(); void EVP_MD_CTX_free( EVP_MD_CTX * );
int EVP_DigestInit_ex( EVP_MD_CTX *, const EVP_MD *, void * ); int EVP_DigestUpdate( EVP_MD_CTX *, const void *, unsigned long ); int EVP_DigestFinal_ex( EVP_MD_CTX *, unsigned char *, unsigned * );
