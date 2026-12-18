//
//  cbrewwsserver.h
//  xlxd — minimal WebSocket server for the Brew (TETRA/TetraPack) protocol.
//
//  Plain ws:// by default, or wss:// (TLS via OpenSSL) when a certificate and
//  key are configured. Implements just enough of RFC 6455 to serve Brew
//  clients: TCP accept, HTTP Upgrade handshake with HTTP Digest auth, and
//  binary frame read/write (text/ping/pong/close handled minimally).
//
//  SPDX: GPL-3.0-or-later. Part of xlxd.
//
#ifndef cbrewwsserver_h
#define cbrewwsserver_h

#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <ctime>
#include <openssl/ssl.h>
#include "main.h"
#include "cip.h"
#include "cbuffer.h"

////////////////////////////////////////////////////////////////////////////////////////

// One accepted Brew WebSocket connection.
class CBrewWsConn
{
public:
    CBrewWsConn() : m_Fd(-1), m_Ssl(NULL), m_bTlsReady(false), m_bUpgraded(false), m_uiServerVersion(0) {}

    int         m_Fd;               // client socket
    SSL        *m_Ssl;              // TLS session, NULL for plain ws://
    bool        m_bTlsReady;        // TLS handshake complete
    CIp         m_Ip;               // peer address
    bool        m_bUpgraded;        // HTTP->WS upgrade complete + authed
    uint8       m_uiServerVersion;  // advertised to this peer
    std::string m_RxAccum;          // partial HTTP/ws bytes not yet parsed
    std::string m_AuthUser;         // the authenticated username (ISSI)
};

// Opcode subset we care about (RFC 6455 §5.2)
enum class CBrewWsOpcode : uint8 { Continuation=0x0, Text=0x1, Binary=0x2,
                                   Close=0x8, Ping=0x9, Pong=0xA };

class CBrewWsServer
{
public:
    CBrewWsServer();
    ~CBrewWsServer();

    // lifecycle. With tls, cert and key are PEM files (the certificate file
    // may hold the full chain); they are re-read when they change on disk.
    bool Open(uint16 port, bool tls = false, const std::string &cert = "", const std::string &key = "");
    void Close(void);
    bool IsOpen(void) const { return m_ListenFd >= 0; }
    bool IsTls(void) const { return m_bTls; }

    // credentials: username(ISSI)->password used to verify Digest. For the PoC
    // this is a simple map; wire it to the gatekeeper/registry later.
    void SetCredential(const std::string &user, const std::string &pass)
        { m_Credentials[user] = pass; }
    void SetRealm(const std::string &realm) { m_Realm = realm; }
    void SetPasswordless(bool v) { m_bPasswordless = v; }
    void SetServerVersion(uint8 v) { m_uiServerVersion = v; }

    // Poll: accept new connections, run handshakes, and collect any complete
    // inbound Brew binary messages. Returns messages via `out` as (ip, buffer).
    // Non-blocking; call from the protocol's RxTask.
    struct Inbound { CIp ip; CBuffer msg; };
    void Poll(std::vector<Inbound> *out, int timeoutMs);

    // Send one Brew binary message to a connection identified by ip.
    bool SendBinary(const CIp &ip, const uint8 *data, size_t len);

    // connection enumeration / teardown
    std::vector<CIp> ConnectedPeers(void) const;
    void Disconnect(const CIp &ip);

protected:
    bool AcceptNew(void);
    void ServiceConn(CBrewWsConn &c, std::vector<Inbound> *out);
    bool DoHttpUpgrade(CBrewWsConn &c);                 // parse request, auth, reply 101
    bool VerifyDigest(const std::string &authHeader,
                      const std::string &method, std::string *userOut);
    std::string BuildDigestChallenge(void) const;       // WWW-Authenticate
    void ParseWsFrames(CBrewWsConn &c, std::vector<Inbound> *out);
    bool SendWsFrame(CBrewWsConn &c, CBrewWsOpcode op, const uint8 *data, size_t len);

    static void SetNonBlocking(int fd);
    CBrewWsConn *FindConn(const CIp &ip);

    // connection I/O, plain or TLS. ConnRead: >0 bytes read, 0 nothing yet,
    // -1 closed or failed. WriteAll sends everything or fails.
    int  ConnRead(CBrewWsConn &c, char *buf, size_t len);
    bool WriteAll(CBrewWsConn &c, const void *data, size_t len);
    bool WriteText(CBrewWsConn &c, const std::string &s) { return WriteAll(c, s.data(), s.size()); }
    void CloseConn(CBrewWsConn &c);

    // TLS context
    SSL_CTX *LoadTlsContext(void);
    void CheckTlsReload(void);

protected:
    int                         m_ListenFd;
    uint16                      m_Port;
    std::string                 m_Realm;
    std::string                 m_Nonce;          // issued digest nonce
    uint8                       m_uiServerVersion;
    std::map<std::string,std::string> m_Credentials;  // user -> password
    bool                        m_bPasswordless = true;  // challenge for ISSI, accept any password
    std::vector<CBrewWsConn>    m_Conns;
    // m_Conns is touched by the receive thread (Poll) and by senders on other
    // threads, and an SSL session must not be used by two threads at once
    mutable std::recursive_mutex m_Mutex;

    // TLS
    bool                        m_bTls = false;
    std::string                 m_CertPath;
    std::string                 m_KeyPath;
    SSL_CTX                    *m_SslCtx = NULL;
    time_t                      m_CertMtime = 0;
    time_t                      m_KeyMtime = 0;
    time_t                      m_LastTlsCheck = 0;
};

////////////////////////////////////////////////////////////////////////////////////////
#endif /* cbrewwsserver_h */
