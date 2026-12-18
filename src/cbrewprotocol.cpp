//
//  cbrewprotocol.cpp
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

#include "main.h"
#include <iostream>
#include "cbrewprotocol.h"
#include "creflector.h"
#include "cconfig.h"
#include "cbrewpeerclient.h"
#include <random>

std::atomic<int> CBrewProtocol::s_iNbSubscribers(0);
std::atomic<uint32_t> CBrewProtocol::s_uiModuleMask(0);

////////////////////////////////////////////////////////////////////////////////////////
// constructor

CBrewProtocol::CBrewProtocol()
{
    m_uiServerVersion = BREW_SERVER_VERSION;
    for (int i = 0; i < NB_OF_MODULES; i++)
    {
        m_StreamsCache[i].m_uiFrameCount = 0;
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// initialization

bool CBrewProtocol::Init(void)
{
    bool ok;

    // base class
    ok = CProtocol::Init();

    // update the reflector callsign
    m_ReflectorCallsign.PatchCallsign(0, (const uint8 *)"BRW", 3);

    // Brew is a WebSocket SERVER, not a UDP peer. Open the WS listener on
    // [Ports] BREW_PORT, with TLS when [Brew] TLS_ENABLE=1.
    ok &= WsServerOpen(g_Config.GetPort("BREW_PORT"));

    m_LastKeepaliveTime.Now();

    if ( ok )
    {
        std::cout << "Brew protocol initialized (WebSocket server, Brew v"
                  << (int)m_uiServerVersion << ")" << std::endl;
    }
    return ok;
}

void CBrewProtocol::Close(void)
{
    WsServerClose();
    CProtocol::Close();
}

////////////////////////////////////////////////////////////////////////////////////////
// GSSI <-> module: DMR 4000-block convention (overrides base A..Z = 1..26)

char CBrewProtocol::DmrDstIdToModule(uint32 gssi) const
{
    // 4001 -> 'A', 4002 -> 'B', ... 4026 -> 'Z'. 4000 and out-of-range -> none.
    if ( gssi >= BREW_TG_FIRST_MODULE_TG &&
         gssi <  BREW_TG_FIRST_MODULE_TG + (uint32)NB_OF_MODULES )
    {
        return (char)(gssi - BREW_TG_FIRST_MODULE_TG) + 'A';
    }
    return ' ';
}

uint32 CBrewProtocol::ModuleToDmrDestId(char module) const
{
    if ( module >= 'A' && module < 'A' + NB_OF_MODULES )
    {
        return BREW_TG_FIRST_MODULE_TG + (uint32)(module - 'A');
    }
    return 0;
}

////////////////////////////////////////////////////////////////////////////////////////
// split-thread tasks (stubs — message loop filled in next milestone)

void CBrewProtocol::RxTask(void)
{
    // Poll the WebSocket server: accepts new FlowStation connections, runs the
    // HTTP Digest + upgrade handshake, and returns any complete inbound Brew
    // binary messages. Dispatch each one.
    std::vector<CBrewWsServer::Inbound> inbound;
    m_WsServer.Poll(&inbound, 20 /*ms*/);
    for (size_t i = 0; i < inbound.size(); i++)
    {
        OnBrewMessageIn(inbound[i].msg, inbound[i].ip);
    }
}

void CBrewProtocol::TxTask(void)
{
    // Drain the reflector queue and fan voice out to affiliated Brew subscribers.
    HandleQueue();
    CheckTxIdle();
    HandleKeepalives();
    // Pace the Tx loop so it does not busy-spin a CPU core when idle. The base
    // CProtocol::TxThread calls this in a tight while() loop with no blocking of
    // its own (unlike RxTask, which is paced by the 20 ms WebSocket poll), so
    // without a sleep here an empty queue pegs the core at ~100%.
    CTimePoint::TaskSleepFor(5);
}

////////////////////////////////////////////////////////////////////////////////////////
// WebSocket transport (stubs)

bool CBrewProtocol::WsServerOpen(uint16 port)
{
    m_WsServer.SetRealm(BREW_SUBPROTOCOL);
    m_WsServer.SetServerVersion(m_uiServerVersion);
    // PoC credential — wire to the gatekeeper/registry for real auth later.
    // With no credentials set, the server runs in open mode (no Digest).
    // passwordless: Brew challenges for identity (ISSI) but accepts any password
    m_WsServer.SetPasswordless(true);
    return m_WsServer.Open(port, g_Config.IsBrewTlsEnabled(),
                           g_Config.GetBrewTlsCert(), g_Config.GetBrewTlsKey());
}
void CBrewProtocol::WsServerClose(void)             { m_WsServer.Close(); }
bool CBrewProtocol::WsAcceptAndAuth(void)           { return false; }   // handled inside Poll()
bool CBrewProtocol::WsReadMessage(const CIp &, CBuffer *)        { return false; }   // via Poll()
bool CBrewProtocol::WsWriteMessage(const CIp &ip, const CBuffer &b)
{
    return m_WsServer.SendBinary(ip, b.data(), b.size());
}

////////////////////////////////////////////////////////////////////////////////////////
// Brew message dispatch (stubs)

void CBrewProtocol::OnBrewMessageIn(const CBuffer &buf, const CIp &ip)
{
    if ( buf.size() < 2 ) return;
    uint8 cls  = buf.data()[0];
    uint8 type = buf.data()[1];
    switch ( cls )
    {
    case BREW_CLASS_SUBSCRIBER:   OnSubscriberIn(type, buf, ip);  break;
    case BREW_CLASS_CALL_CONTROL: OnCallControlIn(type, buf, ip); break;
    case BREW_CLASS_FRAME:        OnFrameIn(type, buf, ip);       break;
    case BREW_CLASS_SERVICE:      OnServiceIn(type, buf, ip);     break;
    default: /* BREW_CLASS_ERROR or unknown */                   break;
    }
}

// ── Subscriber control (0xf0): register / affiliate ──────────────────────────
// Wire layout: [class,type] number(u32) time(u64) fraction(u32) groups(u32[])
void CBrewProtocol::OnSubscriberIn(uint8 type, const CBuffer &buf, const CIp &ip)
{
    if ( buf.size() < BREW_SUBSCRIBER_MIN_LEN ) return;
    const uint8 *d = buf.data();
    uint32 issi = ReadU32LE(d + 2);

    switch ( type )
    {
    case BREW_SUBSCRIBER_REGISTER:
    case BREW_SUBSCRIBER_REREGISTER:
        AddOrUpdateSubscriber(issi, ip);
        std::cout << "[Brew] subscriber " << issi << " registered from "
                  << (const char *)ip << std::endl;
        break;

    case BREW_SUBSCRIBER_DEREGISTER:
        RemoveSubscriber(ip);
        std::cout << "[Brew] subscriber " << issi << " deregistered" << std::endl;
        break;

    case BREW_SUBSCRIBER_AFFILIATE:
    case BREW_SUBSCRIBER_DEAFFILIATE:
    {
        AddOrUpdateSubscriber(issi, ip);   // ensure present
        std::lock_guard<std::mutex> lock(m_SubscribersMutex);
        CBrewSubscriber *s = FindSubscriberByIp(ip);
        if ( s == NULL ) break;
        // trailing u32 GSSIs start at offset 18
        for ( size_t off = BREW_SUBSCRIBER_MIN_LEN; off + 4 <= buf.size(); off += 4 )
        {
            uint32 gssi = ReadU32LE(d + off);
            // remove any existing entry first (idempotent)
            for ( size_t i = 0; i < s->m_Groups.size(); )
                if ( s->m_Groups[i] == gssi ) s->m_Groups.erase(s->m_Groups.begin()+i);
                else i++;
            if ( type == BREW_SUBSCRIBER_AFFILIATE )
            {
                s->m_Groups.push_back(gssi);
                char mod = DmrDstIdToModule(gssi);
                std::cout << "[Brew] " << issi << " affiliated GSSI " << gssi
                          << " -> module " << (mod==' ' ? '-' : mod) << std::endl;
            }
            else
            {
                std::cout << "[Brew] " << issi << " deaffiliated GSSI " << gssi << std::endl;
            }
        }
        UpdateModuleMask();
        break;
    }
    default: break;
    }
}

// ── Call control (0xf1): byte1 = call_state, then UUID(16), then payload ──────
void CBrewProtocol::OnCallControlIn(uint8 call_state, const CBuffer &buf, const CIp &ip)
{
    if ( buf.size() < 2 + BREW_UUID_LEN ) return;
    switch ( call_state )
    {
    case BREW_CALL_GROUP_TX:   OnGroupTxIn(buf, ip);   break;
    case BREW_CALL_GROUP_IDLE: OnGroupIdleIn(buf, ip); break;
    // individual/circuit calls (SETUP/CONNECT) — later phase
    default: break;
    }
}

// ── Frame (0xf2): byte1 = frame_type, UUID(16), length_bits(u16), data[] ──────
void CBrewProtocol::OnFrameIn(uint8 frame_type, const CBuffer &buf, const CIp &ip)
{
    if ( frame_type == BREW_FRAME_TRAFFIC_CHANNEL )
        OnTrafficFrameIn(buf, ip);
    // SDS (1/2), DTMF (3), packet data (4) — later
}

void CBrewProtocol::OnServiceIn(uint8 /*t*/, const CBuffer &, const CIp &) {} // RSSI JSON — optional

// GROUP_TX payload (after [class,type]+UUID): source(u32) dest(u32=GSSI) prio access service(u16) [mnemonic]
void CBrewProtocol::OnGroupTxIn(const CBuffer &buf, const CIp &ip)
{
    const size_t base = 2 + BREW_UUID_LEN;
    if ( buf.size() < base + 8 ) return;
    const uint8 *d = buf.data();
    uint32 source = ReadU32LE(d + base);
    uint32 gssi   = ReadU32LE(d + base + 4);
    char   module = DmrDstIdToModule(gssi);

    if ( module == ' ' )
    {
        std::cout << "[Brew] GROUP_TX GSSI " << gssi << " maps to no module — ignored" << std::endl;
        return;
    }
    int iModId = g_Reflector.GetModuleIndex(module);
    if ( iModId < 0 || iModId >= NB_OF_MODULES ) return;

    // record the active talker/group for this module's outgoing cache
    {
        std::lock_guard<std::mutex> lock(m_StreamsCache[iModId].m_Mutex);
        m_StreamsCache[iModId].m_uiSrcId = source;
        m_StreamsCache[iModId].m_SrcIp = ip;
        m_StreamsCache[iModId].m_bHasSrcIp = true;
        m_StreamsCache[iModId].m_uiSrcStreamId = (uint16)IpToStreamId(ip);
        m_StreamsCache[iModId].m_uiDstTg = gssi;
        m_StreamsCache[iModId].m_uiFrameCount = 0;
    }
    // Ensure a reflector client exists for this Brew talker on the target module.
    // Build the talker from the ISSI as a DMR id. SetDmrid(.,true) reverse-
    // looks-up the callsign from the DMR id directory, so D-Star listeners
    // get a real callsign, the DMR egress gets a valid source id, and the
    // dashboard shows the callsign instead of a bare number. If the ISSI
    // isn't in the directory, fall back to a valid-format gateway callsign
    // so the DV header is still accepted by DMR/D-Star hotspots (a numeric
    // non-callsign is rejected, muting the whole stream).
    CCallsign talker;
    talker.SetDmrid(source, true);
    if ( !talker.IsValid() )
    {
        talker = m_ReflectorCallsign;    // not in DMRIds.dat: reflector callsign as gateway identity
        talker.SetDmrid(source, false);  // keep the ISSI as the DMR source id
    }

    CClients *clients = g_Reflector.GetClients();
    CClient  *client  = NULL;
    int index = -1;
    CClient  *c = NULL;
    while ( (c = clients->FindNextClient(PROTOCOL_BREW, &index)) != NULL )
    {
        if ( c->IsPeer() && (c->GetIp() == ip) ) { client = c; break; }
    }
    if ( client == NULL )
    {
        // first traffic from this Brew peer: register a client on the module
        CBrewPeerClient *nc = new CBrewPeerClient(talker, ip, module);
        clients->AddClient(nc);
        client = nc;
        std::cout << "[Brew] registered client ISSI " << source
                  << " on module " << module << std::endl;
    }
    else
    {
        client->SetReflectorModule(module);
    }

    // Open a stream if one isn't already open for this talker.
    uint32 uiStreamId = IpToStreamId(ip);
    CPacketStream *stream = GetStream((uint16)uiStreamId, &ip);
    bool lastheard = false;
    CCallsign lhRpt1 = talker;              lhRpt1.SetModule(module);
    CCallsign lhRpt2 = m_ReflectorCallsign; lhRpt2.SetModule(module);
    if ( stream == NULL )
    {
        CCallsign rpt1 = talker;             rpt1.SetModule(module);
        CCallsign rpt2 = m_ReflectorCallsign; rpt2.SetModule(module);
        CDvHeaderPacket *header =
            new CDvHeaderPacket(talker, CCallsign("CQCQCQ"), rpt1, rpt2, uiStreamId, 0);
        header->SetMySuffix("TETRA");

        if ( (stream = g_Reflector.OpenStream(header, client)) != NULL )
        {
            m_Streams.push_back(stream);
            std::cout << "[Brew] stream OPEN: ISSI " << source << " GSSI " << gssi
                      << " on module " << module << std::endl;
            lastheard = true;
        }
        else
        {
            delete header;
        }
    }
    g_Reflector.ReleaseClients();

    // update last heard (dashboard) - after releasing the clients lock,
    // same order as the DMR/D-Star protocols
    if ( lastheard )
    {
        CCallsign lhMy = talker; lhMy.SetSuffix("TETR");
        g_Reflector.GetUsers()->Hearing(lhMy, lhRpt1, lhRpt2);
        g_Reflector.ReleaseUsers();
    }
}

void CBrewProtocol::OnGroupIdleIn(const CBuffer &/*buf*/, const CIp &ip)
{
    // Close the stream opened for this Brew peer's talker.
    uint32 uiStreamId = IpToStreamId(ip);
    CPacketStream *stream = GetStream((uint16)uiStreamId, &ip);
    if ( stream != NULL )
    {
        g_Reflector.CloseStream(stream);
        // drop our handle
        for ( size_t i = 0; i < m_Streams.size(); i++ )
            if ( m_Streams[i] == stream ) { m_Streams.erase(m_Streams.begin()+i); break; }
        std::cout << "[Brew] stream CLOSE (GROUP_IDLE) from " << (const char *)ip << std::endl;
    }
}

// TRAFFIC_CHANNEL: UUID(16), length_bits(u16), ACELP data[]
void CBrewProtocol::OnTrafficFrameIn(const CBuffer &buf, const CIp &ip)
{
    const size_t base = 2 + BREW_UUID_LEN;
    if ( buf.size() < base + 2 ) return;
    const uint8 *d = buf.data();
    uint16 lengthBits = ReadU16LE(d + base);
    size_t nbytes = (lengthBits + 7) / 8;
    if ( buf.size() < base + 2 + nbytes ) return;
    // FlowStation prepends a 1-byte STE header (0x00 = normal speech) before
    // the 35 ACELP bytes (so 36 bytes / 288 bits total). Skip the header and
    // read the 35 real ACELP bytes. (FlowStation itself does data[1..] to
    // strip this on its own decode path.)
    const uint8 *acelp = d + base + 2;
    if ( nbytes >= 1 ) { acelp += 1; nbytes -= 1; }   // drop STE header byte

    // Only push if a stream is open for this talker (GROUP_TX came first).
    uint32 uiStreamId = IpToStreamId(ip);
    CPacketStream *stream = GetStream((uint16)uiStreamId, &ip);
    if ( stream == NULL ) return;

    // The Brew wire carries 2 x 137-bit ETSI ACELP frames packed MSB-first into
    // 35 bytes (274 bits + 6 pad). We carry those 35 bytes verbatim; ambed splits
    // them into the two 137-bit frames and decodes each (outerplane/tetra-codec).
    uint8 packed[ACELP_SIZE];               // 35 bytes
    ::memset(packed, 0, sizeof(packed));
    size_t copyn = nbytes < (size_t)ACELP_SIZE ? nbytes : (size_t)ACELP_SIZE;
    ::memcpy(packed, acelp, copyn);

    // Carry the packed ACELP frames in a CDvFramePacket; the transcode stage
    // (ambed) decodes ACELP->PCM then encodes AMBE/etc for the other modules.
    CDvFramePacket *frame =
        new CDvFramePacket(packed, (uint16)uiStreamId, (uint8)0, true);
    OnDvFramePacketIn(frame, &ip);
}

// Build + send a CALL_CONTROL GROUP_TX (0xf1/2) to a Brew subscriber.
// Layout: [class,type] UUID(16) source(u32) dest(u32=GSSI) prio(u8) access(u8) service(u16)
void CBrewProtocol::SendGroupTx(const CIp &ip, const uint8 *uuid, uint32 gssi, uint32 source)
{
    // TETRA ISSIs are 24-bit; an id that doesn't fit is sent as 0 (unknown)
    if ( source > 0xFFFFFF ) source = 0;
    uint8 msg[2 + BREW_UUID_LEN + 12];
    memset(msg, 0, sizeof(msg));
    msg[0] = BREW_CLASS_CALL_CONTROL;
    msg[1] = BREW_CALL_GROUP_TX;
    memcpy(msg + 2, uuid, BREW_UUID_LEN);   // this call's id
    size_t p = 2 + BREW_UUID_LEN;
    WriteU32LE(msg + p, source);     // source: talker's ISSI / DMR id (0 = unknown)
    WriteU32LE(msg + p + 4, gssi);   // destination GSSI
    msg[p + 8]  = 0;                 // priority
    msg[p + 9]  = 0;                 // access
    WriteU16LE(msg + p + 10, 0);     // speech service
    m_WsServer.SendBinary(ip, msg, sizeof(msg));
}

// Build + send a TRAFFIC_CHANNEL (0xf2/0) ACELP frame to a Brew subscriber.
// Layout: [class,type] UUID(16) length_bits(u16) data[]
void CBrewProtocol::SendTrafficFrame(const CIp &ip, const uint8 *uuid, const uint8 *acelp, uint16 lengthBits)
{
    // FlowStation expects the STE framing: a 1-byte header (0x00 = normal
    // speech) followed by the 35 ACELP bytes = 36 bytes / 288 bits. The
    // ingress strips this header; the egress must prepend it, or FlowStation
    // rejects the frame ("voice frame too short, expected 36 STE bytes") and
    // the call collapses once return audio flows. lengthBits in = 274 (the
    // ACELP payload); we send 288 on the wire (header + 35 ACELP).
    size_t acelpBytes = (lengthBits + 7) / 8;        // 35
    size_t steBytes   = 1 + acelpBytes;              // 36 (STE header + ACELP)
    uint16 steBits    = (uint16)(steBytes * 8);      // 288
    std::vector<uint8> msg(2 + BREW_UUID_LEN + 2 + steBytes, 0);
    msg[0] = BREW_CLASS_FRAME;
    msg[1] = BREW_FRAME_TRAFFIC_CHANNEL;
    memcpy(msg.data() + 2, uuid, BREW_UUID_LEN);
    size_t p = 2 + BREW_UUID_LEN;
    WriteU16LE(msg.data() + p, steBits);
    msg[p + 2] = 0x00;                               // STE header: normal speech
    if ( acelp && acelpBytes ) memcpy(msg.data() + p + 3, acelp, acelpBytes);
    m_WsServer.SendBinary(ip, msg.data(), msg.size());
}

// Build + send a GROUP_IDLE (0xf1/3) to end a talkspurt.
void CBrewProtocol::SendGroupIdle(const CIp &ip, const uint8 *uuid, uint32 /*gssi*/, uint8 cause)
{
    uint8 msg[2 + BREW_UUID_LEN + 1];
    memset(msg, 0, sizeof(msg));
    msg[0] = BREW_CLASS_CALL_CONTROL;
    msg[1] = BREW_CALL_GROUP_IDLE;
    memcpy(msg + 2, uuid, BREW_UUID_LEN);
    msg[2 + BREW_UUID_LEN] = cause;
    m_WsServer.SendBinary(ip, msg, sizeof(msg));
}

// Return the WS peers affiliated to a given GSSI (for outbound fan-out).
static void CollectAffiliated(std::vector<CBrewSubscriber> &subs, std::mutex &mx,
                              uint32 gssi, std::vector<CIp> *out)
{
    std::lock_guard<std::mutex> lock(mx);
    for ( size_t i = 0; i < subs.size(); i++ )
        for ( size_t g = 0; g < subs[i].m_Groups.size(); g++ )
            if ( subs[i].m_Groups[g] == gssi ) { out->push_back(subs[i].m_Ip); break; }
}

////////////////////////////////////////////////////////////////////////////////////////
// subscriber/affiliation table

CBrewSubscriber *CBrewProtocol::FindSubscriberByIp(const CIp &ip)
{
    for (size_t i = 0; i < m_Subscribers.size(); i++)
        if ( m_Subscribers[i].m_Ip == ip ) return &m_Subscribers[i];
    return NULL;
}

CBrewSubscriber *CBrewProtocol::FindSubscriberByIssi(uint32 issi)
{
    for (size_t i = 0; i < m_Subscribers.size(); i++)
        if ( m_Subscribers[i].m_uiIssi == issi ) return &m_Subscribers[i];
    return NULL;
}

void CBrewProtocol::AddOrUpdateSubscriber(uint32 issi, const CIp &ip)
{
    std::lock_guard<std::mutex> lock(m_SubscribersMutex);
    CBrewSubscriber *s = FindSubscriberByIp(ip);
    if ( s == NULL )
    {
        CBrewSubscriber ns;
        ns.m_uiIssi = issi;
        ns.m_Ip = ip;
        ns.m_LastHeard.Now();
        m_Subscribers.push_back(ns);
        s_iNbSubscribers = (int)m_Subscribers.size();
    }
    else
    {
        s->m_uiIssi = issi;
        s->m_LastHeard.Now();
    }
}

void CBrewProtocol::RemoveSubscriber(const CIp &ip)
{
    std::lock_guard<std::mutex> lock(m_SubscribersMutex);
    for (size_t i = 0; i < m_Subscribers.size(); i++)
    {
        if ( m_Subscribers[i].m_Ip == ip )
        {
            m_Subscribers.erase(m_Subscribers.begin() + i);
            s_iNbSubscribers = (int)m_Subscribers.size();
            UpdateModuleMask();
            return;
        }
    }
}

// Which modules have a TETRA radio affiliated, for the transcoder to know
// where TETRA audio is needed. Caller holds m_SubscribersMutex.
void CBrewProtocol::UpdateModuleMask(void)
{
    uint32_t mask = 0;
    for ( size_t i = 0; i < m_Subscribers.size(); i++ )
        for ( size_t g = 0; g < m_Subscribers[i].m_Groups.size(); g++ )
        {
            char mod = DmrDstIdToModule(m_Subscribers[i].m_Groups[g]);
            if ( (mod >= 'A') && (mod <= 'Z') ) mask |= (1U << (mod - 'A'));
        }
    s_uiModuleMask = mask;
}

bool CBrewProtocol::IsAffiliated(const CIp &ip, uint32 gssi)
{
    std::lock_guard<std::mutex> lock(m_SubscribersMutex);
    CBrewSubscriber *s = FindSubscriberByIp(ip);
    if ( s == NULL ) return false;
    for (size_t i = 0; i < s->m_Groups.size(); i++)
        if ( s->m_Groups[i] == gssi ) return true;
    return false;
}

////////////////////////////////////////////////////////////////////////////////////////
// queue / keepalive (stubs)

// Reverse path: drain the reflector's queue of packets destined for Brew and
// fan each out to the subscribers affiliated to that module's GSSI.
//   DvHeader -> GROUP_TX (talkspurt start)
//   DvFrame  -> TRAFFIC_CHANNEL (ACELP; transcoded from the source codec by the
//               transcode stage — until wired, native-ACELP frames pass through)
//   DvLastFrame -> GROUP_IDLE (talkspurt end)
void CBrewProtocol::HandleQueue(void)
{
    m_Queue.Lock();
    while ( !m_Queue.empty() )
    {
        CPacket *packet = m_Queue.front();
        m_Queue.pop();

        char   module = packet->GetModuleId();
        uint32 gssi   = ModuleToDmrDestId(module);     // module -> GSSI (4000-block)
        if ( gssi != 0 )
        {
            std::vector<CIp> targets;
            CollectAffiliated(m_Subscribers, m_SubscribersMutex, gssi, &targets);

            // Anti-echo: don't send a talker its own transcoded audio back.
            // The module's current source ISSI is tracked in the stream cache;
            // skip the subscriber whose ISSI matches it. (DMR/D-Star sources
            // feeding this module have no Brew subscriber entry, so all TETRA
            // subscribers still receive their audio normally.)
            uint32 srcIssi = 0;
            bool   bHasSrcIp = false;
            CIp    srcIp;
            uint8  uuid[BREW_UUID_LEN] = {0};
            bool   bCallWasActive = false;   // false once CheckTxIdle already ended it
            bool   bResumeCall = false;      // voice after the watchdog ended the call
            uint32 talkerId = 0;     // talker's ISSI / DMR id, sent in GROUP_TX
            if ( packet->IsDvHeader() )
            {
                talkerId = ((CDvHeaderPacket *)packet)->GetMyCallsign().GetDmrid();
            }
            int iModIdx = g_Reflector.GetModuleIndex(module);
            if ( iModIdx >= 0 && iModIdx < NB_OF_MODULES )
            {
                std::lock_guard<std::mutex> lk(m_StreamsCache[iModIdx].m_Mutex);
                // A call starts with its header. If it isn't the stream
                // OnGroupTxIn opened, the call comes from another mode: clear
                // the stale source so no TETRA radio gets skipped as if it were
                // the talker. (Match on the stream, not the talker's DMR id: an
                // ISSI whose callsign maps to a different DMR id would otherwise
                // lose its anti-echo and hear its own call back.)
                if ( packet->IsDvHeader() &&
                     ( !m_StreamsCache[iModIdx].m_bHasSrcIp ||
                       packet->GetStreamId() != m_StreamsCache[iModIdx].m_uiSrcStreamId ) )
                {
                    m_StreamsCache[iModIdx].m_uiSrcId = 0;
                    m_StreamsCache[iModIdx].m_bHasSrcIp = false;
                }
                srcIssi = m_StreamsCache[iModIdx].m_uiSrcId;
                bHasSrcIp = m_StreamsCache[iModIdx].m_bHasSrcIp;
                srcIp = m_StreamsCache[iModIdx].m_SrcIp;

                // track the outgoing call for the idle watchdog (CheckTxIdle)
                bCallWasActive = m_StreamsCache[iModIdx].m_bTxActive;
                if ( packet->IsLastPacket() )
                {
                    m_StreamsCache[iModIdx].m_bTxActive = false;
                    // call over: forget its source so the next call (which may
                    // come from another mode) is sent to every subscriber
                    m_StreamsCache[iModIdx].m_uiSrcId = 0;
                    m_StreamsCache[iModIdx].m_bHasSrcIp = false;
                }
                else if ( packet->IsDvHeader() || packet->IsDvFrame() )
                {
                    if ( packet->IsDvHeader() )
                    {
                        m_StreamsCache[iModIdx].m_uiTxTalker = talkerId;
                        NewCallUuid(m_StreamsCache[iModIdx].m_TxUuid);
                    }
                    else if ( !bCallWasActive )
                    {
                        NewCallUuid(m_StreamsCache[iModIdx].m_TxUuid);
                        // the source paused for longer than the watchdog and
                        // carried on: open the call again before its audio
                        bResumeCall = true;
                        talkerId = m_StreamsCache[iModIdx].m_uiTxTalker;
                    }
                    m_StreamsCache[iModIdx].m_bTxActive = true;
                    m_StreamsCache[iModIdx].m_uiTxGssi = gssi;
                    m_StreamsCache[iModIdx].m_TxLastPacket.Now();
                }
                memcpy(uuid, m_StreamsCache[iModIdx].m_TxUuid, BREW_UUID_LEN);
            }

            for ( size_t t = 0; t < targets.size(); t++ )
            {
                // skip the connection the call came in on (anti-echo)
                if ( IsCallSource(targets[t], srcIssi, bHasSrcIp, srcIp) ) continue;
                if ( packet->IsDvHeader() )
                {
                    SendGroupTx(targets[t], uuid, gssi, talkerId);
                }
                else if ( packet->IsLastPacket() )
                {
                    // the idle watchdog already sent GROUP_IDLE for this call
                    if ( !bCallWasActive ) continue;
                    SendGroupIdle(targets[t], uuid, gssi, 0);
                }
                else if ( packet->IsDvFrame() )
                {
                    if ( bResumeCall )
                    {
                        SendGroupTx(targets[t], uuid, gssi, talkerId);
                    }
                    // One TETRA message (2 x 137-bit ACELP, 60 ms) per 3 x 20 ms
                    // frames: send only frames that carry ACELP - natively from
                    // another Brew subscriber, or transcoded by ambed on every
                    // 3rd frame of a D-Star/DMR call.
                    CDvFramePacket *fp = (CDvFramePacket *)packet;
                    if ( fp->HasAcelpData() )
                    {
                        SendTrafficFrame(targets[t], uuid, fp->GetAcelp(), 274 /*2 x 137-bit TETRA ACELP*/);
                    }
                }
            }
        }
        delete packet;
    }
    m_Queue.Unlock();
}

// End calls to Brew subscribers whose source stopped without a last frame.
// That happens when a Brew talker sends GROUP_IDLE (its stream is closed
// without a last frame), and whenever any source just goes silent. Without
// this the TETRA radios would stay in the call.
void CBrewProtocol::CheckTxIdle(void)
{
    for ( int i = 0; i < NB_OF_MODULES; i++ )
    {
        uint32 gssi = 0;
        uint32 srcIssi = 0;
        bool   bHasSrcIp = false;
        CIp    srcIp;
        uint8  uuid[BREW_UUID_LEN];
        {
            std::lock_guard<std::mutex> lk(m_StreamsCache[i].m_Mutex);
            if ( !m_StreamsCache[i].m_bTxActive ||
                 m_StreamsCache[i].m_TxLastPacket.DurationSinceNow() < BREW_TX_IDLE_TIMEOUT_S )
            {
                continue;
            }
            m_StreamsCache[i].m_bTxActive = false;
            gssi = m_StreamsCache[i].m_uiTxGssi;
            srcIssi = m_StreamsCache[i].m_uiSrcId;
            bHasSrcIp = m_StreamsCache[i].m_bHasSrcIp;
            srcIp = m_StreamsCache[i].m_SrcIp;
            memcpy(uuid, m_StreamsCache[i].m_TxUuid, BREW_UUID_LEN);
        }
        if ( gssi == 0 ) continue;

        std::vector<CIp> targets;
        CollectAffiliated(m_Subscribers, m_SubscribersMutex, gssi, &targets);
        for ( size_t t = 0; t < targets.size(); t++ )
        {
            // same anti-echo rule as HandleQueue: the talker got no GROUP_TX
            if ( IsCallSource(targets[t], srcIssi, bHasSrcIp, srcIp) ) continue;
            SendGroupIdle(targets[t], uuid, gssi, 0);
        }
        std::cout << "[Brew] call on GSSI " << gssi << " ended without a terminator: sent GROUP_IDLE to "
                  << targets.size() << " subscriber(s)" << std::endl;
    }
}

// True if this subscriber is where the current call came from: the same
// Brew connection (a bridge talks with other people's ids, so its ISSI
// never matches the talker), or a subscriber whose ISSI is the talker's.
bool CBrewProtocol::IsCallSource(const CIp &target, uint32 srcIssi, bool hasSrcIp, const CIp &srcIp)
{
    if ( hasSrcIp && target == srcIp ) return true;
    if ( srcIssi == 0 ) return false;
    std::lock_guard<std::mutex> lock(m_SubscribersMutex);
    CBrewSubscriber *ssub = FindSubscriberByIp(target);
    return ( ssub && ssub->m_uiIssi == srcIssi );
}

// A fresh random (version 4) UUID for each call we send to Brew subscribers.
void CBrewProtocol::NewCallUuid(uint8 *uuid)
{
    static std::mt19937 rng(std::random_device{}());
    static std::mutex mx;
    std::lock_guard<std::mutex> lock(mx);
    for ( int i = 0; i < BREW_UUID_LEN; i += 4 )
    {
        uint32 r = rng();
        for ( int j = 0; j < 4 && i + j < BREW_UUID_LEN; j++ ) uuid[i + j] = (uint8)(r >> (8 * j));
    }
    uuid[6] = (uuid[6] & 0x0F) | 0x40;   // version 4
    uuid[8] = (uuid[8] & 0x3F) | 0x80;   // RFC 4122 variant
}

void CBrewProtocol::HandleKeepalives(void) {} // WS heartbeat handled in the transport

uint32 CBrewProtocol::IpToStreamId(const CIp &ip) const
{
    // XOR port into the address so peers behind one NAT on different ports
    // get distinct stream ids (same approach as P25/YSF).
    return ip.GetAddr() ^ (uint32)MAKEDWORD(ip.GetPort(), ip.GetPort());
}
