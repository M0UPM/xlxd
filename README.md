# XLX Multiprotocol Reflector Server

## Copyright

(c) 2016 Jean-Luc Deltombe LX3JL and Luc Engelmann LX1IQ

The XLX Multiprotocol Gateway Reflector Server is part of the software system
for the D-Star Network.
The sources are published under GPL Licenses.

---

## Supported Protocols (XLX v2.7.x with M17 Extension, YSF Peer, NXDN Peer, P25 Peer, REF Peer, XRF Peer and DCS Peer)

- **D-Star**: Icom-G3Terminal, DExtra, DPlus and DCS
- **DMR**: DMRPlus (dongle) and DMRMmdvm
- **C4FM**: YSF, YSF Client, Wires-X and IMRS
- **NXDN**: NXDN Reflector Peering (peer-only, same AMBE2+ codec as DMR - no transcoding needed)
- **P25**: P25 Reflector Peering (peer-only, IMBE codec - requires AMBEd software transcoding)
- **REF**: REF/DPlus Reflector Peering (peer-only, same AMBE+ codec as D-Star - no transcoding needed)
- **XRF**: XRF/DExtra Reflector Peering (peer-only, same AMBE+ codec as D-Star - no transcoding needed)
- **DCS**: DCS Reflector Peering (peer-only, same AMBE+ codec as D-Star - no transcoding needed)
- **M17**: Full M17 protocol support with Codec2 software transcoding
- **TETRA**: Brew server for FlowStation/BlueStation TETRA base stations (ACELP software transcoding in AMBEd)
- **XLX Interlink**: Protocol for linking reflectors (revision 4: every mode, including M17, P25 and TETRA)

---

## XLX Interlink Protocol

XLX reflectors can peer with each other to share voice traffic. The interlink protocol has evolved to support multiple codecs:

### Protocol Revisions

| Revision | XLX Version | Packet Size | Codecs Included |
|----------|-------------|-------------|-----------------|
| 0/1 | < 2.2.0 | 27 bytes | D-Star AMBE only |
| 2 | 2.2.0+ | 45 bytes | D-Star AMBE + DMR AMBE+ |
| 3 | 2.6.0+ | 53 bytes | D-Star AMBE + DMR AMBE+ + M17 Codec2 |
| **4** | **2.8.0+** | **100 bytes** | **Rev 3 + P25 IMBE + TETRA ACELP** |

The 2.8.0 threshold for revision 4 is provisional, until it is agreed for
release.

### How Protocol Negotiation Works

When two XLX reflectors connect, they exchange version numbers. The sending reflector checks the receiver's version and sends the appropriate packet size:

- **Receiver < 2.2.0**: Receives 27-byte packets (D-Star only)
- **Receiver 2.2.0 - 2.5.x**: Receives 45-byte packets (D-Star + DMR)
- **Receiver 2.6.0 - 2.7.x**: Receives 53-byte packets (D-Star + DMR + M17)
- **Receiver 2.8.0+**: Receives 100-byte packets (every mode: D-Star + DMR + M17 + P25 + TETRA)

Each revision's packet starts with the previous one's, so an older peer simply
gets the first part of the packet.

### Revision 4: Every Mode, Transcoded at the Origin

XLX transcodes where a call starts and sends every mode to its peers, so a peer
doesn't need a transcoder of its own to serve its users. Revision 4 adds the two
modes that were missing, P25 (IMBE) and TETRA (ACELP):

- The reflector where a call starts adds IMBE and ACELP to every frame it sends
  to a revision 4 peer. ACELP is produced for a call whenever a revision 4 peer
  is linked to that module, even if no TETRA radio is connected locally.
- P25 and TETRA users on the peer then hear the call with no transcoding there,
  and same-mode calls (P25 to P25, TETRA to TETRA) pass straight through without
  an extra vocoder hop.
- A TETRA ACELP message is 60 ms, so ACELP is carried on one frame in three. A
  flags byte says which of IMBE and ACELP each frame carries.
- Calls arriving from an older peer (revision 3 or below) are transcoded
  locally, as before, when a P25 client or a TETRA radio on the module needs a
  mode the peer didn't send.

### Benefits of Protocol Revision 3

When two XLX reflectors running v2.6.0+ are peered:

1. **No M17 Transcoding Required**: M17 Codec2 audio passes directly between reflectors
2. **Reduced CPU Load**: Eliminates encode/decode cycles for M17 traffic
3. **Lower Latency**: Direct codec passthrough instead of transcoding chain
4. **Full Backward Compatibility**: Older reflectors still work (receive appropriate subset)

### Packet Structure

```
Revision 3 DV Frame Packet (53 bytes):
┌───────────────────────────────────────────────────────────────────────────┐
│ DSVT Header (12) │ StreamID (2)  │ PacketID (1) │ AMBE (9)   │ DVData (3) │
├───────────────────────────────────────────────────────────────────────────┤
│ DMR_PktID (1)    │ DMR_SubID (1) │ AMBE+ (9)    │ DVSync (7) │ Codec2 (8) │
└───────────────────────────────────────────────────────────────────────────┘
         └── Rev 0/1: 27 bytes ──┘                          │
         └────────── Rev 2: 45 bytes ───────────────────────┘
         └────────────── Rev 3: 53 bytes ───────────────────────────────┘

Revision 4 DV Frame Packet (100 bytes) = Revision 3 (53) +
┌──────────────────────────────────────────────────────────┐
│ Flags (1)        │ IMBE (11)     │ ACELP (35)            │
└──────────────────────────────────────────────────────────┘
  Flags: bit 0 = IMBE present, bit 1 = ACELP present
```

### Example: Two v2.6.0+ Reflectors Linked

```
XLX001 (v2.6.0)                              XLX002 (v2.6.0)
      │                                            │
      │◀── Protocol Rev 3 (53-byte packets) ──────▶│
      │                                            │
  ┌───────┐                                    ┌───────┐
  │  M17  │ ◀─── Codec2 passthrough ──────────▶│  M17  │
  │ Client│     (no transcoding needed)        │ Client│
  └───────┘                                    └───────┘
```

---

## Important: Command Line Change in XLX v2.7.0

**XLX v2.7.0 reads its settings from `xlxd.ini`, and takes the path to that file as its only argument:**

```bash
xlxd /xlxd/xlxd.ini
```

The old form, `xlxd <callsign> <listen-ip> <ambed-ip>`, no longer starts the reflector. When upgrading:

