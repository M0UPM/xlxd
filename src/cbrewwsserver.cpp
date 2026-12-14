//
//  cbrewwsserver.cpp — minimal WebSocket server for Brew. SPDX: GPL-3.0-or-later
//  Part of xlxd.
//
#include "cbrewwsserver.h"
#include "cbrewdefines.h"
#include "csha1.h"
#include "cmd5.h"
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <ctime>
#include <sstream>

#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

////////////////////////////////////////////////////////////////////////////////////////

CBrewWsServer::CBrewWsServer()
    : m_ListenFd(-1), m_Port(0), m_Realm("brew"), m_uiServerVersion(BREW_SERVER_VERSION)
{
}

CBrewWsServer::~CBrewWsServer() { Close(); }

void CBrewWsServer::SetNonBlocking(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

bool CBrewWsServer::Open(uint16 port)
{
    m_Port = port;
    m_ListenFd = socket(AF_INET, SOCK_STREAM, 0);
    if (m_ListenFd < 0) return false;

    int yes = 1;
    setsockopt(m_ListenFd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(m_ListenFd, (struct sockaddr *)&addr, sizeof(addr)) < 0) { Close(); return false; }
    if (listen(m_ListenFd, 8) < 0) { Close(); return false; }
    SetNonBlocking(m_ListenFd);

    // seed a nonce (good enough for PoC; rotate per-connection later)
    char nb[32]; snprintf(nb, sizeof(nb), "%08lx%08x", (long)time(NULL), rand());
    m_Nonce = CMd5::HexDigest(nb);
    return true;
}

void CBrewWsServer::Close(void)
{
    for (auto &c : m_Conns) if (c.m_Fd >= 0) close(c.m_Fd);
    m_Conns.clear();
    if (m_ListenFd >= 0) { close(m_ListenFd); m_ListenFd = -1; }
}

////////////////////////////////////////////////////////////////////////////////////////
// accept + poll

bool CBrewWsServer::AcceptNew(void)
{
    struct sockaddr_in cli; socklen_t len = sizeof(cli);
    int fd = accept(m_ListenFd, (struct sockaddr *)&cli, &len);
    if (fd < 0) return false;
    SetNonBlocking(fd);

    CBrewWsConn c;
    c.m_Fd = fd;
    c.m_Ip = CIp(&cli);
    c.m_uiServerVersion = m_uiServerVersion;
    m_Conns.push_back(c);
    return true;
}

void CBrewWsServer::Poll(std::vector<Inbound> *out, int timeoutMs)
{
    if (m_ListenFd < 0) return;

    std::vector<struct pollfd> pfds;
    pfds.push_back({ m_ListenFd, POLLIN, 0 });
    for (auto &c : m_Conns) pfds.push_back({ c.m_Fd, POLLIN, 0 });

    int n = poll(pfds.data(), pfds.size(), timeoutMs);
    if (n <= 0) return;

    if (pfds[0].revents & POLLIN) while (AcceptNew()) {}

    for (size_t i = 0; i < m_Conns.size(); )
    {
        // find this conn's pollfd (listen fd is index 0)
        bool readable = false;
        for (size_t p = 1; p < pfds.size(); p++)
            if (pfds[p].fd == m_Conns[i].m_Fd) { readable = (pfds[p].revents & (POLLIN|POLLHUP|POLLERR)) != 0; break; }

        if (readable)
        {
            size_t before = m_Conns.size();
            ServiceConn(m_Conns[i], out);
            if (m_Conns.size() < before) continue;    // conn removed; don't ++
            if (m_Conns[i].m_Fd < 0)                  // marked dead
            {
                m_Conns.erase(m_Conns.begin() + i);
                continue;
            }
        }
        i++;
    }
}

void CBrewWsServer::ServiceConn(CBrewWsConn &c, std::vector<Inbound> *out)
{
    char buf[4096];
    ssize_t r = recv(c.m_Fd, buf, sizeof(buf), 0);
    if (r == 0) { close(c.m_Fd); c.m_Fd = -1; return; }          // peer closed
    if (r < 0) { if (errno==EAGAIN||errno==EWOULDBLOCK) return; close(c.m_Fd); c.m_Fd=-1; return; }
    c.m_RxAccum.append(buf, r);

    if (!c.m_bUpgraded)
    {
        // need full HTTP request (blank line terminator)
        if (c.m_RxAccum.find("\r\n\r\n") == std::string::npos) return;
        if (!DoHttpUpgrade(c)) { close(c.m_Fd); c.m_Fd = -1; return; }
        return;
    }
    ParseWsFrames(c, out);
}

////////////////////////////////////////////////////////////////////////////////////////
// HTTP upgrade + Digest auth

static std::string HeaderValue(const std::string &req, const std::string &name)
{
    // case-insensitive header lookup
    std::string lower = req, ln = name;
    for (auto &ch : lower) ch = (char)tolower(ch);
    for (auto &ch : ln)    ch = (char)tolower(ch);
    size_t p = lower.find("\n" + ln + ":");
    if (p == std::string::npos) return "";
    p = req.find(':', p) + 1;
    size_t e = req.find("\r\n", p);
    std::string v = req.substr(p, e - p);
    while (!v.empty() && (v.front()==' '||v.front()=='\t')) v.erase(v.begin());
    while (!v.empty() && (v.back()==' '||v.back()=='\r')) v.pop_back();
    return v;
}

std::string CBrewWsServer::BuildDigestChallenge(void) const
{
    std::ostringstream os;
    os << "Digest realm=\"" << m_Realm << "\", qop=\"auth\", nonce=\"" << m_Nonce << "\"";
    return os.str();
}

static std::string DigestField(const std::string &h, const std::string &key)
{
    size_t p = h.find(key + "=");
    if (p == std::string::npos) return "";
    p += key.size() + 1;
    if (p < h.size() && h[p]=='"') { size_t e=h.find('"',p+1); return h.substr(p+1, e-(p+1)); }
    size_t e = h.find_first_of(", ", p);
    return h.substr(p, e==std::string::npos ? std::string::npos : e-p);
}

bool CBrewWsServer::VerifyDigest(const std::string &authHeader,
                                 const std::string &method, std::string *userOut)
{
    std::string user  = DigestField(authHeader, "username");
    std::string realm = DigestField(authHeader, "realm");
    std::string nonce = DigestField(authHeader, "nonce");
    std::string uri   = DigestField(authHeader, "uri");
    std::string resp  = DigestField(authHeader, "response");
    std::string qop   = DigestField(authHeader, "qop");
    std::string nc    = DigestField(authHeader, "nc");
    std::string cnon  = DigestField(authHeader, "cnonce");

    // Passwordless reflector mode: accept any ISSI that presents a well-formed
    // Digest header; identity (username) is trusted, the password is not checked.
    if (m_bPasswordless) {
        if (user.empty()) return false;
        if (userOut) *userOut = user;
        return true;
    }

    auto it = m_Credentials.find(user);
    if (it == m_Credentials.end()) return false;
    const std::string &pass = it->second;

    std::string ha1 = CMd5::HexDigest(user + ":" + realm + ":" + pass);
    std::string ha2 = CMd5::HexDigest(method + ":" + uri);
    std::string expect;
    if (!qop.empty())
        expect = CMd5::HexDigest(ha1 + ":" + nonce + ":" + nc + ":" + cnon + ":" + qop + ":" + ha2);
    else
        expect = CMd5::HexDigest(ha1 + ":" + nonce + ":" + ha2);

    if (expect == resp) { if (userOut) *userOut = user; return true; }
    return false;
}

bool CBrewWsServer::DoHttpUpgrade(CBrewWsConn &c)
{
    const std::string &req = c.m_RxAccum;

    std::string key   = HeaderValue(req, "Sec-WebSocket-Protocol");   // 'brew'
    std::string wskey = HeaderValue(req, "Sec-WebSocket-Key");

    // Auth applies to the HTTP discovery requests (no WebSocket key). The real
    // WebSocket upgrade (step 3) carries a Sec-WebSocket-Key and is trusted:
    // the client already authenticated during discovery (GET -> 401 -> auth GET
    // -> 200 + endpoint), and its upgrade request carries no Authorization.
    if (wskey.empty() && (m_bPasswordless || !m_Credentials.empty()))
    {
        std::string auth = HeaderValue(req, "Authorization");
        std::string user;
        if (auth.empty() || !VerifyDigest(auth, "GET", &user))
        {
            std::ostringstream os;
            os << "HTTP/1.1 401 Unauthorized\r\n"
               << "WWW-Authenticate: " << BuildDigestChallenge() << "\r\n"
               << "Content-Length: 0\r\n\r\n";
            std::string s = os.str();
            send(c.m_Fd, s.data(), s.size(), 0);
            c.m_RxAccum.clear();
            return true;    // keep connection; client will retry with creds
        }
        c.m_AuthUser = user;
    }

    // WebSocket upgrade
    if (wskey.empty())
    {
        // No WebSocket key: this is the FlowStation's authenticated discovery
        // request (step 2 of its 3-step handshake). Reply 200 OK with the
        // WebSocket endpoint path in the body; the client then opens a fresh
        // WebSocket connection to that path. Only reached once auth has passed.
        static const std::string endpoint = BREW_ENDPOINT_PATH;   // "/brew/"
        std::ostringstream os2;
        os2 << "HTTP/1.1 200 OK\r\n"
            << "Content-Type: text/plain\r\n"
            << "Content-Length: " << endpoint.size() << "\r\n"
            << "\r\n"
            << endpoint;
        std::string s2 = os2.str();
        send(c.m_Fd, s2.data(), s2.size(), 0);
        c.m_RxAccum.clear();
        return true;    // keep connection; client opens a new one to upgrade
    }

    std::string accSrc = wskey + WS_GUID;
    uint8 sha[20]; CSha1::Hash((const uint8*)accSrc.data(), accSrc.size(), sha);
    std::string accept = CSha1::Base64(sha, 20);

    std::ostringstream os;
    os << "HTTP/1.1 101 Switching Protocols\r\n"
       << "Upgrade: websocket\r\n"
       << "Connection: Upgrade\r\n"
       << "Sec-WebSocket-Accept: " << accept << "\r\n";
    if (!key.empty()) os << "Sec-WebSocket-Protocol: " << BREW_SUBPROTOCOL << "\r\n";
    // advertise our Brew version (client also infers from message length)
    os << "X-Brew-Version: " << (int)c.m_uiServerVersion << "\r\n\r\n";
    std::string s = os.str();
    send(c.m_Fd, s.data(), s.size(), 0);

    c.m_bUpgraded = true;
    c.m_RxAccum.clear();
    return true;
}

////////////////////////////////////////////////////////////////////////////////////////
// RFC 6455 framing

void CBrewWsServer::ParseWsFrames(CBrewWsConn &c, std::vector<Inbound> *out)
{
    std::string &b = c.m_RxAccum;
    for (;;)
    {
        if (b.size() < 2) return;
        const uint8 *p = (const uint8*)b.data();
        bool fin = p[0] & 0x80;
        uint8 opcode = p[0] & 0x0f;
        bool masked = p[1] & 0x80;
        uint64_t plen = p[1] & 0x7f;
        size_t hdr = 2;

        if (plen == 126) { if (b.size() < 4) return; plen = (p[2]<<8)|p[3]; hdr = 4; }
        else if (plen == 127) { if (b.size() < 10) return; plen=0; for (int i=0;i<8;i++) plen=(plen<<8)|p[2+i]; hdr=10; }

        uint8 mask[4] = {0,0,0,0};
        if (masked) { if (b.size() < hdr+4) return; memcpy(mask, p+hdr, 4); hdr += 4; }
        if (b.size() < hdr + plen) return;    // wait for full frame

        // unmask payload
        std::vector<uint8> payload(plen);
        for (uint64_t i=0;i<plen;i++) payload[i] = p[hdr+i] ^ (masked ? mask[i&3] : 0);

        (void)fin;  // PoC: assume unfragmented Brew messages
        switch ((CBrewWsOpcode)opcode)
        {
        case CBrewWsOpcode::Binary:
            if (out) { Inbound in; in.ip = c.m_Ip; in.msg.Set(payload.data(), (int)plen); out->push_back(in); }
            break;
        case CBrewWsOpcode::Ping:
            SendWsFrame(c, CBrewWsOpcode::Pong, payload.data(), plen);
            break;
        case CBrewWsOpcode::Close:
            SendWsFrame(c, CBrewWsOpcode::Close, NULL, 0);
            close(c.m_Fd); c.m_Fd = -1;
            return;
        default: break;    // Text/Pong/Continuation ignored for PoC
        }
        b.erase(0, hdr + plen);
    }
}

bool CBrewWsServer::SendWsFrame(CBrewWsConn &c, CBrewWsOpcode op, const uint8 *data, size_t len)
{
    if (c.m_Fd < 0) return false;
    std::vector<uint8> f;
    f.push_back(0x80 | (uint8)op);           // FIN + opcode
    if (len < 126) f.push_back((uint8)len);  // server->client: no mask
    else if (len <= 0xffff) { f.push_back(126); f.push_back((len>>8)&0xff); f.push_back(len&0xff); }
    else { f.push_back(127); for (int i=7;i>=0;i--) f.push_back((len>>(8*i))&0xff); }
    if (data && len) f.insert(f.end(), data, data+len);
    ssize_t w = send(c.m_Fd, f.data(), f.size(), 0);
    return w == (ssize_t)f.size();
}

////////////////////////////////////////////////////////////////////////////////////////
// public send / enumerate

CBrewWsConn *CBrewWsServer::FindConn(const CIp &ip)
{
    for (auto &c : m_Conns) if (c.m_Fd >= 0 && c.m_Ip == ip) return &c;
    return NULL;
}

bool CBrewWsServer::SendBinary(const CIp &ip, const uint8 *data, size_t len)
{
    CBrewWsConn *c = FindConn(ip);
    if (!c || !c->m_bUpgraded) return false;
    return SendWsFrame(*c, CBrewWsOpcode::Binary, data, len);
}

std::vector<CIp> CBrewWsServer::ConnectedPeers(void) const
{
    std::vector<CIp> v;
    for (auto &c : m_Conns) if (c.m_Fd >= 0 && c.m_bUpgraded) v.push_back(c.m_Ip);
    return v;
}

void CBrewWsServer::Disconnect(const CIp &ip)
{
    for (auto &c : m_Conns) if (c.m_Ip == ip && c.m_Fd >= 0) { close(c.m_Fd); c.m_Fd = -1; }
}
