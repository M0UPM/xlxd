#!/usr/bin/env python3
"""
apply-server-tracking.py - add xlxd server tracking to ambed

Does the same as ambed-server-tracking.patch, but finds where each change goes
by the code itself rather than by line number, so it works on trees that have
local edits or sit on a different commit.

  python3 apply-server-tracking.py ~/xlxd          (or ~/xlxd/ambed)

Safe to run twice: files that already have the change are left alone.
Originals are kept as ccontroller.cpp.orig / ccontroller.h.orig.
"""
import os
import re
import shutil
import sys

# ---------------------------------------------------------------- code to add

CPP_FUNCS = r'''////////////////////////////////////////////////////////////////////////////////////////
// xlxd server tracking

void CController::ClientSeen(const CCallsign &Callsign, const CIp &Ip)
{
    std::string cs((const char *)Callsign);
    while ( !cs.empty() && (cs.back() == ' ' || cs.back() == '\0') ) cs.pop_back();
    std::string key = cs + " at " + std::string((const char *)Ip);

    auto it = m_Clients.find(key);
    if ( it == m_Clients.end() )
    {
        // keep the list bounded: anyone can send a keepalive, so a flood of made-up
        // callsigns / addresses must not grow memory or the journal without limit
        if ( m_Clients.size() >= CLIENT_MAX )
        {
            // forget the server that has been lost the longest
            auto old = m_Clients.end();
            for ( auto c = m_Clients.begin(); c != m_Clients.end(); ++c )
            {
                if ( !c->second.Connected &&
                     ((old == m_Clients.end()) || (c->second.LastSeen.DurationSinceNow() > old->second.LastSeen.DurationSinceNow())) )
                {
                    old = c;
                }
            }
            if ( old == m_Clients.end() )
            {
                // all connected: ignore newcomers, and say so once until there is room again
                if ( !m_bClientsFull )
                {
                    std::cout << "Server list full (" << CLIENT_MAX << " connected), ignoring " << key << std::endl;
                    m_bClientsFull = true;
                }
                return;
            }
            m_Clients.erase(old);
        }
        m_bClientsFull = false;
        std::cout << "Server " << key << " connected" << std::endl;
        it = m_Clients.insert(std::make_pair(key, CClient())).first;
    }
    else if ( !it->second.Connected )
    {
        std::cout << "Server " << key << " reconnected" << std::endl;
    }
    it->second.Connected = true;
    it->second.LastSeen.Now();
}

void CController::CheckClients(void)
{
    for ( auto &c : m_Clients )
    {
        if ( c.second.Connected && (c.second.LastSeen.DurationSinceNow() > CLIENT_KEEPALIVE_TIMEOUT) )
        {
            c.second.Connected = false;
            std::cout << "Server " << c.first << " lost (no keepalive for "
                      << CLIENT_KEEPALIVE_TIMEOUT << "s)" << std::endl;
        }
    }
}

'''

CPP_CHECK = '''{i}// servers that stopped sending keepalives (checked once a second)
{i}if ( m_LastClientCheck.DurationSinceNow() >= 1.0 )
{i}{{
{i}    CheckClients();
{i}    m_LastClientCheck.Now();
{i}}}

'''

H_TOP = '''#include <map>
#include <string>
#include "ctimepoint.h"

// an xlxd server is "lost" when no keepalive arrives for this long (same as xlxd's own
// TRANSCODER_KEEPALIVE_TIMEOUT: keepalive every 5 s, lost after 30 s)
#define CLIENT_KEEPALIVE_TIMEOUT    30      // in seconds
// most servers remembered at once (oldest lost one is forgotten first)
#define CLIENT_MAX                  32

'''

H_METHODS = '''
    // xlxd server tracking (from keepalives and stream requests)
    void ClientSeen(const CCallsign &, const CIp &);
    void CheckClients(void);
'''

H_MEMBERS = '''
    // xlxd servers that have talked to us: key "CALLSIGN at IP"
    struct CClient
    {
        CTimePoint  LastSeen;
        bool        Connected;
    };
    std::map<std::string, CClient> m_Clients;
    CTimePoint      m_LastClientCheck;
    bool            m_bClientsFull;
'''

# ---------------------------------------------------------------- helpers

class Fail(Exception):
    pass


def insert_after(text, patterns, what, label):
    """Insert `what` right after the first match of the first pattern that matches.
    `what` may be a function(match) -> str."""
    for p in patterns:
        m = re.search(p, text, re.M)
        if m:
            add = what(m) if callable(what) else what
            return text[:m.end()] + add + text[m.end():]
    raise Fail(label)


