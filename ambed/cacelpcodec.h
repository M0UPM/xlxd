//
//  cacelpcodec.h
//  ambed — software TETRA ACELP codec (ETSI EN 300 395-2) wrapper.
//
//  Wraps the ETSI TETRA speech codec reference source (tetra/) behind a small
//  C++ class, in the style of ambed's CCodec2, exposing PCM<->ACELP so ambed
//  can transcode the TETRA (Brew) leg in software and hand PCM to the DVSI
//  hardware for AMBE encode/decode — exactly as the IMBE software path does.
//
//  Frame geometry (ETSI EN 300 395-2):
//    - PCM frame   : 240 x int16 samples (30 ms @ 8 kHz)
//    - serial frame: 138 x int16 "soft bits" (the codec's native serial form)
//  NB: DMR/ambed elsewhere use 160-sample (20 ms) frames; reframing 240<->160
//  is handled by the caller / signal path, not this codec.
//
//  State note: the ETSI reference keeps encoder and decoder state in file-level
//  statics, so at most ONE encoder and ONE decoder instance may be active at a
//  time. Fine for the PoC; a re-entrant refactor is a later step if ambed needs
//  concurrent ACELP streams.
//
//  SPDX: GPL-3.0-or-later (wrapper). The ETSI reference source under tetra/ is
//  ETSI copyright, fetched at build time, not redistributed here.
//
#ifndef cacelpcodec_h
#define cacelpcodec_h

#include <cstdint>

#define ACELP_PCM_FRAME     240     // int16 samples per 30 ms frame
#define ACELP_SERIAL_SIZE   138     // int16 soft-bits per frame
#define ACELP_ANA_SIZE      23      // encoder analysis params
#define ACELP_PRM_SIZE      24      // decoder params

class CAcelpCodec
{
public:
    CAcelpCodec();
    ~CAcelpCodec();

    // one-time init for the chosen direction(s)
    void InitEncoder(void);
    void InitDecoder(void);

    // Encode one 240-sample PCM frame -> 138 serial soft-bits.
    void Encode(const int16_t pcm[ACELP_PCM_FRAME], int16_t serial[ACELP_SERIAL_SIZE]);

    // Decode 138 serial soft-bits -> one 240-sample PCM frame.
    void Decode(const int16_t serial[ACELP_SERIAL_SIZE], int16_t pcm[ACELP_PCM_FRAME]);

private:
    bool m_bEncInit;
    bool m_bDecInit;
};

#endif /* cacelpcodec_h */
