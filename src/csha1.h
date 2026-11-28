//
//  csha1.h — standalone SHA-1 (RFC 3174) for the WebSocket RFC 6455 handshake
//  accept-key. Part of xlxd. SPDX: GPL-3.0-or-later
//
#ifndef csha1_h
#define csha1_h
#include <cstdint>
#include <cstddef>
#include <string>

class CSha1
{
public:
    // SHA-1 of `in`, result as 20 raw bytes into out[20].
    static void Hash(const uint8_t *in, size_t len, uint8_t out[20]);
    // Base64 of arbitrary bytes (for Sec-WebSocket-Accept).
    static std::string Base64(const uint8_t *in, size_t len);
};
#endif /* csha1_h */
