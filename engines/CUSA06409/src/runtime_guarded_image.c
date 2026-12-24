/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "runtime_guarded_image.h"
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Minecraft Story Mode CUSA06409 1.00 linked image. */
int runtime_guarded_image_verify(const char *path) {
    static const unsigned char expected[32]={0xc4,0xa2,0xec,0x9d,0xbb,0xf8,0x69,0xb2,0x52,0xc3,0x2c,0xe1,0x1f,0xba,0x0,0x94,0xcb,0x12,0x64,0x3d,0xe5,0x29,0x91,0x4e,0xb4,0xd3,0xa2,0xbf,0xe3,0x6e,0x8,0xd6};
    if (!path) return 0;
    FILE *file=fopen(path,"rb");
    if (!file) return 0;
    BCRYPT_ALG_HANDLE algorithm=NULL;
    BCRYPT_HASH_HANDLE hash=NULL;
    unsigned char *object=NULL, digest[32], data[16384];
    DWORD object_bytes=0,returned=0;
    int ok=0;
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,NULL,0)<0 ||
        BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,(PUCHAR)&object_bytes,sizeof(object_bytes),&returned,0)<0)
        goto finish;
    object=malloc(object_bytes);
    if (!object || BCryptCreateHash(algorithm,&hash,object,object_bytes,NULL,0,0)<0) goto finish;
    size_t count;
    while ((count=fread(data,1,sizeof(data),file))!=0)
        if (BCryptHashData(hash,data,(ULONG)count,0)<0) goto finish;
    if (ferror(file) || BCryptFinishHash(hash,digest,sizeof(digest),0)<0) goto finish;
    ok=!memcmp(digest,expected,sizeof(digest));
finish:
    if (hash) BCryptDestroyHash(hash);
    free(object);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    fclose(file);
    return ok;
}
