//
//  cbrewprotocol.h
//  xlxd
//
//  Created for Brew (TETRA/TetraPack) reflector server support
//
// ----------------------------------------------------------------------------
//    This file is part of xlxd.
//
//    xlxd is free software: you can redistribute it and/or modify
//    it under the terms of the GNU General Public License as published by
//    the Free Software Foundation, either version 3 of the License, or
//    (at your option) any later version.
//
//    xlxd is distributed in the hope that it will be useful,
//    but WITHOUT ANY WARRANTY; without even the implied warranty of
//    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//    GNU General Public License for more details.
//
//    You should have received a copy of the GNU General Public License
//    along with xlxd.  If not, see <http://www.gnu.org/licenses/>.
// ----------------------------------------------------------------------------

#ifndef cbrewprotocol_h
#define cbrewprotocol_h

#include <cstring>
#include <vector>
#include <map>
#include <mutex>
#include <atomic>
#include "ctimepoint.h"
#include "cprotocol.h"
#include "cdvheaderpacket.h"
#include "cdvframepacket.h"
#include "cdvlastframepacket.h"
#include "cbrewdefines.h"
#include "cbrewwsserver.h"

////////////////////////////////////////////////////////////////////////////////////////
//
// Brew is the TETRA/TetraPack protocol. Unlike every other xlxd protocol it is
// NOT UDP: it is a WebSocket server (wss, HTTP Digest auth) that FlowStation /
// BlueStation units connect INTO. This protocol handler therefore terminates a
// WebSocket connection per peer, runs the Brew call state machine, and relays
// ACELP voice (transcoded via ambed) into reflector modules.
//
// GSSI<->module uses the DMR 4000-block convention (4001->A ... 4026->Z);
// see the DmrDstIdToModule / ModuleToDmrDestId overrides below.
//
// NOTE: this is the scaffold. The WebSocket/TLS/Digest transport and the per-
// connection state machine are stubbed and filled in incrementally — see
// BREW_SERVER_SPEC.md §9 build order.
//
////////////////////////////////////////////////////////////////////////////////////////

// Per-module outgoing stream cache (mirrors CP25StreamCacheItem).
class CBrewStreamCacheItem
{
public:
    CBrewStreamCacheItem()  { m_uiSrcId = 0; m_uiDstTg = 0; m_uiFrameCount = 0; m_bTxActive = false; m_uiTxGssi = 0; m_uiTxTalker = 0; m_bHasSrcIp = false; m_uiSrcStreamId = 0; memset(m_TxUuid, 0, sizeof(m_TxUuid)); }
    ~CBrewStreamCacheItem() {}

    std::mutex       m_Mutex;
    CDvHeaderPacket  m_dvHeader;
    uint32_t         m_uiSrcId;         // ISSI of current talker
    CIp              m_SrcIp;           // Brew connection the current call came in on
    bool             m_bHasSrcIp;
    uint16_t         m_uiSrcStreamId;   // reflector stream id of that call
    uint32_t         m_uiDstTg;         // GSSI of current group
    unsigned int     m_uiFrameCount;
    // outgoing call to Brew subscribers: set on header/voice, cleared on the
    // last frame; if no packet arrives for BREW_TX_IDLE_TIMEOUT_S while set,
    // the call is ended with a GROUP_IDLE (sources that stop without one)
    bool             m_bTxActive;
    uint32_t         m_uiTxGssi;
    uint32_t         m_uiTxTalker;     // talker id from the call's header
    uint8_t          m_TxUuid[16];     // call id sent with GROUP_TX, traffic and GROUP_IDLE
    CTimePoint       m_TxLastPacket;
};

// A connected Brew subscriber's affiliation state (which GSSIs it wants).
class CBrewSubscriber
{
public:
    CBrewSubscriber() : m_uiIssi(0) {}
    uint32_t                m_uiIssi;       // subscriber ISSI
    CIp                     m_Ip;           // source endpoint / ws connection key
    std::vector<uint32_t>   m_Groups;       // affiliated GSSIs
    CTimePoint              m_LastHeard;
};

class CBrewProtocol : public CProtocol
{
public:
    // true while any TETRA subscriber is connected: the transcoder then
    // makes TETRA (ACELP) the 3rd output for D-Star/DMR calls instead of P25
    static bool HasSubscribers(void)        { return s_iNbSubscribers.load() > 0; }
    // true when a TETRA radio is affiliated to the GSSI of this module
    static bool HasSubscribersOnModule(char module)
    {
        return (module >= 'A') && (module <= 'Z') &&
               ((s_uiModuleMask.load() >> (module - 'A')) & 1U);
    }

    // constructor
    CBrewProtocol();

    // destructor
    virtual ~CBrewProtocol() {}

    // initialization
    bool Init(void);
    void Close(void);

