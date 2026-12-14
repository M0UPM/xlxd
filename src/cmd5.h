//
//  cmd5.h
//  xlxd — standalone MD5 (public-domain algorithm) for Brew HTTP Digest auth.
//  Avoids linking OpenSSL/libcrypto just for Digest. SPDX: GPL-3.0-or-later
//  (the MD5 algorithm itself is RFC 1321, reference implementation public domain)
//

#ifndef cmd5_h
#define cmd5_h

#include <cstdint>
#include <cstddef>
#include <string>

class CMd5
{
public:
    CMd5();
    void   Update(const uint8_t *data, size_t len);
    void   Final(uint8_t out[16]);

    // convenience: MD5 of a string, returned as lowercase hex (32 chars)
    static std::string HexDigest(const std::string &in);

private:
    void Transform(const uint8_t block[64]);
    uint32_t m_State[4];
    uint64_t m_Count;          // total bytes
    uint8_t  m_Buffer[64];
    size_t   m_BufLen;
};

#endif /* cmd5_h */
