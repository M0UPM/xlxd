//
//  cacelpcodec.cpp — ETSI EN 300 395-2 TETRA ACELP codec wrapper for ambed.
//  SPDX: GPL-3.0-or-later (wrapper). ETSI reference source under tetra/.
//
#include "cacelpcodec.h"
#include <cstring>

// The ETSI reference codec is C with file-level state. Pull its prototypes and
// the one global the encoder reads from (new_speech) in via C linkage.
extern "C" {
    typedef short Word16;
    void Init_Pre_Process(void);
    void Init_Coder_Tetra(void);
    void Coder_Tetra(Word16 ana[], Word16 synth[]);
    void Pre_Process(Word16 signal[], Word16 lg);
    void Prm2bits_Tetra(Word16 prm[], Word16 bits[]);

    void Init_Decod_Tetra(void);
    void Decod_Tetra(Word16 parm[], Word16 synth[]);
    void Bits2prm_Tetra(Word16 bits[], Word16 prm[]);
    void Post_Process(Word16 signal[], Word16 lg);

    extern Word16 *new_speech;      // encoder input buffer (set by Init_Coder_Tetra)
}

CAcelpCodec::CAcelpCodec() : m_bEncInit(false), m_bDecInit(false) {}
CAcelpCodec::~CAcelpCodec() {}

void CAcelpCodec::InitEncoder(void)
{
    Init_Pre_Process();
    Init_Coder_Tetra();
    m_bEncInit = true;
}

void CAcelpCodec::InitDecoder(void)
{
    Init_Decod_Tetra();
    m_bDecInit = true;
}

void CAcelpCodec::Encode(const int16_t pcm[ACELP_PCM_FRAME],
                         int16_t serial[ACELP_SERIAL_SIZE])
{
    if ( !m_bEncInit ) InitEncoder();

    Word16 ana[ACELP_ANA_SIZE];
    Word16 syn[ACELP_PCM_FRAME];

    // copy PCM into the codec's global input buffer, then run the chain
    memcpy(new_speech, pcm, ACELP_PCM_FRAME * sizeof(Word16));
    Pre_Process(new_speech, (Word16)ACELP_PCM_FRAME);
    Coder_Tetra(ana, syn);
    Prm2bits_Tetra(ana, (Word16 *)serial);
}

void CAcelpCodec::Decode(const int16_t serial[ACELP_SERIAL_SIZE],
                         int16_t pcm[ACELP_PCM_FRAME])
{
    if ( !m_bDecInit ) InitDecoder();

    Word16 parm[ACELP_PRM_SIZE];
    Word16 synth[ACELP_PCM_FRAME];

    Bits2prm_Tetra((Word16 *)serial, parm);
    Decod_Tetra(parm, synth);
    Post_Process(synth, (Word16)ACELP_PCM_FRAME);

    memcpy(pcm, synth, ACELP_PCM_FRAME * sizeof(Word16));
}
