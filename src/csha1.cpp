//
//  csha1.cpp — RFC 3174 SHA-1 + base64. Part of xlxd. SPDX: GPL-3.0-or-later
//
#include "csha1.h"
#include <cstring>

#define ROTL32(x,c) (((x) << (c)) | ((x) >> (32-(c))))

void CSha1::Hash(const uint8_t *msg, size_t len, uint8_t out[20])
{
    uint32_t h0=0x67452301,h1=0xEFCDAB89,h2=0x98BADCFE,h3=0x10325476,h4=0xC3D2E1F0;

    uint64_t ml = (uint64_t)len * 8;
    // padded message length (multiple of 64)
    size_t total = len + 1;
    while (total % 64 != 56) total++;
    total += 8;
    uint8_t *buf = new uint8_t[total];
    memcpy(buf, msg, len);
    buf[len] = 0x80;
    for (size_t i=len+1; i<total-8; i++) buf[i]=0;
    for (int i=0;i<8;i++) buf[total-1-i] = (uint8_t)(ml >> (8*i));

    for (size_t off=0; off<total; off+=64)
    {
        uint32_t w[80];
        for (int i=0;i<16;i++)
            w[i] = ((uint32_t)buf[off+i*4]<<24)|((uint32_t)buf[off+i*4+1]<<16)|
                   ((uint32_t)buf[off+i*4+2]<<8)|((uint32_t)buf[off+i*4+3]);
        for (int i=16;i<80;i++)
            w[i] = ROTL32(w[i-3]^w[i-8]^w[i-14]^w[i-16], 1);

        uint32_t a=h0,b=h1,c=h2,d=h3,e=h4;
        for (int i=0;i<80;i++)
        {
            uint32_t f,k;
            if (i<20)      { f=(b&c)|((~b)&d);          k=0x5A827999; }
            else if (i<40) { f=b^c^d;                   k=0x6ED9EBA1; }
            else if (i<60) { f=(b&c)|(b&d)|(c&d);       k=0x8F1BBCDC; }
            else           { f=b^c^d;                   k=0xCA62C1D6; }
            uint32_t tmp = ROTL32(a,5)+f+e+k+w[i];
            e=d; d=c; c=ROTL32(b,30); b=a; a=tmp;
        }
        h0+=a; h1+=b; h2+=c; h3+=d; h4+=e;
    }
    delete[] buf;

    uint32_t h[5]={h0,h1,h2,h3,h4};
    for (int i=0;i<5;i++) { out[i*4]=(uint8_t)(h[i]>>24); out[i*4+1]=(uint8_t)(h[i]>>16);
                            out[i*4+2]=(uint8_t)(h[i]>>8); out[i*4+3]=(uint8_t)(h[i]); }
}

std::string CSha1::Base64(const uint8_t *in, size_t len)
{
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i=0;
    while (i+3 <= len)
    {
        uint32_t n = (in[i]<<16)|(in[i+1]<<8)|in[i+2];
        out += tbl[(n>>18)&63]; out += tbl[(n>>12)&63];
        out += tbl[(n>>6)&63];  out += tbl[n&63];
        i+=3;
    }
    if (len-i == 1) { uint32_t n=in[i]<<16; out+=tbl[(n>>18)&63]; out+=tbl[(n>>12)&63]; out+="=="; }
    else if (len-i == 2){ uint32_t n=(in[i]<<16)|(in[i+1]<<8); out+=tbl[(n>>18)&63]; out+=tbl[(n>>12)&63]; out+=tbl[(n>>6)&63]; out+="="; }
    return out;
}