def insert_before(text, patterns, what, label):
    for p in patterns:
        m = re.search(p, text, re.M)
        if m:
            add = what(m) if callable(what) else what
            return text[:m.start()] + add + text[m.start():]
    raise Fail(label)


def body_indent(m):
    # indentation of the line after "{" = indentation of the "{" line + 4
    return m.group('ind') + '    '


def patch_cpp(src):
    t = src
    # 1. stream open request -> note the server
    t = insert_after(
        t,
        [r'^(?P<ind>[ \t]*)if\s*\(\s*IsValidOpenstreamPacket\([^\n]*\n[ \t]*\{[ \t]*\n'],
        lambda m: body_indent(m) + 'ClientSeen(Callsign, Ip);\n',
        'the "if ( IsValidOpenstreamPacket(...) )" block in CController::Task')
    # 2. keepalive -> note the server
    t = insert_after(
        t,
        [r'^(?P<ind>[ \t]*)(?:else\s+)?if\s*\(\s*IsValidKeepAlivePacket\([^\n]*\n[ \t]*\{[ \t]*\n'],
        lambda m: (body_indent(m) + '// note the server (logs "connected" the first time / after it was lost)\n'
                   + body_indent(m) + 'ClientSeen(Callsign, Ip);\n'),
        'the "else if ( IsValidKeepAlivePacket(...) )" block in CController::Task')
    # 3. once-a-second check, just before the stream timeout loop
    t = insert_before(
        t,
        [r'^(?P<ind>[ \t]*)// *HandleTimout',
         r'^(?P<ind>[ \t]*)// *Handle *Time ?out',
         r'^(?P<ind>[ \t]*)bool\s+timeout\s*;'],
        lambda m: CPP_CHECK.format(i=m.group('ind')),
        'the "// HandleTimout/keepalive" (bool timeout;) loop at the end of CController::Task')
    # 4. initialise the "list full" flag in the constructor
    t = insert_after(
        t,
        [r'^CController::CController\(\s*\)\s*\n\{[ \t]*\n'],
        '    m_bClientsFull = false;\n',
        'the CController::CController() constructor')
    # 5. the two new functions, before the streams-management section
    t = insert_before(
        t,
        [r'^/{20,}[ \t]*\n// *streams management',
         r'^[^\n]*CController::OpenStream\s*\('],
        CPP_FUNCS,
        'the "// streams management" section (or CController::OpenStream)')
    return t


def patch_h(src):
    t = src
    t = insert_after(
        t,
        [r'^#define\s+ccontroller_h[^\n]*\n'],
        '\n' + H_TOP,
        '"#define ccontroller_h"')
    t = insert_after(
        t,
        [r'^[ \t]*bool\s+IsValidCodecOut\s*\([^\n]*\n',
         r'^[ \t]*bool\s+IsValidKeepAlivePacket\s*\([^\n]*\n'],
        H_METHODS,
        'the "bool IsValidCodecOut(uint8);" declaration')
    t = insert_after(
        t,
        [r'^[ \t]*std::vector<\s*CStream\s*\*\s*>\s*m_Streams\s*;[^\n]*\n',
         r'^[ \t]*std::mutex\s+m_Mutex\s*;[^\n]*\n'],
        H_MEMBERS,
        'the "std::vector<CStream *> m_Streams;" member')
    return t


def main():
    if len(sys.argv) != 2:
        print(__doc__.strip())
        return 2
    d = os.path.expanduser(sys.argv[1])
    if os.path.isfile(os.path.join(d, 'ambed', 'ccontroller.cpp')):
        d = os.path.join(d, 'ambed')
    cpp = os.path.join(d, 'ccontroller.cpp')
    h = os.path.join(d, 'ccontroller.h')
    for f in (cpp, h):
        if not os.path.isfile(f):
            print('not found: %s  (give the xlxd folder or its ambed folder)' % f)
            return 1

    jobs = [(h, patch_h, 'm_Clients'), (cpp, patch_cpp, 'CController::ClientSeen')]
    new = {}
    for path, fn, marker in jobs:
        src = open(path, encoding='utf-8').read()
        if marker in src:
            print('already done : %s' % path)
            continue
        try:
            new[path] = fn(src)
        except Fail as e:
            print('STOPPED - nothing was changed.')
            print('In %s I could not find %s.' % (path, e))
            print('Send me the output of:  grep -n "IsValid\\|Timout\\|timeout\\|m_Streams\\|streams management\\|define ccontroller" %s' % path)
            return 1

    for path, text in new.items():
        if not os.path.exists(path + '.orig'):
            shutil.copy2(path, path + '.orig')
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)
        print('patched      : %s  (original kept as %s.orig)' % (path, os.path.basename(path)))
    print('Done. Now rebuild ambed.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
