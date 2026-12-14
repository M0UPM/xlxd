//
//  cmd5.cpp  —  RFC 1321 MD5, compact public-domain-style implementation.
//  Part of xlxd. SPDX: GPL-3.0-or-later
//
#include "cmd5.h"
#include <cstring>
#include <cstdio>

#define ROTL(x,c) (((x) << (c)) | ((x) >> (32-(c))))

static const uint32_t K[64] = {
    0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
    0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
    0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
    0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
    0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
    0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
    0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
    0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391
};
static const uint32_t S[64] = {
    7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
    5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
    4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
    6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
};

CMd5::CMd5()
{
    m_State[0]=0x67452301; m_State[1]=0xefcdab89;
    m_State[2]=0x98badcfe; m_State[3]=0x10325476;
    m_Count=0; m_BufLen=0;
}

void CMd5::Transform(const uint8_t block[64])
{
    uint32_t M[16];
    for (int i=0;i<16;i++)
        M[i] = (uint32_t)block[i*4] | ((uint32_t)block[i*4+1]<<8) |
               ((uint32_t)block[i*4+2]<<16) | ((uint32_t)block[i*4+3]<<24);

    uint32_t a=m_State[0],b=m_State[1],c=m_State[2],d=m_State[3];
    for (int i=0;i<64;i++)
    {
        uint32_t f; int g;
        if (i<16)      { f=(b&c)|(~b&d);        g=i; }
        else if (i<32) { f=(d&b)|(~d&c);        g=(5*i+1)&15; }
        else if (i<48) { f=b^c^d;               g=(3*i+5)&15; }
        else           { f=c^(b|~d);            g=(7*i)&15; }
        uint32_t tmp=d; d=c; c=b;
        b = b + ROTL(a+f+K[i]+M[g], S[i]);
        a = tmp;
    }
    m_State[0]+=a; m_State[1]+=b; m_State[2]+=c; m_State[3]+=d;
}

void CMd5::Update(const uint8_t *data, size_t len)
{
    m_Count += len;
    while (len > 0)
    {
        size_t n = 64 - m_BufLen;
        if (n > len) n = len;
        memcpy(m_Buffer + m_BufLen, data, n);
        m_BufLen += n; data += n; len -= n;
        if (m_BufLen == 64) { Transform(m_Buffer); m_BufLen = 0; }
    }
}

void CMd5::Final(uint8_t out[16])
{
    uint64_t bitlen = m_Count * 8;
    uint8_t pad = 0x80;
    Update(&pad, 1);
    uint8_t zero = 0;
    while (m_BufLen != 56) Update(&zero, 1);
    uint8_t lenbytes[8];
    for (int i=0;i<8;i++) lenbytes[i] = (uint8_t)(bitlen >> (8*i));
    Update(lenbytes, 8);
    for (int i=0;i<4;i++)
    {
        out[i*4]   = (uint8_t)(m_State[i]);
        out[i*4+1] = (uint8_t)(m_State[i]>>8);
        out[i*4+2] = (uint8_t)(m_State[i]>>16);
        out[i*4+3] = (uint8_t)(m_State[i]>>24);
    }
}

std::string CMd5::HexDigest(const std::string &in)
{
    CMd5 md5;
    md5.Update((const uint8_t *)in.data(), in.size());
    uint8_t d[16]; md5.Final(d);
    char hex[33];
    for (int i=0;i<16;i++) sprintf(hex+i*2, "%02x", d[i]);
    hex[32]=0;
    return std::string(hex);
}