    // split-thread mode (like P25/YSF/NXDN)
    bool UsesSplitThreads(void) const { return true; }
    void RxTask(void);
    void TxTask(void);
    void CheckTxIdle(void);             // end calls whose source stopped without a terminator

    // ── GSSI <-> module: DMR 4000-block convention (override base A..Z=1..26)
    char   DmrDstIdToModule(uint32 gssi) const;     // 4001->A ... 4026->Z, else ' '
    uint32 ModuleToDmrDestId(char module) const;    // 'A'->4001 ... 'Z'->4026

protected:
    // queue / keepalive helpers
    void HandleQueue(void);
    void HandleKeepalives(void);

    // ── WebSocket transport (stubs — filled in next) ─────────────────────────
    // Accept/poll connections, complete the HTTP Digest upgrade on /brew/, and
    // read/write Brew binary messages over the socket. These replace the UDP
    // socket every other protocol uses.
    bool WsServerOpen(uint16 port);
    void WsServerClose(void);
    bool WsAcceptAndAuth(void);                     // digest auth -> upgrade
    bool WsReadMessage(const CIp &, CBuffer *);     // one Brew binary message
    bool WsWriteMessage(const CIp &, const CBuffer &);

    // ── Brew message dispatch (BREW_CLASS_*) ─────────────────────────────────
    void OnBrewMessageIn(const CBuffer &, const CIp &);
    void OnSubscriberIn(uint8 type, const CBuffer &, const CIp &);   // 0xf0
    void OnCallControlIn(uint8 type, const CBuffer &, const CIp &);  // 0xf1
    void OnFrameIn(uint8 type, const CBuffer &, const CIp &);        // 0xf2
    void OnServiceIn(uint8 type, const CBuffer &, const CIp &);      // 0xf4

    // ── call handling ────────────────────────────────────────────────────────
    void OnGroupTxIn(const CBuffer &, const CIp &);     // open stream on module
    void OnGroupIdleIn(const CBuffer &, const CIp &);   // close stream
    void OnTrafficFrameIn(const CBuffer &, const CIp &);// ACELP voice -> ambed

    // ── outgoing (reflector -> Brew) ─────────────────────────────────────────
    void SendGroupTx(const CIp &, const uint8 *uuid, uint32 gssi, uint32 source);
    void SendTrafficFrame(const CIp &, const uint8 *uuid, const uint8 *acelp, uint16 lengthBits);
    void SendGroupIdle(const CIp &, const uint8 *uuid, uint32 gssi, uint8 cause);
    bool IsCallSource(const CIp &target, uint32 srcIssi, bool hasSrcIp, const CIp &srcIp);
    static void NewCallUuid(uint8 *uuid);

    // ── subscriber/affiliation table ─────────────────────────────────────────
    CBrewSubscriber *FindSubscriberByIp(const CIp &);
    CBrewSubscriber *FindSubscriberByIssi(uint32 issi);
    void             AddOrUpdateSubscriber(uint32 issi, const CIp &);
    void             RemoveSubscriber(const CIp &);
    bool             IsAffiliated(const CIp &, uint32 gssi);

    // stream-id from source endpoint (mirrors the P25/YSF pattern)
    uint32 IpToStreamId(const CIp &) const;

    // ── little-endian wire helpers (Brew is LE) ──────────────────────────────
    static uint16 ReadU16LE(const uint8 *p)  { return (uint16)(p[0] | (p[1] << 8)); }
    static uint32 ReadU32LE(const uint8 *p)  { return (uint32)(p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32)p[3]<<24)); }
    static void   WriteU16LE(uint8 *p, uint16 v) { p[0]=(uint8)v; p[1]=(uint8)(v>>8); }
    static void   WriteU32LE(uint8 *p, uint32 v) { p[0]=(uint8)v; p[1]=(uint8)(v>>8); p[2]=(uint8)(v>>16); p[3]=(uint8)(v>>24); }

protected:
    // per-module outgoing stream cache
    std::array<CBrewStreamCacheItem, NB_OF_MODULES>  m_StreamsCache;

    // connected subscribers (keyed by ws connection / ip)
    mutable std::mutex              m_SubscribersMutex;
    // number of connected subscribers, readable without a protocol instance
    static std::atomic<int>         s_iNbSubscribers;
    static std::atomic<uint32_t>    s_uiModuleMask;     // bit n = a subscriber is affiliated to module 'A'+n
    void UpdateModuleMask(void);                        // call with m_SubscribersMutex held
    std::vector<CBrewSubscriber>    m_Subscribers;

    // server protocol version advertised
    uint8                           m_uiServerVersion;

    // the WebSocket server that terminates FlowStation connections
    CBrewWsServer                   m_WsServer;

    // keepalive bookkeeping
    CTimePoint                      m_LastKeepaliveTime;
};

////////////////////////////////////////////////////////////////////////////////////////
#endif /* cbrewprotocol_h */
