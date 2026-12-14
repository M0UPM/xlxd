//
//  cacelpcodec.h — TETRA ACELP codec wrapper for ambed.
//  Now backed by the reentrant outerplane/tetra-codec packaging (octetra/),
//  which takes 18-byte packed frames + a bfi flag. SPDX: GPL-3.0-or-later.
//
#ifndef cacelpcodec_h
#define cacelpcodec_h
#include <cstdint>

#define ACELP_PCM_FRAME     240     // int16 samples per 30 ms frame
#define ACELP_CODED_BYTES   18      // 137 bits packed MSB-first per frame
#define ACELP_PACKED_BYTES  35      // 2 x 137-bit frames packed MSB-first (+6 pad)
#define ACELP_FRAMES_IN     2       // ACELP frames per Brew traffic message
#define ACELP_OUT_BYTES     (1 + ACELP_PACKED_BYTES)   // response slot: valid flag + 35 packed bytes

struct tetra_codec;  // opaque, from octetra/tetra-codec.h

class CAcelpCodec
{
public:
    CAcelpCodec();
    ~CAcelpCodec();
    void InitEncoder(void);
    void InitDecoder(void);
    // Decode one 18-byte packed ACELP frame -> 240-sample PCM. bfi=0 good frame.
    void DecodeCoded(const uint8_t coded[ACELP_CODED_BYTES], int16_t pcm[ACELP_PCM_FRAME], int bfi);
    // Encode one 240-sample PCM frame -> 18-byte packed ACELP.
    void EncodeCoded(const int16_t pcm[ACELP_PCM_FRAME], uint8_t coded[ACELP_CODED_BYTES]);
private:
    tetra_codec *m_pEnc;
    tetra_codec *m_pDec;
};
#endif /* cacelpcodec_h */