1. Copy `config/xlxd.ini` to `/xlxd/xlxd.ini` (`make install` does this if there isn't one already).
2. Move your callsign, listen IP and transcoder IP from your start-up script into `[Reflector]` in `xlxd.ini`.
3. If you changed anything else in `main.h` that is now in `xlxd.ini` (ports, YSF autolink, gains, file paths), set it in `xlxd.ini` instead.
4. Change your start-up script or unit to run `xlxd /xlxd/xlxd.ini`. `scripts/xlxd.service` is a ready-made systemd unit.

xlxd checks `xlxd.ini` every 3 minutes and reloads it when it changes. Most settings apply without a restart; the file says which ones need one. xlxd now writes its own pid file, `/var/log/xlxd.pid` by default (`PID_PATH`).

---

## Important: AMBEd Update Required for XLX v2.6.0+

**If you are upgrading to XLX v2.6.0 or later, you MUST also update your AMBEd (AMBE transcoder daemon).** This repository contains XLX v2.7.0 and AMBEd v1.5.0, and they should always be built and updated together.

### Version Compatibility

| XLX Version | AMBEd Version | Transcoding Support |
|-------------|---------------|---------------------|
| v2.7.0 (this repository) | v1.5.0 (this repository) | Full support (D-Star/DMR/YSF/NXDN ↔ M17 ↔ P25 ↔ TETRA) |
| v2.6.0+ | v1.4.0+ | Full support except TETRA (D-Star/DMR/YSF ↔ M17 ↔ P25) |
| v2.6.0+ | v1.3.x | D-Star ↔ DMR only (no M17/P25) |
| v2.5.x | v1.3.x | D-Star ↔ DMR only |

**AMBEd v1.5.0** adds:
- `ambed.ini` config file, reloaded every 3 minutes, so levels can be tuned without a rebuild or restart. Run it as `ambed /ambed/ambed.ini`; a listen IP as the only argument (`ambed 0.0.0.0`) still works too
- One audio chain for every path: decode → `<MODE>_TO_PCM` → bandpass filter → AGC → `PCM_TO_<MODE>` → encode
- A speaker-levelling AGC, rebuilt for each stream
- In this repository, a TETRA ACELP software vocoder (encode and decode) for the Brew server, fetched at build time (see [Building AMBEd with TETRA Support](#building-ambed-with-tetra-support))

See the [AMBEd README](ambed/README.md) and the [Audio Tuning Guide](AUDIO-TUNING.md) for the settings.

**AMBEd v1.4.0** added:
- Codec2 software vocoder for M17 transcoding (encode and decode)
- IMBE software vocoder for P25 transcoding (encode and decode)
- Multi-codec response protocol supporting up to 3 output codecs per stream
- Dynamic max concurrent streams calculated from available hardware channels
- DSCP/QoS marking for voice packets (configurable, default EF/46)
- Byte-order fix for DVSI hardware PCM output

**TETRA (Brew) support** needs this repository's xlxd and AMBEd, updated together:
- While a TETRA radio is connected, xlxd asks AMBEd for TETRA audio as a fourth output, which an AMBEd without the TETRA vocoder doesn't understand. D-Star/DMR transcoding can then fail while the TETRA radio is on
- An older xlxd never asks for TETRA audio, so D-Star/DMR → TETRA stays silent
- Update AMBEd first, then xlxd, as in the steps below

### Upgrade Steps

1. Update XLX:
   ```bash
   cd xlxd
   git pull
   cd src && make clean && make && make install
   ```

2. Update AMBEd:
   ```bash
   cd xlxd/ambed
   make clean && make && make install
   ```

   The first build needs `git` and internet access, to fetch the TETRA codec. `make install` only copies `ambed.ini` if there isn't one already, so your tuning is kept.

3. Restart both services, AMBEd first:
   ```bash
   systemctl restart ambed
   systemctl restart xlxd
   ```

### Current Transcoding Support (v2.7.0 + AMBEd v1.5.0)

| Path | Status | Notes |
|------|--------|-------|
| D-Star ↔ DMR | Working | Hardware transcoding via AMBEd |
| D-Star ↔ YSF | Working | Hardware transcoding via AMBEd |
| DMR ↔ YSF | Working | Same codec (AMBE2+), no transcoding needed |
| M17 ↔ M17 | Working | Native Codec2, no transcoding needed |
| M17 → D-Star/DMR/YSF | Working | Software Codec2 decode + hardware AMBE encode |
| D-Star/DMR/YSF → M17 | Working | Hardware AMBE decode + software Codec2 encode (AMBEd v1.4.0+) |
| P25 → D-Star | Working | Software IMBE decode + hardware AMBE+ encode |
| P25 → DMR/YSF/NXDN | Working | Software IMBE decode + hardware AMBE2+ encode |
| P25 → M17 | Working | Software IMBE decode + software Codec2 encode |
| D-Star/DMR/YSF → P25 | Working | Hardware AMBE decode + software IMBE encode |
| M17 → P25 | Working | Software Codec2 decode + software IMBE encode |
| TETRA → D-Star/DMR/YSF/NXDN | Working | Software ACELP decode + hardware AMBE encode |
| TETRA → P25 | Working | Software ACELP decode + software IMBE encode |
| D-Star/DMR/YSF/NXDN → TETRA | Working | Hardware AMBE decode + software ACELP encode, while a TETRA base station is connected (see [TETRA (Brew) Support](#tetra-brew-support)) |

### DMR/YSF/NXDN Audio Level Balancing

DMR, YSF, and NXDN all use the same AMBE+2 codec but with different audio level conventions. XLX automatically adjusts gains when bridging between these modes to provide consistent audio levels.

**Current gain adjustments** (set in `[Gain]` in `xlxd.ini`, defaults in `main.h`):

| Setting | Default | Applies to |
|---------|---------|------------|
| `YSF_TO_DMR` | +7 dB | All audio arriving over YSF, whatever mode it goes out on |
| `DMR_TO_YSF` | -4 dB | All audio sent out over YSF, whatever mode it came from |
| `NXDN_TO_DMR` | -6 dB | All audio arriving from NXDN peers |
| `DMR_TO_NXDN` | -3 dB | All audio sent to NXDN peers |

The aim is to balance YSF and NXDN levels with DMR. Inside the reflector all AMBE audio is held as DMR AMBE, so YSF and NXDN are converted to DMR as they arrive and back as they leave: `<MODE>_TO_DMR` applies to everything arriving over that mode (D-Star and M17 listeners hear it too), and `DMR_TO_<MODE>` to everything sent out over it. YSF to YSF audio gets both YSF adjustments. The defaults in `main.h` keep their old names, `GAIN_YSF_TO_DMR` and so on.

This adjustment is performed in the AMBE+2 bitstream by modifying the b2 voice parameter, which requires:
1. Golay FEC decoding to extract voice parameters
2. Modification of the 5-bit b2 gain index
3. PRNG re-scrambling with the updated parameters
4. Golay FEC re-encoding

The adjustment is applied once at the reflector level, providing consistent audio levels for all users without requiring individual radio configuration changes.

To tune these and AMBEd's gains for your reflector, see the [Audio Tuning Guide](AUDIO-TUNING.md).

---

## M17 Protocol Support

This version of XLX includes full M17 digital voice protocol support with bidirectional transcoding to all other supported modes.

### Key Features

- **Full M17 Protocol Implementation**: Native M17 reflector connectivity on UDP port 17000
- **Hybrid Transcoding**: M17↔DMR/YSF uses software only; M17↔D-Star uses software + hardware chain
- **Bidirectional Audio**: M17 users hear all other users (DMR/D-Star/YSF), and vice versa
- **Dual Identity**: Reflector responds to both XLX-xxx and M17-xxx callsigns
- **Module Support**: Full A-Z module mapping
- **Quality Optimized**: Uses AMBE2+ as intermediate codec for better audio quality

### How M17 Transcoding Works

M17 transcoding uses DVSI hardware via AMBEd for all paths:

- **M17 → D-Star/DMR/YSF**: Codec2 decode (software in ambed) → PCM → AMBE encode (hardware)
- **D-Star/DMR/YSF → M17**: AMBE decode (hardware) → PCM → Codec2 encode (software in ambed)

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                    M17 ↔ DMR/D-Star Transcoding (via AMBEd)                 │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│   M17 Client                    AMBEd                      DMR/D-Star       │
│   (Codec2)                   (transcoder)                   (AMBE)          │
│        │                          │                           │             │
│        ▼                          ▼                           ▼             │
│   ┌─────────┐              ┌─────────────┐              ┌─────────┐         │
│   │ Codec2  │─────────────▶│   Codec2    │              │  AMBE   │         │
│   │  Frame  │              │   Decode    │─────────────▶│  Frame  │         │
│   │(8 bytes)│              │  (software) │   DVSI HW    │(9 bytes)│         │
│   └─────────┘              │      ↓      │   Encode     └─────────┘         │
│                            │     PCM     │                                  │
│   ┌─────────┐              │      ↓      │              ┌─────────┐         │
│   │ Codec2  │◀─────────────│   Codec2    │              │  AMBE   │         │
│   │  Frame  │              │   Encode    │◀─────────────│  Frame  │         │
│   │(8 bytes)│              │  (software) │   DVSI HW    │(9 bytes)│         │
│   └─────────┘              └─────────────┘   Decode     └─────────┘         │
│                                                                             │
│                        USES DVSI HARDWARE CHANNELS                          │
└─────────────────────────────────────────────────────────────────────────────┘
```

### Transcoding Components

| Component | Purpose | Location |
|-----------|---------|----------|
| **Codec2** | M17 voice codec (3200bps) | Software in xlxd (decode) and ambed (encode) |
| **DVSI Hardware** | AMBE+/AMBE2+ encode/decode | Hardware chips via ambed |

### M17 Protocol Details

- **Port**: UDP 17000
- **Keepalive**: PING/PONG every 5 seconds
- **Timeout**: 35 seconds without PONG
- **Frame Size**: 54 bytes (including "M17 " magic)
- **Voice Codec**: Codec2 3200bps (8 bytes per 20ms frame)
- **Callsign Encoding**: Base-40 (9 characters in 6 bytes)

### Configuration

The listen port is `M17_PORT` in `[Ports]` in `xlxd.ini` (default 17000). The rest is in `main.h`:

```cpp
// M17 Protocol Settings
#define M17_PORT                17000   // UDP port, default for xlxd.ini
#define M17_KEEPALIVE_PERIOD    5       // seconds
#define M17_KEEPALIVE_TIMEOUT   35      // seconds

// Codec identifier
#define CODEC_CODEC2            3       // M17 uses Codec2
```

### Transcoder Channel Usage

M17 transcoding uses software Codec2 plus DVSI hardware for AMBE:

| Path | Method | DVSI Channels |
|------|--------|---------------|
| M17 ↔ DMR/YSF | Software Codec2 + Hardware AMBE2+ | 1 per stream |
| M17 ↔ D-Star | Software Codec2 + Hardware AMBE+ | 1 per stream |
| DMR ↔ D-Star | Hardware AMBE2+ ↔ AMBE+ | 2 per stream |
| DMR ↔ YSF | Same codec (AMBE2+) | 0 |

Example with 6 DVSI channels:
- DMR ↔ D-Star: Uses 2 hardware channels per simultaneous stream
- M17 ↔ any: Uses 1 hardware channel per stream (Codec2 is software)

---

## General Usage

The packages which are described in this document are designed to install server
software which is used for the D-Star network infrastructure.
It requires a 24/7 internet connection which can support 20 voice streams or more
to connect repeaters and hotspot dongles.

- The server requires a fixed IP-address
- The public IP address should have a DNS record which must be published in the
common host files

If you want to run this software please make sure that you can provide this
service free of charge, like the developer team provides the software and the
network infrastructure free of charge!

---

## Requirements

The software packages for Linux are tested on Debian 7 (Wheezy) 32 and 64bit or newer.
Raspbian will work but is not recommended.
Please use the stable version listed above, we cannot support others.

---

## Installation

### Debian/Ubuntu

#### After a clean installation, run update and upgrade
```bash
apt-get update
apt-get upgrade
```

#### Install required packages
```bash
apt-get install git git-core
apt-get install apache2 php
apt-get install build-essential libssl-dev
```

#### Download and compile the XLX sources
```bash
git clone https://github.com/LX3JL/xlxd.git
cd xlxd/src/
```

#### Check main.h before compiling
```bash
nano main.h
```

Most settings are now in `xlxd.ini` (see below). `main.h` holds the
defaults, plus a few build-time settings:
- `NB_OF_MODULES` - Number of modules (default 26, max 26)
- `DMRIDDB_USE_RLX_SERVER`, `YSFNODEDB_USE_RLX_SERVER`, `NXDNIDDB_USE_RLX_SERVER` - download the ID databases, or read local files
- M17 clients must specify a valid module (A-Z)

#### Compile and install
```bash
make clean
make
make install
```

#### Configure xlxd.ini
```bash
nano /xlxd/xlxd.ini
```

Set at least `CALLSIGN` and `LISTEN_IP`, and `TRANSCODER_HOST` (an IP or hostname) if AMBEd is on
another machine. If AMBEd is on this machine, leave `TRANSCODER_HOST` at `127.0.0.1` and set
AMBEd's `LISTEN_IP` to `127.0.0.1` too. Anything left out uses the default from `main.h`. xlxd checks
the file every 3 minutes, and most changes apply without a restart; the file
says which ones need one.

#### Setup the service
```bash
cp ~/xlxd/scripts/xlxd.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable xlxd
```

See `scripts/README.md` for details, and for systems without systemd.

#### Download DMR ID database
```bash
wget -O /xlxd/dmrid.dat http://xlxapi.rlx.lu/api/exportdmr.php
```

#### Setup AMBE transcoder (if using hardware)
Follow the readme in the AMBEd directory for FTDI driver and AMBE service setup.

#### Start/Stop the service
```bash
systemctl start xlxd
systemctl stop xlxd
```

#### Install dashboard
```bash
cp -r ~/xlxd/dashboard /var/www/db
chmod +r /var/log/messages
```

#### Reboot to test auto-start
```bash
reboot
```

---

## Firewall Settings

XLX Server requires the following ports to be open and forwarded properly:

| Port | Protocol | Service |
|------|----------|---------|
| 80 | TCP | HTTP (dashboard) |
| 443 | TCP | HTTPS (optional) |
| 8080 | TCP | RepNet (optional) |
| 10001 | UDP | JSON monitor feed (off by default, see below) |
| 10002 | UDP | XLX interlink |
| 22 | TCP | SSH |
| 17000 | UDP | M17 protocol |
| 42000 | UDP | YSF protocol |
| 30001 | UDP | DExtra protocol |
| 20001 | UDP | DPlus protocol |
| 30051 | UDP | DCS protocol |
| 8880 | UDP | DMR+ DMO mode |
| 62030 | UDP | MMDVM protocol |
| 10100 | UDP | AMBE controller |
| 10101-10199 | UDP | AMBE transcoding |
| 12345-12346 | UDP | Icom Terminal |
| 40000 | UDP | Icom Terminal DV |
| 21110 | UDP | Yaesu IMRS |
| 8443 | TCP | TETRA Brew server (FlowStation/BlueStation) |

The JSON monitor feed on UDP 10001 is a live push feed for an external monitor
that subscribes to it. The bundled dashboards do not use it; they read the XML
report file instead.

It is **off by default** and stays off until you turn it on in the `[JSON]`
section of `xlxd.ini`:

```ini
[JSON]
ENABLE=1
BIND_IP=127.0.0.1
APIKEY=<a long random key, e.g. the output of: openssl rand -hex 32>
```

`ENABLE` and `APIKEY` are both required: with `ENABLE=0`, or with no `APIKEY`
set, nothing listens on the port at all. The key must be 32 to 256 printable
characters with no spaces. A monitor subscribes by sending `hello <APIKEY>`;
any request with a wrong or missing key is ignored with no reply, so the key
cannot be found by probing.

Sessions are kept alive by the client: after `hello`, it should send
`ping <APIKEY>` about every 30 seconds. A connection that goes 120 seconds
without a valid `ping` (or `hello`) is dropped and must re-send `hello` to
resume. Updates are sent only to the address that authenticated, and only that
address, with the key, can end the session by sending `bye <APIKEY>`.

`BIND_IP` sets which address the feed listens on. The default `127.0.0.1`
reaches only this machine, which suits a dashboard or monitor running locally
and needs no firewall rule. Use `0.0.0.0` for every interface, or a specific
address (such as a VPN or tunnel IP) to expose it on just that one. It is
separate from the reflector's own `LISTEN_IP`. All three settings need a
restart to take effect, and `xlxd.ini` should be readable only by root so the
key stays private.

The key and the feed travel as plain text. On the default loopback address
that never leaves the machine; if you bind it to a network address, carry it
inside a VPN or tunnel, or at least firewall the port to the monitor's address,
as anyone who can see the traffic can read the key.

Expose and forward 10001 only if you run a monitor on another host that needs
it, and then open it only to that host. Otherwise leave it closed: a local
monitor reaches it over loopback with no firewall rule, and nothing else needs
it.

---

## M17 Client Connection

M17 clients can connect using:

- **Reflector callsign**: `M17-XXX` or `XLX-XXX` (where XXX is your reflector ID)
- **Module**: A-Z (must be specified, invalid modules rejected)
- **Port**: 17000/UDP

### Connection Sequence

```
Client                              Reflector
   |                                    |
   |-------- CONN (callsign) ---------->|
   |                                    |
   |<--------- ACKN / NACK -------------|
   |                                    |
   |<---------- PING -------------------|
   |                                    |
   |----------- PONG ------------------>|
   |           (every 5s)               |
   |                                    |
   |-------- Voice Frames ------------->|
   |<------- Voice Frames --------------|
   |                                    |
   |---------- DISC ------------------->|
   |                                    |
```

---

## Architecture Overview

### Source Files for M17 Support

| File | Purpose |
|------|---------|
| `cm17protocol.h/cpp` | M17 protocol handler |
| `cm17client.h/cpp` | M17 client management |
| `codec2/*.cpp` | Embedded Codec2 library (decode only in xlxd) |

### Source Files for YSF Peer Support

| File | Purpose |
|------|---------|
| `cysfpeer.h/cpp` | YSF peer management |
| `cysfpeerclient.h/cpp` | YSF peer client for voice routing |
| `cpeercallsignlist.h/cpp` | Peer list with YSF/NXDN support |

### Source Files for NXDN Peer Support

| File | Purpose |
|------|---------|
| `cnxdnprotocol.h/cpp` | NXDN protocol handler (peer-only) |
| `cnxdnpeer.h/cpp` | NXDN peer management |
| `cnxdnpeerclient.h/cpp` | NXDN peer client for voice routing |
| `nxdndefines.h` | NXDN protocol constants |
| `cnxdniddir.h/cpp` | NXDN ID database base class |
| `cnxdniddirhttp.h/cpp` | NXDN ID database HTTP fetcher |

### Source Files for P25 Peer Support

| File | Purpose |
|------|---------|
| `cp25protocol.h/cpp` | P25 protocol handler (peer-only) |
| `cp25peer.h/cpp` | P25 peer management |
| `cp25peerclient.h/cpp` | P25 peer client for voice routing |
| `p25defines.h` | P25 protocol constants |

### Source Files for REF/DPlus Peer Support

| File | Purpose |
|------|---------|
| `cdplusprotocol.h/cpp` | DPlus protocol handler (clients + REF peers) |
| `cdpluspeer.h/cpp` | DPlus/REF peer management |
| `cdpluspeerclient.h/cpp` | DPlus peer client for voice routing |

### Source Files for XRF/DExtra Peer Support

| File | Purpose |
|------|---------|
| `cdextraprotocol.h/cpp` | DExtra protocol handler (clients + XRF peers) |
| `cdextrapeer.h/cpp` | DExtra/XRF peer management |
| `cdextrapeerclient.h/cpp` | DExtra peer client for voice routing |

### Source Files for DCS Peer Support

| File | Purpose |
|------|---------|
| `cdcsprotocol.h/cpp` | DCS protocol handler (clients + DCS peers) |
| `cdcspeer.h/cpp` | DCS peer management |
| `cdcspeerclient.h/cpp` | DCS peer client for voice routing |

### Class Hierarchy

```
CProtocol (base)
    └── CM17Protocol (M17 protocol handler)

CClient (base)
    └── CM17Client (M17 client)

CPacketQueue (base)
    └── CCodecStream (transcoder stream to AMBEd)
```

### Protocol Threading Model

Most protocol handlers use a split RX/TX thread architecture. The receive thread (RxTask) handles inbound packets, stream open/close, and timeout detection. The transmit thread (TxTask) handles outbound packet queuing, keepalives, and peer management, waking via a condition variable when packets are queued.

**Split RX/TX threads:** DExtra (XRF), DPlus (REF), DCS, M17, YSF, NXDN, P25, Brew (TETRA)
**Single thread (legacy):** XLX interlink, DMR+ (DMRplus), DMR MMDVM

This separation was introduced to prevent transmission tail loss — in the original single-threaded design, time spent processing outbound packets could delay reception of inbound packets, causing the final frames of a transmission to be missed or the stream to time out prematurely. With split threads, the RX path is never blocked by TX processing.

Each split protocol's stream cache uses per-slot mutexes to protect shared state between the RX and TX threads. Lock ordering is enforced across all protocols to prevent deadlocks: global locks (Peers, Clients, GateKeeper) are never held simultaneously, and peer/gatekeeper data is snapshotted into local variables before acquiring other locks.

---

## YSF Master Server

The XLX Server acts as a YSF Master, providing 26 Wires-X rooms.
It is separate from the regular YSFReflector network - registration at ysfreflector.de is optional.

---

## YSF Reflector Peering

XLX can connect directly to YSF reflectors as a peer, allowing bidirectional voice between YSF reflector users and XLX users (DMR, D-Star, M17, etc.).

### Configuration

Add YSF peers to your `xlxd.interlink` file:

```
# YSF Reflector Peering
# Format: YSF<id> <hostname>:<port> <module>
#
# - YSF ID must be 5 digits (pad with zeros if needed)
# - Port is required (typically 42000 for YSF reflectors)
# - Only ONE module allowed per YSF peer (they are single-room)

YSF12345 ysf.example.com:42000 B
YSF00999 192.168.1.100:42000 E
```

### How It Works

- XLX connects to the YSF reflector as a client using native YSF protocol
- Voice traffic flows bidirectionally between the linked module and the YSF reflector
- YSF and DMR both use AMBE2+ codec, so no transcoding is needed between them
- D-Star and M17 users are transcoded as normal

### Notes

- The YSF reflector must be accessible from your XLX server
- YSF peers appear alongside XLX peers in the dashboard
- Traffic shows the originating user's callsign, not the reflector callsign

---

## NXDN Reflector Peering

XLX can connect directly to NXDN reflectors as a peer, allowing bidirectional voice between NXDN reflector users and XLX users (DMR, D-Star, M17, YSF, etc.).

### Configuration

Add NXDN peers to your `xlxd.interlink` file:

```
# NXDN Reflector Peering
# Format: NXnnnnn <hostname>:<port> <module>
#
# - NXDN ID is 5 digits (00001-65535, pad with zeros if needed)
# - Port is REQUIRED (no default - NXDN reflectors use various ports)
# - Only ONE module allowed per NXDN peer (they are single-room)

NX31672 nxdn.example.com:41400 E
NX00100 192.168.1.100:41400 B
```

### How It Works

- XLX connects to the NXDN reflector as a client using native NXDN protocol
- Voice traffic flows bidirectionally between the linked module and the NXDN reflector
- **No AMBEd required**: NXDN uses the same AMBE2+ codec as DMR/YSF, so voice data passes directly through XLXd without transcoding
- Audio gain is automatically adjusted between NXDN↔DMR (see DMR/YSF/NXDN Audio Level Balancing section)
- D-Star and M17 users are transcoded via AMBEd as normal

### Protocol Details

| Packet Type | Size | Purpose |
|-------------|------|---------|
| NXDNP | 17 bytes | Poll/Connect/Keepalive |
| NXDNU | 17 bytes | Unlink |
| NXDND | 43 bytes | Voice/Data |

### NXDN ID Database

XLX automatically downloads and caches the NXDN user database every 12 hours. This allows XLX to display callsigns instead of numeric NXDN IDs when users transmit.

**Data Sources:**
- Primary: `http://database.radioid.net/static/nxdn.csv`
- Fallback: `http://www.pistar.uk/downloads/NXDN.csv`

The user-agent is set to `XLX {version} NXDN Client Updater` to properly identify XLX to the upstream servers.

Configuration in `main.h`:
```cpp
#define NXDNIDDB_USE_RLX_SERVER         1       // 1 = use http, 0 = use local file
#define NXDNIDDB_PATH                   "/xlxd/nxdn.csv"  // local file path, default for xlxd.ini
#define NXDNIDDB_REFRESH_RATE           720     // in minutes (12 hours)
```

The local file path can be changed with `NXDNIDDB_PATH` in `[Files]` in `xlxd.ini`.

### Notes

- NXDN IDs are 16-bit (1-65535), represented as 5-digit strings
- The NXDN reflector must be accessible from your XLX server
- NXDN peers appear alongside other peers in the dashboard
- User callsigns are looked up from the NXDN ID database (falls back to "NXDNnnnnn" if not found)

---

## P25 Reflector Peering

XLX can connect directly to P25 reflectors as a peer, allowing bidirectional voice between P25 reflector users and XLX users (DMR, D-Star, M17, YSF, NXDN, etc.).

**Note:** P25 support is peer-only. XLX does not support direct P25 client connections - users must connect via a P25 reflector that is peered with XLX.

### Configuration

Add P25 peers to your `xlxd.interlink` file:

```
# P25 Reflector Peering
# Format: P25nnnnn <hostname>:<port> <module>
#
# - P25 ID is 5 digits (pad with zeros if needed)
# - Port is REQUIRED (no default - P25 reflectors use various ports)
# - Only ONE module allowed per P25 peer (they are single-room)

P2531672 p25.example.com:41000 E
P2500100 192.168.1.100:41000 B
```

### How It Works

- XLX connects to the P25 reflector using native P25 protocol
- Voice traffic flows bidirectionally between the linked module and the P25 reflector
- **AMBEd required**: Unlike NXDN which shares the AMBE2+ codec with DMR, P25 uses the IMBE codec which must be transcoded via software vocoders in AMBEd v1.4.0+
- All other modes (D-Star, DMR, YSF, NXDN, M17) are transcoded automatically

### Transcoding Details

P25 uses the IMBE (Improved Multi-Band Excitation) codec. AMBEd v1.4.0+ includes software IMBE encode/decode:

| Path | Method |
|------|--------|
| P25 → D-Star | Software IMBE decode → PCM → Hardware AMBE+ encode |
| P25 → DMR/YSF/NXDN | Software IMBE decode → PCM → Hardware AMBE2+ encode |
| P25 → M17 | Software IMBE decode → PCM → Software Codec2 encode |
| D-Star → P25 | Hardware AMBE+ decode → PCM → Software IMBE encode |
| DMR/YSF/NXDN → P25 | Hardware AMBE2+ decode → PCM → Software IMBE encode |
| M17 → P25 | Software Codec2 decode → PCM → Software IMBE encode |

### Notes

- P25 peers appear alongside other peers in the dashboard
- The P25 reflector must be accessible from your XLX server
- P25 transcoding uses 2 DVSI hardware channels per stream (for AMBE encode/decode paths)
- Pure software paths (P25 ↔ M17) do not require DVSI hardware channels

---

## REF/DPlus Reflector Peering

XLX can connect directly to REF reflectors as a peer using the DPlus protocol, allowing bidirectional voice between REF reflector users and XLX users (DMR, M17, YSF, NXDN, P25, etc.).

**Note:** REF peering support is outbound only (XLX connects to REF as a client). REF reflectors cannot initiate connections to XLX.

### Configuration

Add REF peers to your `xlxd.interlink` file:

```
# REF/DPlus Reflector Peering
# Format: REFnnn <hostname>[:port] <local><remote>
#
# - REF callsign must be REFnnn format (e.g., REF001, REF123)
# - Port defaults to 20001 if not specified
# - Module mapping: first letter = local XLX module, second = remote REF module
# - Both module letters must be A-Z

REF001 ref001.example.com EA          # XLX module E links to REF001 module A
REF030 ref030.dstargateway.org:20001 AA    # XLX module A links to REF030 module A
REF123 192.168.1.100 BC               # XLX module B links to REF123 module C
```

### How It Works

- XLX connects to the REF reflector as a DPlus client
- Connection uses the standard DPlus handshake: connect → echo → login → ack
- Voice traffic flows bidirectionally between the linked XLX module and the remote REF module
- **No AMBEd required for D-Star**: REF and D-Star both use AMBE+ codec, so voice data passes directly through XLXd
- DMR, YSF, NXDN, M17, and P25 users are transcoded via AMBEd as normal
- XLX logs in with `PEER_LOGIN_CALLSIGN` from `[DPlus]` in `xlxd.ini`, and sends it in RPT1 with the local module. A REF reflector can refuse traffic ("rpt1 not registered") unless it is a callsign registered on the D-Star gateway network, so set it to yours. Left empty, XLX uses its own callsign as `REFnnn`
- XLX only takes traffic for the linked REF module: a header is accepted when its RPT1 or RPT2 is the REF callsign with that module, as in ircDDBGateway. Headers naming another module of the same REF are dropped. A REF that names itself in neither field is passed as before, and logged once

### Module Mapping

Unlike YSF/NXDN/P25 peering which only supports one module, REF peering uses explicit module mapping:

| Config | Meaning |
|--------|---------|
| `EA` | XLX module E ↔ REF module A |
| `AA` | XLX module A ↔ REF module A |
| `BC` | XLX module B ↔ REF module C |

This allows you to link any XLX module to any REF module.

### Connection Sequence

```
XLX (client)                           REF (server)
    |                                       |
    |-------- Connect (0x05) -------------->|
    |                                       |
    |<------- Connect Echo -----------------|
    |                                       |
    |-------- Login (callsign) ------------>|
    |                                       |
    |<------- Login ACK (OKRW) -------------|
    |                                       |
    |<-------- Keepalive (0x03) ----------->|
    |           (every 5 seconds)           |
    |                                       |
    |<-------- Voice Frames --------------->|
    |                                       |
```

### Protocol Details

| Parameter | Value |
|-----------|-------|
| Port | 20001 (default) |
| Keepalive | Every 5 seconds |
| Timeout | 30 seconds |
| Voice Codec | AMBE+ (same as D-Star) |

### Notes

- REF peers appear alongside other peers in the dashboard
- The REF reflector must be accessible from your XLX server
- D-Star traffic flows directly without transcoding
- Other modes (DMR, YSF, M17, etc.) are transcoded via AMBEd
- XLX identifies itself using its configured callsign (with REF prefix), or `PEER_LOGIN_CALLSIGN` from `[DPlus]` in `xlxd.ini` when it is set
- Connection state is logged: connecting → logging in → connected

---

## XRF/DExtra Reflector Peering

XLX can connect directly to XRF reflectors as a peer using the DExtra protocol, allowing bidirectional voice between XRF reflector users and XLX users (DMR, M17, YSF, NXDN, P25, etc.).

**Note:** XRF peering support is outbound only (XLX connects to XRF as a client). XRF reflectors cannot initiate connections to XLX via this mechanism.

### Configuration

Add XRF peers to your `xlxd.interlink` file:

```
# XRF/DExtra Reflector Peering
# Format: XRFnnn <hostname>[:port] <local><remote>
#
# - XRF callsign must be XRFnnn format (e.g., XRF001, XRF123)
# - Port defaults to 30001 if not specified
# - Module mapping: first letter = local XLX module, second = remote XRF module
# - Both module letters must be A-Z

XRF001 xrf001.example.com EA          # XLX module E links to XRF001 module A
XRF030 xrf030.dstargateway.org:30001 AA    # XLX module A links to XRF030 module A
XRF123 192.168.1.100 BC               # XLX module B links to XRF123 module C
```

### How It Works

- XLX connects to the XRF reflector as a DExtra client
- Connection uses the standard DExtra handshake with XRF revision 2 format
- Voice traffic flows bidirectionally between the linked XLX module and the remote XRF module
- **No AMBEd required for D-Star**: XRF and D-Star both use AMBE+ codec, so voice data passes directly through XLXd
- DMR, YSF, NXDN, M17, and P25 users are transcoded via AMBEd as normal

### Module Mapping

Like REF peering, XRF peering uses explicit module mapping:

| Config | Meaning |
|--------|---------|
| `EA` | XLX module E ↔ XRF module A |
| `AA` | XLX module A ↔ XRF module A |
| `BC` | XLX module B ↔ XRF module C |

This allows you to link any XLX module to any XRF module.

### Connection Sequence

```
XLX (client)                           XRF (server)
    |                                       |
    |-------- Connect (XRF rev 2) --------->|
    |                                       |
    |<------- Connect ACK ------------------|
    |                                       |
    |<-------- Keepalive ------------------>|
    |           (every 10 seconds)          |
    |                                       |
    |<-------- Voice Frames --------------->|
    |                                       |
```

### Protocol Details

| Parameter | Value |
|-----------|-------|
| Port | 30001 (default) |
| Keepalive | Every 10 seconds |
| Timeout | 60 seconds |
| Voice Codec | AMBE+ (same as D-Star) |

### Notes

- XRF peers appear alongside other peers in the dashboard
- The XRF reflector must be accessible from your XLX server
- D-Star traffic flows directly without transcoding
- Other modes (DMR, YSF, M17, etc.) are transcoded via AMBEd
- XLX identifies itself using its configured callsign (with XRF prefix)

---

## DCS Reflector Peering

XLX can connect directly to DCS reflectors as a peer using the DCS protocol, allowing bidirectional voice between DCS reflector users and XLX users (DMR, M17, YSF, NXDN, P25, etc.).

**Note:** DCS peering support is outbound only (XLX connects to DCS as a client). DCS reflectors cannot initiate connections to XLX via this mechanism.

### Configuration

Add DCS peers to your `xlxd.interlink` file:

```
# DCS Reflector Peering
# Format: DCSnnn <hostname>[:port] <local><remote>
#
# - DCS callsign must be DCSnnn format (e.g., DCS001, DCS123)
# - Port defaults to 30051 if not specified
# - Module mapping: first letter = local XLX module, second = remote DCS module
# - Both module letters must be A-Z

DCS001 dcs001.example.com EA          # XLX module E links to DCS001 module A
DCS030 dcs030.xreflector.net:30051 AA    # XLX module A links to DCS030 module A
DCS123 192.168.1.100 BC               # XLX module B links to DCS123 module C
```

### How It Works

- XLX connects to the DCS reflector as a DCS client
- Connection uses the standard DCS handshake with 519-byte connect packet
- Voice traffic flows bidirectionally between the linked XLX module and the remote DCS module
- **No AMBEd required for D-Star**: DCS and D-Star both use AMBE+ codec, so voice data passes directly through XLXd
- DMR, YSF, NXDN, M17, and P25 users are transcoded via AMBEd as normal

### Module Mapping

Like REF and XRF peering, DCS peering uses explicit module mapping:

| Config | Meaning |
|--------|---------|
| `EA` | XLX module E ↔ DCS module A |
| `AA` | XLX module A ↔ DCS module A |
| `BC` | XLX module B ↔ DCS module C |

This allows you to link any XLX module to any DCS module.

### Connection Sequence

```
XLX (client)                           DCS (server)
    |                                       |
    |-------- Connect (519 bytes) --------->|
    |                                       |
    |<------- Connect ACK (14 bytes) -------|
    |                                       |
    |<-------- Keepalive ------------------>|
    |           (every 5 seconds)           |
    |                                       |
    |<-------- Voice Frames --------------->|
    |                                       |
```

### Protocol Details

| Parameter | Value |
|-----------|-------|
| Port | 30051 (default) |
| Keepalive | Every 5 seconds |
| Timeout | 30 seconds |
| Connect Packet | 519 bytes |
| Voice Codec | AMBE+ (same as D-Star) |

### Notes

- DCS peers appear alongside other peers in the dashboard
- The DCS reflector must be accessible from your XLX server
- D-Star traffic flows directly without transcoding
- Other modes (DMR, YSF, M17, etc.) are transcoded via AMBEd
- XLX identifies itself using its configured callsign

---

## TETRA (Brew) Support

xlxd includes a Brew server, so a TETRA base station running
[FlowStation](https://github.com/razvanzeces/flowstation) (or BlueStation) can
connect to the reflector directly, the same way it would connect to
TetraPack. TETRA radios on that base station then talk to
D-Star, DMR, YSF, NXDN and P25 users on the reflector's modules.

> **Do not bridge this Brew server to TetraPack.** It is a standalone Brew
> server for your own base stations, not part of TetraPack, and the TetraPack
> team do not want reflectors or other Brew servers bridged onto their
> network. Point each base station at either this reflector or TetraPack, and
> don't run a bridge between them.

Brew is the TetraPack team's protocol, and this server is built on their
work. Credit and thanks to the TetraPack team for Brew.

### How It Works

- xlxd listens for Brew connections on **TCP 8443** (`BREW_PORT` in `[Ports]`),
  as plain WebSocket (`ws://`), or encrypted (`wss://`) when TLS is turned on
  in `[Brew]`.
- The base station logs in with HTTP Digest. The reflector is
  **passwordless**: the username identifies the station, and any password is
  accepted (the same ID-based trust as the DMR/YSF/NXDN/P25 protocols).
- Each TETRA talk group (GSSI) maps to one reflector module, using the same
  4000-block convention as DMR: **GSSI 4001 = module A, 4002 = B … 4026 = Z**.
  4000 is not used.
- Voice is transcoded by AMBEd: TETRA ACELP is decoded in software, then
  encoded to AMBE+/AMBE2+ by the DVSI hardware for D-Star/DMR, and to IMBE in
  software for P25. In the other direction, D-Star/DMR/YSF/NXDN audio is
  encoded to ACELP in software.

Each Brew voice message carries 60 ms of audio, so AMBEd turns one TETRA
message into three 20 ms AMBE frames, and three AMBE frames back into one
TETRA message:

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                  TETRA ↔ DMR/D-Star Transcoding (via AMBEd)                 │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│   TETRA Radio                   AMBEd                      DMR/D-Star       │
│   (ACELP)                    (transcoder)                    (AMBE)         │
│        │                          │                           │             │
│        ▼                          ▼                           ▼             │
│   ┌─────────┐              ┌─────────────┐              ┌─────────┐         │
│   │  ACELP  │─────────────▶│    ACELP    │              │ 3 x AMBE│         │
│   │ message │              │   Decode    │─────────────▶│  Frames │         │
│   │(35 bytes│              │  (software) │   DVSI HW    │(9 bytes │         │
│   │  60 ms) │              │      ↓      │   Encode     │ 20 ms)  │         │
│   └─────────┘              │  PCM 60 ms  │              └─────────┘         │
│                            │  ↓ 3 x 20ms │                                  │
│   ┌─────────┐              │      ↓      │              ┌─────────┐         │
│   │  ACELP  │◀─────────────│    ACELP    │              │ 3 x AMBE│         │
│   │ message │              │   Encode    │◀─────────────│  Frames │         │
│   │(35 bytes│              │  (software) │   DVSI HW    │(9 bytes │         │
│   │  60 ms) │              └─────────────┘   Decode     │ 20 ms)  │         │
│   └─────────┘                                           └─────────┘         │
│                                                                             │
│   One Brew message = 2 ACELP frames (2 x 137 bits) = 60 ms = 3 AMBE frames  │
│                                                                             │
│                        USES DVSI HARDWARE CHANNELS                          │
└─────────────────────────────────────────────────────────────────────────────┘
```

### Connecting a FlowStation Base Station

Add a `[brew]` section to the FlowStation `config.toml`, pointing at your
reflector:

```toml
[brew]
host = "xlx.example.org"    # your reflector's hostname or IP
port = 8443
tls = false                 # true if TLS is on in xlxd.ini [Brew]
username = 123456700        # your station's ID
password = "anything"       # not checked by xlxd
```

Restart FlowStation. The xlxd log shows the backhaul connecting, then each
radio as it registers and joins a talk group:

```
[Brew] subscriber 2357263 registered from 203.0.113.10
[Brew] 2357263 affiliated GSSI 4002 -> module B
```

Notes:

- Point `host` at an address that reaches the reflector directly. A
  Cloudflare-proxied hostname won't pass port 8443.
- For an encrypted connection, see "Encrypting the Connection (TLS)" below.
- Don't include 4001-4026 in FlowStation's `local_ssi_ranges`, or that traffic
  stays inside the cell and never reaches the reflector.
- There is no per-station access control yet: any FlowStation that can reach
  port 8443 can connect. Restrict the port in your firewall if you need to.

### Encrypting the Connection (TLS)

xlxd can serve the Brew connection over TLS itself, so the base station's
login and voice are encrypted. Give it a certificate for a hostname that
points straight at the reflector, for example one from Let's Encrypt, and set
in `xlxd.ini`:

```ini
[Brew]
TLS_ENABLE=1
TLS_CERT=/etc/letsencrypt/live/xlx.example.org/fullchain.pem
TLS_KEY=/etc/letsencrypt/live/xlx.example.org/privkey.pem
```

Restart xlxd. The log shows `Brew: listening on TCP port 8443 (wss://, TLS)`.
Then set `tls = true` in FlowStation's `[brew]` section, with `host` set to
the hostname on the certificate.

- Use the full-chain certificate file, not just the certificate on its own.
- The hostname must reach the reflector directly (in Cloudflare, DNS only,
  not proxied).
- A renewed certificate is picked up within a minute, with no restart.
- If the certificate or key can't be loaded, xlxd says why in the log and
  doesn't start, so a typo in a path can't quietly turn encryption off.
- With TLS on, the port only accepts `wss://`: every base station on this
  reflector needs `tls = true`.

### Talk Groups on the TETRA Radio

Program a talk group in the radio's codeplug for each module you want to use,
with the GSSI from this table:

| Module | GSSI | | Module | GSSI |
|--------|------|-|--------|------|
| A | 4001 | | N | 4014 |
| B | 4002 | | O | 4015 |
| C | 4003 | | P | 4016 |
| D | 4004 | | Q | 4017 |
| E | 4005 | | R | 4018 |
| F | 4006 | | S | 4019 |
| G | 4007 | | T | 4020 |
| H | 4008 | | U | 4021 |
| I | 4009 | | V | 4022 |
| J | 4010 | | W | 4023 |
| K | 4011 | | X | 4024 |
| L | 4012 | | Y | 4025 |
| M | 4013 | | Z | 4026 |

Select the talk group on the radio and it affiliates to that module. Only
modules enabled on your reflector carry traffic. GSSI 4002 and DMR talk group
4002 land in the same room (module B), so TETRA and DMR users on that number
hear each other.

Use the radio user's DMR ID as the radio's ISSI. xlxd looks the ID up in the
DMR ID database to get the callsign shown to D-Star/DMR users and on the
dashboard (with suffix `TETR`). An ID that isn't in the database shows as the
reflector's own callsign.

When a D-Star or DMR user talks, the TETRA radio shows their DMR ID as the
caller.

### Transcoder Outputs

AMBEd normally returns three output codecs per stream. For D-Star and
DMR/YSF/NXDN sources, xlxd asks for **TETRA as a fourth output while at least
one TETRA radio is connected**, so every mode, P25 included, hears the call.
The TETRA encoder runs in software, so it doesn't use any DVSI hardware
channels, and it is only switched on while TETRA radios are connected.

### Building AMBEd with TETRA Support

AMBEd decodes and encodes ACELP with
[outerplane/tetra-codec](https://github.com/outerplane/tetra-codec). The
codec is derived from the ETSI reference code, so it is not stored in this
repository: `make` in `ambed/` runs `octetra/fetch-octetra.sh`, which clones a
pinned commit and checks every file's MD5 before building. The build machine
needs `git` and internet access the first time. Rebuild and deploy AMBEd
along with xlxd, since the TETRA replies need a matching xlxd.

### Dashboard

dashboard2 has a **TETRA Peers** page listing connected radios (ISSI, IP and
talk group). Enable it in `pgs/config.inc.php`:

```php
$PageOptions['TETRAPeerPage']['Show']        = true;
$PageOptions['TETRAPeerPage']['ServiceUnit'] = 'xlxd.service';
$PageOptions['TETRAPeerPage']['BrewPort']    = 8443;
```

Like the YSF/NXDN/P25 peer pages, it reads the systemd journal, so the web
server user must be able to read it:

```bash
sudo usermod -aG systemd-journal www-data && sudo systemctl restart apache2
```

### Source Files for TETRA Support

- `src/cbrewprotocol.cpp/h` - Brew protocol: subscribers, talk groups, calls, voice
- `src/cbrewwsserver.cpp/h` - WebSocket server and Digest login
- `src/cbrewdefines.h` - Brew constants (port, message types)
- `ambed/cacelpcodec.cpp/h` - ACELP codec wrapper
- `ambed/octetra/fetch-octetra.sh` - fetches the TETRA codec at build time

---

## Troubleshooting

### M17 clients cannot connect
- Verify UDP port 17000 is open in firewall
- Check reflector logs for connection attempts
- Ensure client is using correct callsign format

### Audio quality issues on M17
- M17 uses software Codec2 transcoding (full fidelity)
- AMBE encode/decode uses DVSI hardware via AMBEd
- If audio is poor, check ambed connectivity and DVSI hardware

### Transcoding not working
- Verify AMBEd v1.5.0 from this repository is running and connected
- Check console output for codec stream creation messages
- Ensure Codec2 library initialized correctly in ambed

### P25 peering issues
- Verify the P25 reflector hostname and port are correct in xlxd.interlink
- Check that outbound UDP to the P25 reflector port is not blocked
- AMBEd v1.4.0+ is required for IMBE software vocoder support
- Check ambed startup output for "Software vocoders : X IMBE (P25), X Codec2 (M17)"

### TETRA (Brew) issues
- FlowStation can't connect: check the Brew port (TCP 8443 by default) is open, FlowStation's `tls` matches `TLS_ENABLE` in `[Brew]`, and that `host` reaches the reflector directly (not through a Cloudflare-proxied name)
- `Brew: TLS handshake failed ... http request`: a base station is connecting with `tls = false` to a reflector that has TLS on
- Radios don't appear on the TETRA Peers page: check the xlxd log for `[Brew] subscriber ... registered` and `affiliated GSSI ... -> module`
- A GSSI shows `-> module -`: it is outside 4001-4026, so it doesn't map to a module
- TETRA radio shows the caller but plays nothing from D-Star/DMR: check the AMBEd log for `ACELP software encoding enabled for stream` when the call starts. If it's missing, AMBEd is older than xlxd
- TETRA talkers show as the reflector's callsign: the ISSI isn't in the DMR ID database

### REF peering issues
- Verify the REF hostname and port are correct in xlxd.interlink (default port 20001)
- Check that outbound UDP to the REF port is not blocked by firewall
- Module string must be exactly 2 uppercase letters (e.g., "AA", "EA", "BC")
- Check logs for connection state: "DPlus connecting" → "connect echo" → "login ack - connected"
- If stuck at "connecting", the REF may be unreachable or port blocked
- If stuck at "logging in", the REF may be rejecting the login (check REF's whitelist)
- If "login nack" received, your callsign may not be authorized on that REF
- If the REF logs "transmit prohibited, rpt1 not registered", set `PEER_LOGIN_CALLSIGN` in `xlxd.ini` to a callsign registered on the D-Star gateway network
- If XLX logs that the peer "sent a header with RPT1 ... and RPT2 ..., neither is REFnnn", the name in xlxd.interlink is not the name the reflector uses for itself. Traffic is still passed, but from all of its modules

### XRF peering issues
- Verify the XRF hostname and port are correct in xlxd.interlink (default port 30001)
- Check that outbound UDP to the XRF port is not blocked by firewall
- Module string must be exactly 2 uppercase letters (e.g., "AA", "EA", "BC")
- Check logs for "DExtra connecting" → "connect ack - connected"
- If stuck at "connecting", the XRF may be unreachable or port blocked
- If connect timeout occurs, the XRF may not be accepting connections

### DCS peering issues
- Verify the DCS hostname and port are correct in xlxd.interlink (default port 30051)
- Check that outbound UDP to the DCS port is not blocked by firewall
- Module string must be exactly 2 uppercase letters (e.g., "AA", "EA", "BC")
- Check logs for "DCS peer connecting" → "DCS peer connected"
- If stuck at "connecting", the DCS reflector may be unreachable or port blocked
- If connect timeout occurs, the DCS may not be accepting connections
- DCS uses 519-byte connect packets - ensure no packet fragmentation issues

---

## License

GPL v3 - See LICENSE file for details.

---

## Credits

### XLX Reflector
- **Jean-Luc Deltombe (LX3JL)** - XLX original author
- **Luc Engelmann (LX1IQ)** - XLX contributor

### M17 Protocol Implementation
- **Andy Taylor (MW0MWZ)** - M17 native support implementation for XLX
  - Native M17 reflector connectivity
  - Codec2 software transcoding integrated with AMBEd
- **M17 Project** - M17 protocol specification (https://m17project.org)

### YSF Reflector Peering
- **Andy Taylor (MW0MWZ)** - YSF reflector peering implementation
  - Native YSF protocol peering support
  - Bidirectional voice bridging between YSF reflectors and XLX
- **Jonathan Naylor (G4KLX)** - MMDVMHost (https://github.com/g4klx/MMDVMHost)
  - YSF protocol reference implementation

### NXDN Reflector Peering
- **Andy Taylor (MW0MWZ)** - NXDN reflector peering implementation
  - Native NXDN protocol peering support
  - Bidirectional voice bridging between NXDN reflectors and XLX
- **Jonathan Naylor (G4KLX)** - MMDVMHost (https://github.com/g4klx/MMDVMHost)
  - NXDN protocol reference implementation
- **Andy Uribe (CA6JAU)** - NXDN cross-mode gateway implementations
  - NXDN2DMR (https://github.com/juribeparada/NXDN2DMR)
  - DMR2NXDN (https://github.com/juribeparada/DMR2NXDN)
- **Doug McLain (AD8DP)** - Current maintainer of NXDN cross-mode gateways
  - Protocol handling and cross-mode patterns

### P25 Reflector Peering
- **Andy Taylor (MW0MWZ)** - P25 reflector peering implementation
  - Native P25 protocol peering support
  - Bidirectional voice bridging between P25 reflectors and XLX
- **Jonathan Naylor (G4KLX)** - MMDVMHost (https://github.com/g4klx/MMDVMHost)
  - P25 protocol reference implementation
- **Doug McLain (AD8DP)** - P25 cross-mode gateway implementations
  - DMR2P25 and P252DMR (https://github.com/nostar)
  - Cross-mode patterns and protocol handling inspiration

### REF/DPlus Reflector Peering
- **Dan Srebnick (K2IE)** - DPlus login refinements
- **Andy Taylor (MW0MWZ)** - REF/DPlus reflector peering implementation
  - Native DPlus protocol peering support (XLX as client to REF)
  - Bidirectional voice bridging between REF reflectors and XLX
  - Module mapping support (any XLX module to any REF module)
- **Jonathan Naylor (G4KLX)** - ircDDBGateway (https://github.com/g4klx/ircDDBGateway)
  - DPlus protocol reference implementation

### XRF/DExtra Reflector Peering
- **Andy Taylor (MW0MWZ)** - XRF/DExtra reflector peering implementation
  - Native DExtra protocol peering support (XLX as client to XRF)
  - Bidirectional voice bridging between XRF reflectors and XLX
  - Module mapping support (any XLX module to any XRF module)
- **Jonathan Naylor (G4KLX)** - ircDDBGateway (https://github.com/g4klx/ircDDBGateway)
  - DExtra protocol reference implementation

### DCS Reflector Peering
- **Andy Taylor (MW0MWZ)** - DCS reflector peering implementation
  - Native DCS protocol peering support (XLX as client to DCS)
  - Bidirectional voice bridging between DCS reflectors and XLX
  - Module mapping support (any XLX module to any DCS module)
- **Jonathan Naylor (G4KLX)** - ircDDBGateway (https://github.com/g4klx/ircDDBGateway)
  - DCS protocol reference implementation

### TETRA (Brew) Server
- **Dave (M0UPM)** - Brew server implementation for XLX
  - TETRA base stations connect to XLX directly over Brew
  - TETRA ACELP transcoding in AMBEd, in both directions
  - TETRA Peers dashboard page
- **TetraPack team** - the Brew protocol this server implements
- **FlowStation** (https://github.com/razvanzeces/flowstation) - Brew client used as the protocol reference

### Voice Codecs

#### Codec2 (M17 Voice Codec)
- **David Rowe (VK5DGR)** - Codec2 library author (https://github.com/drowe67/codec2)
- Open source voice codec used by M17 protocol
- 3200bps mode provides 8 bytes per 20ms voice frame

#### IMBE (P25 Voice Codec)
- **OP25 Project by Osmocom** - Software IMBE vocoder (https://github.com/osmocom/op25)
- 88-bit frames (11 bytes) per 20ms voice frame
- Used for P25 reflector peering support

#### ACELP (TETRA Voice Codec)
- **outerplane/tetra-codec** (https://github.com/outerplane/tetra-codec) - TETRA ACELP codec, based on the ETSI EN 300 395-2 reference code
- Fetched at build time and not stored in this repository
- 137-bit frames per 30 ms; Brew carries two per 60 ms message

### Reference Projects

| Project | Author | Used For |
|---------|--------|----------|
| [Codec2](https://github.com/drowe67/codec2) | VK5DGR | M17 voice codec |
| [OP25](https://github.com/osmocom/op25) | Osmocom | P25 IMBE voice codec |
| [tetra-codec](https://github.com/outerplane/tetra-codec) | outerplane | TETRA ACELP voice codec |
| [FlowStation](https://github.com/razvanzeces/flowstation) | razvanzeces | Brew protocol reference |

---

(c) 2016 Jean-Luc Deltombe (LX3JL) and Luc Engelmann (LX1IQ)

