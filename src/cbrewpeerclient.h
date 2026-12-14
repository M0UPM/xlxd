//
//  cbrewpeerclient.h
//  xlxd — a Brew (TETRA) subscriber represented as a reflector client.
//  Mirrors cp25peerclient. SPDX: GPL-3.0-or-later
//
#ifndef cbrewpeerclient_h
#define cbrewpeerclient_h

#include "cclient.h"

////////////////////////////////////////////////////////////////////////////////////////

class CBrewPeerClient : public CClient
{
public:
    // constructors
    CBrewPeerClient() : CClient() {}
    CBrewPeerClient(const CCallsign &cs, const CIp &ip, char module = ' ')
        : CClient(cs, ip, module) {}
    CBrewPeerClient(const CBrewPeerClient &c) : CClient(c) {}

    // destructor
    virtual ~CBrewPeerClient() {}

    // identity
    int         GetProtocol(void) const         { return PROTOCOL_BREW; }
    int         GetProtocolRevision(void) const { return 0; }
    const char *GetProtocolName(void) const     { return "BREW"; }
    int         GetCodec(void) const            { return CODEC_ACELP; }
    bool        IsPeer(void) const              { return true; }

    // status — Brew clients are alive while their WS connection is up; the
    // protocol handler prunes them on disconnect, so report alive here.
    bool IsAlive(void) const                    { return true; }

    // reporting
    void WriteXml(std::ofstream &) {}
};

////////////////////////////////////////////////////////////////////////////////////////
#endif /* cbrewpeerclient_h */
