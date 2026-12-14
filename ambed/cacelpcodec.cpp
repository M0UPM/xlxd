//
//  cacelpcodec.cpp — ambed TETRA ACELP wrapper over outerplane/tetra-codec.
//  SPDX: GPL-3.0-or-later. Codec source under octetra/ (ETSI-derived, fetched).
//
#include "cacelpcodec.h"
extern "C" {
    #include "octetra/tetra-codec.h"
}

CAcelpCodec::CAcelpCodec() : m_pEnc(nullptr), m_pDec(nullptr) {}
CAcelpCodec::~CAcelpCodec()
{
    if ( m_pEnc ) tetra_codec_destroy(m_pEnc);
    if ( m_pDec ) tetra_codec_destroy(m_pDec);
}
void CAcelpCodec::InitEncoder(void) { if ( !m_pEnc ) m_pEnc = tetra_encoder_create(); }
void CAcelpCodec::InitDecoder(void) { if ( !m_pDec ) m_pDec = tetra_decoder_create(); }

void CAcelpCodec::DecodeCoded(const uint8_t coded[ACELP_CODED_BYTES], int16_t pcm[ACELP_PCM_FRAME], int bfi)
{
    if ( !m_pDec ) InitDecoder();
    tetra_decode(m_pDec, coded, pcm, bfi);
}
void CAcelpCodec::EncodeCoded(const int16_t pcm[ACELP_PCM_FRAME], uint8_t coded[ACELP_CODED_BYTES])
{
    if ( !m_pEnc ) InitEncoder();
    tetra_encode(m_pEnc, pcm, coded);
}
