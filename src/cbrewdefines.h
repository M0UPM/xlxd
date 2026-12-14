//
//  cbrewdefines.h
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

#ifndef cbrewdefines_h
#define cbrewdefines_h

// Brew protocol wire constants, reverse-engineered from the FlowStation client
// (razvanzeces/flowstation net_brew). See BREW_SERVER_SPEC.md. All multi-byte
// fields are little-endian. Each WebSocket binary message is one Brew message
// with a 2-byte [class, type] prefix.

// ─── Transport ──────────────────────────────────────────────────────────────
#define BREW_DEFAULT_PORT           8443             // wss; [ini] overridable
#define BREW_ENDPOINT_PATH          "/brew/"
#define BREW_SUBPROTOCOL            "brew"
#define BREW_HEARTBEAT_INTERVAL_S   10
#define BREW_HEARTBEAT_TIMEOUT_S    30
#define BREW_TX_IDLE_TIMEOUT_S      3.0              // backstop: silence before a call to Brew subscribers is ended with GROUP_IDLE

// ─── Message classes (prefix byte 0) ────────────────────────────────────────
#define BREW_CLASS_SUBSCRIBER       0xf0
#define BREW_CLASS_CALL_CONTROL     0xf1
#define BREW_CLASS_FRAME            0xf2
#define BREW_CLASS_ERROR            0xf3
#define BREW_CLASS_SERVICE          0xf4

// ─── Subscriber control types (0xf0, byte 1) ────────────────────────────────
#define BREW_SUBSCRIBER_DEREGISTER  0
#define BREW_SUBSCRIBER_REGISTER    1
#define BREW_SUBSCRIBER_REREGISTER  2
#define BREW_SUBSCRIBER_AFFILIATE   8   // body carries GSSIs -> group join
#define BREW_SUBSCRIBER_DEAFFILIATE 9

// ─── Call control types (0xf1, byte 1 = call_state) ─────────────────────────
#define BREW_CALL_GROUP_TX          2   // group PTT start (+ GroupTransmission)
#define BREW_CALL_GROUP_IDLE        3   // group PTT end   (+ cause u8)
#define BREW_CALL_SETUP_REQUEST     4   // individual/circuit call (+ CircularCall)
#define BREW_CALL_SETUP_ACCEPT      5
#define BREW_CALL_SETUP_REJECT      6   // (+ cause u8)
#define BREW_CALL_ALERT             7
#define BREW_CALL_CONNECT_REQUEST   8   // (+ CircularCall)
#define BREW_CALL_CONNECT_CONFIRM   9   // (+ CircularGrant{grant,permission})
#define BREW_CALL_RELEASE           10  // (+ cause u8)
#define BREW_CALL_SHORT_TRANSFER    11  // SDS header (+ {source,dest})
#define BREW_CALL_SIMPLEX_GRANTED   12  // (+ CircularGrant)
#define BREW_CALL_SIMPLEX_IDLE      13  // (+ CircularGrant)

// ─── Frame types (0xf2, byte 1) ─────────────────────────────────────────────
#define BREW_FRAME_TRAFFIC_CHANNEL  0   // ACELP voice (TETRA EN 300 395-2)
#define BREW_FRAME_SDS_TRANSFER     1
#define BREW_FRAME_SDS_REPORT       2
#define BREW_FRAME_DTMF_DATA        3
#define BREW_FRAME_PACKET_DATA      4

// ─── Error types (0xf3, byte 1) ─────────────────────────────────────────────
#define BREW_ERROR_MALFORMED        0
#define BREW_ERROR_RESTRICTED       1

// ─── Wire field sizes ───────────────────────────────────────────────────────
#define BREW_UUID_LEN               16      // call session identifier
#define BREW_CIRCULAR_NUMBER_LEN    32      // ASCII NUL-padded dialled number
#define BREW_MNEMONIC_LEN           34      // SS-TPI name (v1 only)
#define BREW_SUBSCRIBER_MIN_LEN     18      // prefix(2)+number(4)+time(8)+frac(4)

// ─── Protocol versioning ────────────────────────────────────────────────────
#define BREW_VERSION_V0             0       // legacy
#define BREW_VERSION_V1             1       // adds SS-TPI mnemonic on GROUP_TX/SETUP
#define BREW_SERVER_VERSION         BREW_VERSION_V1  // version this server advertises

// ─── TG (GSSI) <-> module mapping: the DMR 4000-block convention ────────────
// GSSI 4001 -> module A, 4002 -> B, ... 4026 -> Z. 4000 reserved (unlink).
// This matches how DMR gateways already address XLX modules, so GSSI 400x and
// DMR TG400x land in the same room. See BREW_TG_MODULE_MAPPING.md.
#define BREW_TG_BLOCK_BASE          4000            // 4000 reserved; 4001+ = modules
#define BREW_TG_FIRST_MODULE_TG     (BREW_TG_BLOCK_BASE + 1)   // 4001 -> A

#endif /* cbrewdefines_h */
