//
//  cxlxclient.cpp
//  xlxd
//
//  Created by Jean-Luc Deltombe (LX3JL) on 28/01/2016.
//  Copyright © 2015 Jean-Luc Deltombe (LX3JL). All rights reserved.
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
//    along with Foobar.  If not, see <http://www.gnu.org/licenses/>.
// ----------------------------------------------------------------------------

#include <string.h>
#include "main.h"
#include "cxlxclient.h"


////////////////////////////////////////////////////////////////////////////////////////
// constructors

CXlxClient::CXlxClient()
{
    m_ProtRev = XLX_PROTOCOL_REVISION_0;
}

CXlxClient::CXlxClient(const CCallsign &callsign, const CIp &ip, char reflectorModule, int protRev)
: CClient(callsign, ip, reflectorModule)
{
    m_ProtRev = protRev;
}

CXlxClient::CXlxClient(const CXlxClient &client)
: CClient(client)
{
    m_ProtRev = client.m_ProtRev;
}

////////////////////////////////////////////////////////////////////////////////////////
// identity

int CXlxClient::GetCodec(void) const
{
    int codec;

    switch ( GetProtocolRevision() )
    {
        case XLX_PROTOCOL_REVISION_0:
        case XLX_PROTOCOL_REVISION_1:
        default:
            codec = CODEC_AMBEPLUS;
            break;
        case XLX_PROTOCOL_REVISION_2:
        case XLX_PROTOCOL_REVISION_3:
        case XLX_PROTOCOL_REVISION_4:
            codec = CODEC_NONE;
            break;
    }
    return codec;
}

// XLX interlink wire frames carry multiple codecs at once:
//   rev 0/1: AMBE+ only
//   rev 2  : AMBE+ + AMBE+2 (D-Star + DMR)
//   rev 3  : AMBE+ + AMBE+2 + Codec2 (D-Star + DMR + M17)
//   rev 4  : rev 3 + IMBE + ACELP (+ P25 + TETRA)
// Before rev 4 no XLX rev carried IMBE or ACELP, so P25/TETRA audio on
// cross-XLX flows had to be transcoded locally on the receiving side via
// AMBEd. Rev 4 peers send every mode, transcoded at the origin. The
// available-codecs bitmask is read by CReflector::OpenStream to
// compute what's missing vs what's needed on the target module and
// decide whether to engage the local transcoder.
uint32 CXlxClient::GetAvailableCodecs(void) const
{
    switch ( GetProtocolRevision() )
    {
        case XLX_PROTOCOL_REVISION_0:
        case XLX_PROTOCOL_REVISION_1:
        default:
            return (1U << CODEC_AMBEPLUS);
        case XLX_PROTOCOL_REVISION_2:
            return (1U << CODEC_AMBEPLUS) | (1U << CODEC_AMBE2PLUS);
        case XLX_PROTOCOL_REVISION_3:
            return (1U << CODEC_AMBEPLUS) | (1U << CODEC_AMBE2PLUS) | (1U << CODEC_CODEC2);
        case XLX_PROTOCOL_REVISION_4:
            return (1U << CODEC_AMBEPLUS) | (1U << CODEC_AMBE2PLUS) | (1U << CODEC_CODEC2) |
                   (1U << CODEC_IMBE) | (1U << CODEC_ACELP);
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// status

bool CXlxClient::IsAlive(void) const
{
    return (m_LastKeepaliveTime.DurationSinceNow() < XLX_KEEPALIVE_TIMEOUT);
}

