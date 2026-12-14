//
//  cstream.cpp
//  ambed
//
//  Created by Jean-Luc Deltombe (LX3JL) on 15/04/2017.
//  Copyright © 2015 Jean-Luc Deltombe (LX3JL). All rights reserved.
//
// ----------------------------------------------------------------------------
//    This file is part of ambed.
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

#include "main.h"
#include <string.h>
#include <math.h>
#include "ctimepoint.h"
#include "cambeserver.h"
#include "cvocodecs.h"
#include "cambepacket.h"
#include "cvoicepacket.h"
#include "cstream.h"

////////////////////////////////////////////////////////////////////////////////////////
// define

// DVSI hardware expects big-endian PCM, as does the signal processor
static void PcmToBytes(const int16_t *pcm, uint8 *bytes)
{
    for (int i = 0; i < 160; i++)
    {
        bytes[i*2] = (uint8)(((uint16_t)pcm[i] >> 8) & 0xFF);
        bytes[i*2 + 1] = (uint8)((uint16_t)pcm[i] & 0xFF);
    }
}

static void BytesToPcm(const uint8 *bytes, int16_t *pcm)
{
    for (int i = 0; i < 160; i++)
    {
        pcm[i] = (int16_t)((bytes[i*2] << 8) | bytes[i*2 + 1]);
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// constructor

CStream::CStream()
{
    m_uiId = 0;
    m_uiPort = 0;
    m_uiCodecIn = CODEC_NONE;
    m_uiCodecOut1 = CODEC_NONE;
    m_uiCodecOut2 = CODEC_NONE;
    m_uiCodecOut3 = CODEC_NONE;
    m_uiCodecOut4 = CODEC_NONE;
    m_iActivityTimeout = g_Config.GetTuning().iStreamTimeout;
    m_bStopThread = false;
    m_pThread = NULL;
    m_VocodecChannel = NULL;
    m_EncoderChannel1 = NULL;
    m_EncoderChannel2 = NULL;
    m_pCodec2Decoder = NULL;
    m_pSignalProcessor = NULL;
    m_pImbeEncoder = NULL;
    m_pImbeDecoder = NULL;
    m_pAcelpDecoder = NULL;
    m_nAcelpReframe = 0;
    m_pCodec2Encoder = NULL;
    m_pStagedPacket = NULL;
    m_LastActivity.Now();
    m_iTotalPackets = 0;
    m_iLostPackets = 0;
    m_nImbeQueueSize = 0;
    m_nCodec2QueueSize = 0;
}

CStream::CStream(uint16 uiId, const CCallsign &Callsign, const CIp &Ip, uint8 uiCodecIn, uint8 uiCodecOut1, uint8 uiCodecOut2, uint8 uiCodecOut3, uint8 uiCodecOut4)
{
    m_uiId = uiId;
    m_Callsign = Callsign;
    m_Ip = Ip;
    m_uiPort = 0;
    m_uiCodecIn = uiCodecIn;
    m_uiCodecOut1 = uiCodecOut1;
    m_uiCodecOut2 = uiCodecOut2;
    m_uiCodecOut3 = uiCodecOut3;
    m_uiCodecOut4 = uiCodecOut4;
    m_iActivityTimeout = g_Config.GetTuning().iStreamTimeout;
    m_bStopThread = false;
    m_pThread = NULL;
    m_VocodecChannel = NULL;
    m_EncoderChannel1 = NULL;
    m_EncoderChannel2 = NULL;
    m_pCodec2Decoder = NULL;
    m_pSignalProcessor = NULL;
    m_pImbeEncoder = NULL;
    m_pImbeDecoder = NULL;
    m_pAcelpDecoder = NULL;
    m_nAcelpReframe = 0;
    m_pCodec2Encoder = NULL;
    m_LastActivity.Now();
    m_iTotalPackets = 0;
    m_iLostPackets = 0;
    m_pStagedPacket = NULL;
    m_nImbeQueueSize = 0;
    m_nCodec2QueueSize = 0;
}

////////////////////////////////////////////////////////////////////////////////////////
// destructor

CStream::~CStream()
{
    Close();
}

////////////////////////////////////////////////////////////////////////////////////////
// initialization

bool CStream::Init(uint16 uiPort)
{
    bool ok;

    // reset stop flag
    m_bStopThread = false;

    // create our socket
    ok = m_Socket.Open(g_AmbeServer.GetListenIp(), uiPort);
    if ( ok )
    {
        // Codec2 input mode: need two encoder channels + software decoder + software IMBE encoder
        if (m_uiCodecIn == CODEC_CODEC2)
        {
            // Create Codec2 software decoder
            m_pCodec2Decoder = new CCodec2(true);  // true = 3200bps mode

            // Create IMBE software encoder for P25 output
            m_pImbeEncoder = new imbe_vocoder();

            // Open two encoder channels for AMBE+ and AMBE2+ output
            m_EncoderChannel1 = g_Vocodecs.OpenEncoderChannel(m_uiCodecOut1);
            m_EncoderChannel2 = g_Vocodecs.OpenEncoderChannel(m_uiCodecOut2);

            ok = (m_EncoderChannel1 != NULL) && (m_EncoderChannel2 != NULL);

            if ( ok )
            {
                // store port
                m_uiPort = uiPort;

                m_pSignalProcessor = new CSignalProcessor(CODEC_CODEC2);

                std::cout << "Codec2 input mode: software decode -> hardware encode (AMBE+ & AMBE2+) + software encode (IMBE)" << std::endl;

                // start thread
                m_pThread = new std::thread(CStream::Thread, this);

                // init timeout system
                m_LastActivity.Now();
                m_iTotalPackets = 0;
                m_iLostPackets = 0;
            }
            else
            {
                std::cout << "Error opening stream : no suitable encoder channels available for Codec2 input" << std::endl;
                // Clean up partial allocations
                if (m_EncoderChannel1 != NULL) { m_EncoderChannel1->Close(); m_EncoderChannel1 = NULL; }
                if (m_EncoderChannel2 != NULL) { m_EncoderChannel2->Close(); m_EncoderChannel2 = NULL; }
                delete m_pCodec2Decoder;
                m_pCodec2Decoder = NULL;
                delete m_pImbeEncoder;
                m_pImbeEncoder = NULL;
            }
        }
        else if (m_uiCodecIn == CODEC_IMBE)
        {
            // IMBE input mode: need two encoder channels + software IMBE decoder + software Codec2 encoder
            // Create IMBE software decoder
            m_pImbeDecoder = new imbe_vocoder();

            // Create Codec2 software encoder for 3rd output
            m_pCodec2Encoder = new CCodec2(true);  // true = 3200bps mode

            // Open two encoder channels for AMBE+ and AMBE2+ output
            m_EncoderChannel1 = g_Vocodecs.OpenEncoderChannel(m_uiCodecOut1);
            m_EncoderChannel2 = g_Vocodecs.OpenEncoderChannel(m_uiCodecOut2);

            ok = (m_EncoderChannel1 != NULL) && (m_EncoderChannel2 != NULL);

            if ( ok )
            {
                // store port
                m_uiPort = uiPort;

                m_pSignalProcessor = new CSignalProcessor(CODEC_IMBE);

                std::cout << "IMBE input mode: software decode -> hardware encode (AMBE+ & AMBE2+) + software encode (Codec2)" << std::endl;
                std::cout << "  Encoder ch1 (D-Star): in=" << m_EncoderChannel1->GetChannelIn()
                          << " out=" << m_EncoderChannel1->GetChannelOut()
                          << " codecOut=" << (int)m_EncoderChannel1->GetCodecOut() << std::endl;
                std::cout << "  Encoder ch2 (DMR):    in=" << m_EncoderChannel2->GetChannelIn()
                          << " out=" << m_EncoderChannel2->GetChannelOut()
                          << " codecOut=" << (int)m_EncoderChannel2->GetCodecOut() << std::endl;

                // start thread
                m_pThread = new std::thread(CStream::Thread, this);

                // init timeout system
                m_LastActivity.Now();
                m_iTotalPackets = 0;
                m_iLostPackets = 0;
            }
            else
            {
                std::cout << "Error opening stream : no suitable encoder channels available for IMBE input" << std::endl;
                // Clean up partial allocations
                if (m_EncoderChannel1 != NULL) { m_EncoderChannel1->Close(); m_EncoderChannel1 = NULL; }
                if (m_EncoderChannel2 != NULL) { m_EncoderChannel2->Close(); m_EncoderChannel2 = NULL; }
                delete m_pImbeDecoder;
                m_pImbeDecoder = NULL;
    m_pAcelpDecoder = NULL;
    m_nAcelpReframe = 0;
                delete m_pCodec2Encoder;
                m_pCodec2Encoder = NULL;
            }
        }
        else if (m_uiCodecIn == CODEC_ACELP)
        {
            // ACELP (TETRA/Brew) input mode: software ETSI decode -> PCM ->
            // hardware encode (AMBE+ & AMBE2+). Mirrors the IMBE path; the ETSI
            // codec is 30ms/240-sample, reframed to 20ms/160 for the encoders.
            m_pAcelpDecoder = new CAcelpCodec();
            m_pAcelpDecoder->InitDecoder();
            m_nAcelpReframe = 0;

            m_EncoderChannel1 = g_Vocodecs.OpenEncoderChannel(m_uiCodecOut1);
            m_EncoderChannel2 = g_Vocodecs.OpenEncoderChannel(m_uiCodecOut2);

            ok = (m_EncoderChannel1 != NULL) && (m_EncoderChannel2 != NULL);

            if ( ok )
            {
                m_uiPort = uiPort;
                m_pSignalProcessor = new CSignalProcessor(CODEC_ACELP);

                std::cout << "ACELP input mode: software decode (ETSI TETRA) -> hardware encode (AMBE+ & AMBE2+)" << std::endl;
                std::cout << "  Encoder ch1 (D-Star): in=" << m_EncoderChannel1->GetChannelIn()
                          << " out=" << m_EncoderChannel1->GetChannelOut()
                          << " codecOut=" << (int)m_EncoderChannel1->GetCodecOut() << std::endl;
                std::cout << "  Encoder ch2 (DMR):    in=" << m_EncoderChannel2->GetChannelIn()
                          << " out=" << m_EncoderChannel2->GetChannelOut()
                          << " codecOut=" << (int)m_EncoderChannel2->GetCodecOut() << std::endl;

                m_pThread = new std::thread(CStream::Thread, this);
                m_LastActivity.Now();
                m_iTotalPackets = 0;
                m_iLostPackets = 0;
            }
            else
            {
                std::cout << "Error opening stream : no suitable encoder channels available for ACELP input" << std::endl;
                if (m_EncoderChannel1 != NULL) { m_EncoderChannel1->Close(); m_EncoderChannel1 = NULL; }
                if (m_EncoderChannel2 != NULL) { m_EncoderChannel2->Close(); m_EncoderChannel2 = NULL; }
                delete m_pAcelpDecoder;
                m_pAcelpDecoder = NULL;
            }
        }
        else
        {
            // Normal AMBE input mode: open a VocodecChannel for hardware transcoding
            ok &= ((m_VocodecChannel = g_Vocodecs.OpenChannel(m_uiCodecIn, m_uiCodecOut1)) != NULL);

            if ( ok )
            {
                // store port
                m_uiPort = uiPort;

                // Enable Codec2 encoding if second output is Codec2
                if (m_uiCodecOut2 == CODEC_CODEC2)
                {
                    m_VocodecChannel->EnableCodec2(true);
                    std::cout << "Codec2 software encoding enabled for stream" << std::endl;
                }

                // Enable IMBE encoding if third output is IMBE
                if (m_uiCodecOut3 == CODEC_IMBE)
                {
                    m_VocodecChannel->EnableImbe(true);
                    std::cout << "IMBE software encoding enabled for stream" << std::endl;
                }

                // Enable TETRA ACELP encoding if ACELP is the third or fourth output
                if (WantsAcelp())
                {
                    m_VocodecChannel->EnableAcelp(true);
                    std::cout << "ACELP software encoding enabled for stream" << std::endl;
                }

                // start thread
                m_pThread = new std::thread(CStream::Thread, this);

                // init timeout system
                m_LastActivity.Now();
                m_iTotalPackets = 0;
                m_iLostPackets = 0;
            }
            else
            {
                std::cout << "Error opening stream : no suitable channel available" << std::endl;
            }
        }

        // if init failed after socket was opened, close the socket
        if ( !ok )
        {
            m_Socket.Close();
        }
    }
    else
    {
        std::cout << "Error opening socket on port UDP" << uiPort << " on ip " << g_AmbeServer.GetListenIp() << std::endl;
    }

    // done
    return ok;
}

void CStream::Close(void)
{
    // Idempotent: if thread already stopped, Close() was already called
    if ( m_pThread == NULL )
        return;

    // For IMBE/Codec2 input modes, wait for encoder queues to drain
    // This ensures packets still in DVSI hardware FIFOs get processed and sent back
    // The thread must keep running during drain to collect hardware responses
    if ( (m_uiCodecIn == CODEC_IMBE || m_uiCodecIn == CODEC_CODEC2) &&
         m_EncoderChannel1 != NULL && m_EncoderChannel2 != NULL )
    {
        const int MAX_DRAIN_MS = 500;
        const int DRAIN_POLL_MS = 10;
        const int HW_LATENCY_MS = 100;
        int waitedMs = 0;

        // Wait for voice queues to drain (PCM waiting to be sent to hardware)
        while ( waitedMs < MAX_DRAIN_MS )
        {
            CPacketQueue *v1 = m_EncoderChannel1->GetVoiceQueue();
            bool v1e = v1->empty();
            m_EncoderChannel1->ReleaseVoiceQueue();

            CPacketQueue *v2 = m_EncoderChannel2->GetVoiceQueue();
            bool v2e = v2->empty();
            m_EncoderChannel2->ReleaseVoiceQueue();

            if ( v1e && v2e )
                break;

            std::this_thread::sleep_for(std::chrono::milliseconds(DRAIN_POLL_MS));
            waitedMs += DRAIN_POLL_MS;
        }

        // Wait for hardware latency - frames already in DVSI hardware need time to return
        std::this_thread::sleep_for(std::chrono::milliseconds(HW_LATENCY_MS));

        // Now wait for output queues to drain (encoded AMBE coming back from hardware)
        // Use atomic counters for software queue checks (thread-safe, relaxed ordering
        // is sufficient — stale reads only cause slightly over-waiting)
        waitedMs = 0;
        while ( waitedMs < MAX_DRAIN_MS )
        {
            CPacketQueue *q1 = m_EncoderChannel1->GetPacketQueueOut();
            bool q1e = q1->empty();
            m_EncoderChannel1->ReleasePacketQueueOut();

            CPacketQueue *q2 = m_EncoderChannel2->GetPacketQueueOut();
            bool q2e = q2->empty();
            m_EncoderChannel2->ReleasePacketQueueOut();

            bool swQueueEmpty;
            if (m_uiCodecIn == CODEC_CODEC2)
                swQueueEmpty = (m_nImbeQueueSize.load() == 0);
            else
                swQueueEmpty = (m_nCodec2QueueSize.load() == 0);

            if ( q1e && q2e && swQueueEmpty )
                break;

            std::this_thread::sleep_for(std::chrono::milliseconds(DRAIN_POLL_MS));
            waitedMs += DRAIN_POLL_MS;
        }
    }
    // Plain AMBE input mode (hardware-native transcoding): drain the DVSI
    // pipeline before stopping the thread and closing the channel. Without
    // this, frames still inside the hardware at close time were lost when
    // CVocodecChannel::Close → PurgeAllQueues() fired below — observable as
    // "N packets lost at stream close" / "drain stalled" warnings on the
    // xlxd side, cutting 20–40ms off the tail of the audio.
    //
    // Symmetric with the IMBE/Codec2 drain above but sized for the AMBE
    // hardware path: no intermediate PCM voice queue (the VocodecChannel's
    // PacketQueueIn feeds the USB pump thread directly), HW latency
    // observed in the 15–65ms range so the 100ms cap has comfortable
    // headroom. Phase 3 also waits on m_pStagedPacket because AMBE streams
    // with secondary Codec2/IMBE outputs (M17/P25 cross-mode listeners)
    // stage the hardware packet in Task() while the software encoder
    // catches up — we must not stop the thread until that last packet
    // has been sent.
    else if ( m_VocodecChannel != NULL )
    {
        const int MAX_DRAIN_MS    = 500;
        const int DRAIN_POLL_MS   = 10;
        const int HW_LATENCY_MS   = 100;
        int waitedMs = 0;

        // Phase 1: wait for the packet-in queue (packets xlxd sent that
        // the USB pump hasn't yet handed to the DVSI hardware) to drain.
        // The pump thread is an independent consumer of this queue; the
        // Task thread only writes to it.
        while ( waitedMs < MAX_DRAIN_MS )
        {
            CPacketQueue *qIn = m_VocodecChannel->GetPacketQueueIn();
            bool empty = qIn->empty();
            m_VocodecChannel->ReleasePacketQueueIn();
            if ( empty ) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(DRAIN_POLL_MS));
            waitedMs += DRAIN_POLL_MS;
        }

        // Phase 2: hard sleep for DVSI DSP latency. Frames already inside
        // the hardware pipeline need wall-clock time to emerge — we cannot
        // poll our way out of this, the hardware is asynchronous.
        std::this_thread::sleep_for(std::chrono::milliseconds(HW_LATENCY_MS));

        // Phase 3: wait for the packet-out queue (transcoded AMBE from HW,
        // awaiting forwarding to xlxd) to drain AND for any staged packet
        // to be sent. The Task thread is still running during this wait
        // and is what pops from the queue and sends via m_Socket.SendVoice().
        waitedMs = 0;
        while ( waitedMs < MAX_DRAIN_MS )
        {
            CPacketQueue *qOut = m_VocodecChannel->GetPacketQueueOut();
            bool empty = qOut->empty();
            m_VocodecChannel->ReleasePacketQueueOut();
            if ( empty && (m_pStagedPacket == NULL) ) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(DRAIN_POLL_MS));
            waitedMs += DRAIN_POLL_MS;
        }
    }

    // Stop thread — must complete before any pointer nulling below
    m_bStopThread = true;
    m_pThread->join();
    delete m_pThread;
    m_pThread = NULL;

    // Close socket
    m_Socket.Close();

    // Capture PID-FIFO desync drop counts BEFORE closing the channels —
    // CVocodecChannel::Close calls PurgeAllQueues which resets the
    // counters. We want to report the values that accumulated during
    // this stream's lifetime, not 0.
    uint32 totalOrphanDrops = 0;
    uint32 totalOverflowDrops = 0;
    if ( m_VocodecChannel != NULL )
    {
        totalOrphanDrops += m_VocodecChannel->GetPidFifoOrphanDrops();
        totalOverflowDrops += m_VocodecChannel->GetPidFifoOverflowDrops();
    }
    if ( m_EncoderChannel1 != NULL )
    {
        totalOrphanDrops += m_EncoderChannel1->GetPidFifoOrphanDrops();
        totalOverflowDrops += m_EncoderChannel1->GetPidFifoOverflowDrops();
    }
    if ( m_EncoderChannel2 != NULL )
    {
        totalOrphanDrops += m_EncoderChannel2->GetPidFifoOrphanDrops();
        totalOverflowDrops += m_EncoderChannel2->GetPidFifoOverflowDrops();
    }

    // Tuning report, the thread has stopped and the channel is still open
    std::string callsign = (const char *)m_Callsign;
    if ( m_pSignalProcessor != NULL )
    {
        m_pSignalProcessor->Report(m_uiId, callsign);
    }
    if ( m_VocodecChannel != NULL )
    {
        m_VocodecChannel->ReportSignal(m_uiId, callsign);
    }

    // Close and null vocodec channels
    if ( m_VocodecChannel != NULL )
    {
        m_VocodecChannel->EnableCodec2(false);
        m_VocodecChannel->EnableImbe(false);
        m_VocodecChannel->EnableAcelp(false);
        m_VocodecChannel->Close();
        m_VocodecChannel = NULL;
    }
    if ( m_EncoderChannel1 != NULL ) { m_EncoderChannel1->Close(); m_EncoderChannel1 = NULL; }
    if ( m_EncoderChannel2 != NULL ) { m_EncoderChannel2->Close(); m_EncoderChannel2 = NULL; }

    // Delete and null software objects
    if ( m_pCodec2Decoder != NULL ) { delete m_pCodec2Decoder; m_pCodec2Decoder = NULL; }
    if ( m_pSignalProcessor != NULL ) { delete m_pSignalProcessor; m_pSignalProcessor = NULL; }
    if ( m_pImbeEncoder != NULL ) { delete m_pImbeEncoder; m_pImbeEncoder = NULL; }
    if ( m_pImbeDecoder != NULL ) { delete m_pImbeDecoder; m_pImbeDecoder = NULL; }
    if ( m_pCodec2Encoder != NULL ) { delete m_pCodec2Encoder; m_pCodec2Encoder = NULL; }

    // Delete staged packet if still pending
    if ( m_pStagedPacket != NULL )
    {
        delete m_pStagedPacket;
        m_pStagedPacket = NULL;
    }

    // Clear software queues and reset counters
    while ( !m_ImbeQueue.empty() ) m_ImbeQueue.pop();
    while ( !m_Codec2Queue.empty() ) m_Codec2Queue.pop();
    m_nImbeQueueSize = 0;
    m_nCodec2QueueSize = 0;

    // Report
    std::cout << m_iLostPackets << " of " << m_iTotalPackets << " packets lost" << std::endl;

    // PID-FIFO desync summary. Only logged when non-zero — healthy
    // deployments produce nothing (avoids log spam). Real-time
    // first-occurrence warnings are emitted from PushPid/PopPid in
    // CVocodecChannel; this is the per-stream cumulative summary.
    if ( totalOrphanDrops > 0 || totalOverflowDrops > 0 )
    {
        std::cout << "PID FIFO desync summary: "
                  << totalOrphanDrops << " orphan drops, "
                  << totalOverflowDrops << " overflow drops"
                  << std::endl;
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// thread

void CStream::Thread(CStream *This)
{
    while ( !This->m_bStopThread )
    {
        This->Task();
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// task

void CStream::Task(void)
{
    // Route to appropriate task handler based on input codec
    if (m_uiCodecIn == CODEC_CODEC2)
    {
        TaskCodec2Input();
    }
    else if (m_uiCodecIn == CODEC_IMBE)
    {
        TaskImbeInput();
    }
    else if (m_uiCodecIn == CODEC_ACELP)
    {
        TaskAcelpInput();
    }
    else
    {
        // Normal AMBE input mode
        CBuffer     Buffer;
        CIp         Ip;
        uint8       uiPid;
        uint8       Ambe[AMBE_FRAME_SIZE];
        uint8       Codec2[CODEC2_FRAME_SIZE];
        uint8       Imbe[IMBE_FRAME_SIZE];
        CAmbePacket *packet;
        CPacketQueue *queue;

        // anything coming in from codec client ?
        if ( (m_Socket.Receive(&Buffer, &Ip, 1) != -1) && IsFromClient(Ip) )
        {
            // crack packet
            if ( IsValidDvFramePacket(Buffer, &uiPid, Ambe) )
            {
                // transcode AMBE here
                m_LastActivity.Now();
                m_iTotalPackets++;

                // post packet to VocoderChannel
                packet = new CAmbePacket(uiPid, m_uiCodecIn, Ambe);
                queue = m_VocodecChannel->GetPacketQueueIn();
                queue->push(packet);
                m_VocodecChannel->ReleasePacketQueueIn();
            }
        }

        // Check if we have a staged packet waiting for software codecs
        if ( m_pStagedPacket != NULL )
        {
            bool codec2Ready = (m_uiCodecOut2 != CODEC_CODEC2) || m_VocodecChannel->HasCodec2Data();
            bool imbeReady   = (m_uiCodecOut3 != CODEC_IMBE)   || m_VocodecChannel->HasImbeData();
            bool acelpReady  = !WantsAcelp() || m_VocodecChannel->HasAcelpData();

            if ( codec2Ready && imbeReady && acelpReady )
            {
                // software codecs caught up — get the data and send
                ::memset(Codec2, 0, CODEC2_FRAME_SIZE);
                ::memset(Imbe, 0, IMBE_FRAME_SIZE);
                if (m_uiCodecOut2 == CODEC_CODEC2)
                    m_VocodecChannel->GetCodec2Data(Codec2);
                if (m_uiCodecOut3 == CODEC_IMBE)
                    m_VocodecChannel->GetImbeData(Imbe);

                EncodeDvFramePacket(&Buffer, m_pStagedPacket->GetPid(), m_pStagedPacket->GetAmbe(), Codec2, Imbe);
                m_Socket.SendVoice(Buffer, m_Ip, m_uiPort);
                delete m_pStagedPacket;
                m_pStagedPacket = NULL;
            }
            else if ( m_StagedPacketTime.DurationSinceNow() > 1.0 )
            {
                // software encoder stalled — drop after 1s to avoid blocking
                m_iLostPackets++;
                delete m_pStagedPacket;
                m_pStagedPacket = NULL;
            }
        }

        // Pop from hardware output queue only if no packet is staged
        if ( m_pStagedPacket == NULL )
        {
            queue = m_VocodecChannel->GetPacketQueueOut();
            while ( !queue->empty() )
            {
                packet = (CAmbePacket *)queue->front();
                queue->pop();

                // check if software codecs are ready (peek, don't consume)
                bool codec2Ready = (m_uiCodecOut2 != CODEC_CODEC2) || m_VocodecChannel->HasCodec2Data();
                bool imbeReady   = (m_uiCodecOut3 != CODEC_IMBE)   || m_VocodecChannel->HasImbeData();
                bool acelpReady  = !WantsAcelp() || m_VocodecChannel->HasAcelpData();

                if ( codec2Ready && imbeReady && acelpReady )
                {
                    // all codecs ready — get the data and send immediately
                    ::memset(Codec2, 0, CODEC2_FRAME_SIZE);
                    ::memset(Imbe, 0, IMBE_FRAME_SIZE);
                    if (m_uiCodecOut2 == CODEC_CODEC2)
                        m_VocodecChannel->GetCodec2Data(Codec2);
                    if (m_uiCodecOut3 == CODEC_IMBE)
                        m_VocodecChannel->GetImbeData(Imbe);

                    EncodeDvFramePacket(&Buffer, packet->GetPid(), packet->GetAmbe(), Codec2, Imbe);
                    m_Socket.SendVoice(Buffer, m_Ip, m_uiPort);
                    delete packet;
                }
                else
                {
                    // software codecs not ready — stage this packet and stop popping
                    m_pStagedPacket = packet;
                    m_StagedPacketTime.Now();
                    break;
                }
            }
            m_VocodecChannel->ReleasePacketQueueOut();
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// Codec2 input handling

void CStream::TaskCodec2Input(void)
{
    CBuffer     Buffer;
    CIp         Ip;
    uint8       uiPid;
    uint8       Codec2Data[CODEC2_FRAME_SIZE];
    int16_t     pcmAudio[160];  // 160 samples = 20ms at 8kHz
    uint8       ImbeData[IMBE_FRAME_SIZE];

    // anything coming in from codec client ?
    if ( (m_Socket.Receive(&Buffer, &Ip, 1) != -1) && IsFromClient(Ip) )
    {
        // crack Codec2 packet
        if ( IsValidCodec2FramePacket(Buffer, &uiPid, Codec2Data) )
        {
            m_LastActivity.Now();
            m_iTotalPackets++;

            // Software decode Codec2 to PCM
            m_pCodec2Decoder->codec2_decode(pcmAudio, Codec2Data);

            // Big-endian PCM through the decode gain, filter and AGC
            uint8 pcmBytes[320];
            PcmToBytes(pcmAudio, pcmBytes);
            m_pSignalProcessor->Process(pcmBytes, 320);

            // Software encode PCM to IMBE for P25 output (3rd codec)
            uint8 pcmForImbe[320];
            ::memcpy(pcmForImbe, pcmBytes, 320);
            m_pSignalProcessor->ProcessOutput(CODEC_IMBE, pcmForImbe, 320);
            BytesToPcm(pcmForImbe, pcmAudio);
            m_pImbeEncoder->encode_4400(pcmAudio, ImbeData);

            // Queue the IMBE data for later retrieval when hardware encoders return
            // Drop oldest if queue exceeds max depth (hardware stall protection)
            if ( m_ImbeQueue.size() >= SOFTWARE_QUEUE_MAX_DEPTH )
            {
                m_ImbeQueue.pop();
                m_nImbeQueueSize--;
            }
            std::vector<uint8> imbeVec(ImbeData, ImbeData + IMBE_FRAME_SIZE);
            m_ImbeQueue.push(imbeVec);
            m_nImbeQueueSize++;

            // PID-preservation: push the input packet's PID into both
            // encoder channels' FIFOs so the matching pops in the USB
            // interface (when the AMBE responses arrive from hardware)
            // can re-attach the correct PID to the output packets. The
            // response builder below uses packet1->GetPid() for the
            // outbound response, so channel 1's pid is the one that
            // matters; channel 2's is pushed for symmetry / future-
            // proofing in case any future code path reads packet2's pid.
            m_EncoderChannel1->PushPid(uiPid);
            m_EncoderChannel2->PushPid(uiPid);

            // Push to the encoder channels (AMBE+ and AMBE2+)
            PushEncoderPcm(m_EncoderChannel1, m_uiCodecOut1, pcmBytes);
            PushEncoderPcm(m_EncoderChannel2, m_uiCodecOut2, pcmBytes);
        }
    }

    // Check for encoded output from both hardware channels and IMBE queue
    // We need output from all three before we can send a response
    // Each queue lock is acquired and released independently to prevent ABBA deadlock
    // TOCTOU safety: only this thread pops from these queues; USB threads only push
    bool ready;
    do {
        ready = false;

        bool q1has, q2has;
        {
            CPacketQueue *q = m_EncoderChannel1->GetPacketQueueOut();
            q1has = !q->empty();
            m_EncoderChannel1->ReleasePacketQueueOut();
        }
        {
            CPacketQueue *q = m_EncoderChannel2->GetPacketQueueOut();
            q2has = !q->empty();
            m_EncoderChannel2->ReleasePacketQueueOut();
        }

        if ( q1has && q2has && !m_ImbeQueue.empty() )
        {
            CAmbePacket *packet1;
            {
                CPacketQueue *q = m_EncoderChannel1->GetPacketQueueOut();
                packet1 = (CAmbePacket *)q->front();
                q->pop();
                m_EncoderChannel1->ReleasePacketQueueOut();
            }
            CAmbePacket *packet2;
            {
                CPacketQueue *q = m_EncoderChannel2->GetPacketQueueOut();
                packet2 = (CAmbePacket *)q->front();
                q->pop();
                m_EncoderChannel2->ReleasePacketQueueOut();
            }

            std::vector<uint8> imbeData = m_ImbeQueue.front();
            m_ImbeQueue.pop();
            m_nImbeQueueSize--;

            Buffer.clear();
            Buffer.Append((uint8)m_uiCodecOut1);
            Buffer.Append((uint8)packet1->GetPid());
            Buffer.Append(packet1->GetAmbe(), AMBE_FRAME_SIZE);
            Buffer.Append((uint8)m_uiCodecOut2);
            Buffer.Append(packet2->GetAmbe(), AMBE_FRAME_SIZE);
            Buffer.Append((uint8)m_uiCodecOut3);
            Buffer.Append(imbeData.data(), IMBE_FRAME_SIZE);

            m_Socket.SendVoice(Buffer, m_Ip, m_uiPort);

            delete packet1;
            delete packet2;
            ready = true;
        }
    } while (ready);
}

////////////////////////////////////////////////////////////////////////////////////////
// Codec2 and IMBE input: PCM to the hardware encoders

void CStream::PushEncoderPcm(CVocodecChannel *Channel, uint8 uiCodecOut, const uint8 *pcmBytes)
{
    // One copy for each encoder, each at its own level
    uint8 pcm[320];
    ::memcpy(pcm, pcmBytes, 320);
    m_pSignalProcessor->ProcessOutput(uiCodecOut, pcm, 320);

    CVoicePacket *voicePacket = new CVoicePacket(pcm, 320);
    voicePacket->SetChannel(Channel->GetChannelOut());

    CPacketQueue *queue = Channel->GetVoiceQueue();
    queue->push(voicePacket);
    Channel->ReleaseVoiceQueue();
}

////////////////////////////////////////////////////////////////////////////////////////
// IMBE input handling

void CStream::TaskImbeInput(void)
{
    CBuffer     Buffer;
    CIp         Ip;
    uint8       uiPid;
    uint8       ImbeData[IMBE_FRAME_SIZE];
    int16_t     pcmAudio[160];  // 160 samples = 20ms at 8kHz
    uint8       Codec2Data[CODEC2_FRAME_SIZE];

    // anything coming in from codec client ?
    if ( (m_Socket.Receive(&Buffer, &Ip, 1) != -1) && IsFromClient(Ip) )
    {
        // crack IMBE packet
        if ( IsValidImbeFramePacket(Buffer, &uiPid, ImbeData) )
        {
            m_LastActivity.Now();
            m_iTotalPackets++;

            // Software decode IMBE to PCM
            // imbe_vocoder::decode_4400(int16_t *snd, uint8_t *imbe)
            m_pImbeDecoder->decode_4400(pcmAudio, ImbeData);

            // Big-endian PCM through the decode gain, filter and AGC
            uint8 pcmBytes[320];
            PcmToBytes(pcmAudio, pcmBytes);
            m_pSignalProcessor->Process(pcmBytes, 320);

            // Software encode PCM to Codec2 for M17 output (3rd codec)
            uint8 pcmForCodec2[320];
            ::memcpy(pcmForCodec2, pcmBytes, 320);
            m_pSignalProcessor->ProcessOutput(CODEC_CODEC2, pcmForCodec2, 320);
            BytesToPcm(pcmForCodec2, pcmAudio);
            m_pCodec2Encoder->codec2_encode(Codec2Data, pcmAudio);

            // Queue the Codec2 data for later retrieval when hardware encoders return
            // Drop oldest if queue exceeds max depth (hardware stall protection)
            if ( m_Codec2Queue.size() >= SOFTWARE_QUEUE_MAX_DEPTH )
            {
                m_Codec2Queue.pop();
                m_nCodec2QueueSize--;
            }
            std::vector<uint8> c2vec(Codec2Data, Codec2Data + CODEC2_FRAME_SIZE);
            m_Codec2Queue.push(c2vec);
            m_nCodec2QueueSize++;

            // PID-preservation: push the input packet's PID into both
            // encoder channels' FIFOs so the matching pops in the USB
            // interface (when the AMBE responses arrive from hardware)
            // can re-attach the correct PID. Same rationale as
            // TaskCodec2Input above.
            m_EncoderChannel1->PushPid(uiPid);
            m_EncoderChannel2->PushPid(uiPid);

            // Push to the encoder channels (AMBE+ and AMBE2+)
            PushEncoderPcm(m_EncoderChannel1, m_uiCodecOut1, pcmBytes);
            PushEncoderPcm(m_EncoderChannel2, m_uiCodecOut2, pcmBytes);
        }
    }

    // Check for encoded output from both hardware channels and Codec2 queue
    // Each queue lock is acquired and released independently to prevent ABBA deadlock
    // TOCTOU safety: only this thread pops from these queues; USB threads only push
    bool ready;
    do {
        ready = false;

        bool q1has, q2has;
        {
            CPacketQueue *q = m_EncoderChannel1->GetPacketQueueOut();
            q1has = !q->empty();
            m_EncoderChannel1->ReleasePacketQueueOut();
        }
        {
            CPacketQueue *q = m_EncoderChannel2->GetPacketQueueOut();
            q2has = !q->empty();
            m_EncoderChannel2->ReleasePacketQueueOut();
        }

        if ( q1has && q2has && !m_Codec2Queue.empty() )
        {
            CAmbePacket *packet1;
            {
                CPacketQueue *q = m_EncoderChannel1->GetPacketQueueOut();
                packet1 = (CAmbePacket *)q->front();
                q->pop();
                m_EncoderChannel1->ReleasePacketQueueOut();
            }
            CAmbePacket *packet2;
            {
                CPacketQueue *q = m_EncoderChannel2->GetPacketQueueOut();
                packet2 = (CAmbePacket *)q->front();
                q->pop();
                m_EncoderChannel2->ReleasePacketQueueOut();
            }

            std::vector<uint8> c2data = m_Codec2Queue.front();
            m_Codec2Queue.pop();
            m_nCodec2QueueSize--;

            Buffer.clear();
            Buffer.Append((uint8)m_uiCodecOut1);
            Buffer.Append((uint8)packet1->GetPid());
            Buffer.Append(packet1->GetAmbe(), AMBE_FRAME_SIZE);
            Buffer.Append((uint8)m_uiCodecOut2);
            Buffer.Append(packet2->GetAmbe(), AMBE_FRAME_SIZE);
            Buffer.Append((uint8)m_uiCodecOut3);
            Buffer.Append(c2data.data(), CODEC2_FRAME_SIZE);

            m_Socket.SendVoice(Buffer, m_Ip, m_uiPort);

            delete packet1;
            delete packet2;
            ready = true;
        }
    } while (ready);
}

////////////////////////////////////////////////////////////////////////////////////////
// ACELP (TETRA/Brew) input: software ETSI decode -> PCM -> hardware AMBE encode.
// The ETSI codec emits 240-sample (30ms) frames; the encoder path consumes
// 160-sample (20ms) frames, so decoded PCM is buffered and re-emitted in 160s.

void CStream::TaskAcelpInput(void)
{
    CBuffer     Buffer;
    CIp         Ip;
    uint8       uiPid;
    uint8       packed[ACELP_PACKED_BYTES];
    uint8_t     coded[ACELP_CODED_BYTES];
    int16_t     pcm240[ACELP_PCM_FRAME];

    // anything coming in from the Brew/TETRA client ?
    if ( (m_Socket.Receive(&Buffer, &Ip, 1) != -1) && IsFromClient(Ip) )
    {
        if ( IsValidAcelpFramePacket(Buffer, &uiPid, packed) )
        {
            m_LastActivity.Now();
            m_iTotalPackets++;


            // 35 packed bytes carry 2 x 137-bit ACELP frames, MSB-first.
            // Extract each 137-bit subframe into an 18-byte packed buffer
            // (MSB-first, as the outerplane tetra_decode expects) and decode
            // to 240 PCM. The codec reads the 137 bits + an internal BFI flag.
            for ( int f = 0; f < ACELP_FRAMES_IN; f++ )
            {
                const int bitoff = f * 137;
                ::memset(coded, 0, ACELP_CODED_BYTES);
                for ( int i = 0; i < 137; i++ )
                {
                    const int sb = bitoff + i;               // source bit in 'packed'
                    int bit = (packed[sb >> 3] >> (7 - (sb & 7))) & 0x01;
                    coded[i >> 3] |= (uint8_t)(bit << (7 - (i & 7)));  // MSB-first into coded
                }

                m_pAcelpDecoder->DecodeCoded(coded, pcm240, 0);

                if ( m_nAcelpReframe + ACELP_PCM_FRAME <= (int)(sizeof(m_AcelpReframe)/sizeof(int16_t)) )
                {
                    ::memcpy(&m_AcelpReframe[m_nAcelpReframe], pcm240, ACELP_PCM_FRAME * sizeof(int16_t));
                    m_nAcelpReframe += ACELP_PCM_FRAME;
                }
            }

            // emit as many 160-sample frames as are now buffered.
            // One Brew message = 2 ACELP frames = 480 PCM = 3 x 160-frame
            // AMBE outputs. xlxd pre-registers 3 sequential PIDs per
            // message (sendPid, +1, +2); stamp the 3 outputs to match so
            // each lands in its own jitter slot instead of colliding.
            uint8 outPid = uiPid;
            while ( m_nAcelpReframe >= 160 )
            {
                int16_t pcm160[160];
                ::memcpy(pcm160, m_AcelpReframe, 160 * sizeof(int16_t));
                // shift the remainder down
                m_nAcelpReframe -= 160;
                ::memmove(m_AcelpReframe, &m_AcelpReframe[160], m_nAcelpReframe * sizeof(int16_t));

                // PCM -> big-endian bytes, through decode gain/filter/AGC
                uint8 pcmBytes[320];
                PcmToBytes(pcm160, pcmBytes);
                m_pSignalProcessor->Process(pcmBytes, 320);

                // PID preservation into both encoder FIFOs (sequential)
                m_EncoderChannel1->PushPid(outPid);
                m_EncoderChannel2->PushPid(outPid);
                outPid++;

                // push PCM to the two hardware AMBE encoder channels
                PushEncoderPcm(m_EncoderChannel1, m_uiCodecOut1, pcmBytes);
                PushEncoderPcm(m_EncoderChannel2, m_uiCodecOut2, pcmBytes);
            }
        }
    }

    // collect encoded AMBE from both hardware channels and emit
    bool ready;
    do {
        ready = false;
        bool q1has, q2has;
        {
            CPacketQueue *q = m_EncoderChannel1->GetPacketQueueOut();
            q1has = !q->empty();
            m_EncoderChannel1->ReleasePacketQueueOut();
        }
        {
            CPacketQueue *q = m_EncoderChannel2->GetPacketQueueOut();
            q2has = !q->empty();
            m_EncoderChannel2->ReleasePacketQueueOut();
        }
        if ( q1has && q2has )
        {
            CAmbePacket *packet1;
            {
                CPacketQueue *q = m_EncoderChannel1->GetPacketQueueOut();
                packet1 = (CAmbePacket *)q->front(); q->pop();
                m_EncoderChannel1->ReleasePacketQueueOut();
            }
            CAmbePacket *packet2;
            {
                CPacketQueue *q = m_EncoderChannel2->GetPacketQueueOut();
                packet2 = (CAmbePacket *)q->front(); q->pop();
                m_EncoderChannel2->ReleasePacketQueueOut();
            }

            // Build the response manually (like the IMBE path): BOTH hardware
            // AMBE frames must go out in their own slots. The old call routed
            // only ch2's AMBE through EncodeDvFramePacket and DISCARDED ch1's,
            // which produced garbage on both modes. Layout = C2IN_3CODEC
            // (codec1+pid+ambe1(9)+codec2+ambe2(9)+codec3+imbe(11)=33 bytes),
            // matching xlxd's ACELP-input response parser.
            // out1 (ch1) and out2 (ch2) are the two hardware AMBE outputs;
            // out3 (IMBE/P25) is not encoded on the ACELP path -> zero-filled.
            uint8 Imbe[IMBE_FRAME_SIZE]; ::memset(Imbe, 0, IMBE_FRAME_SIZE);
            Buffer.clear();
            Buffer.Append((uint8)m_uiCodecOut1);
            Buffer.Append((uint8)packet1->GetPid());
            Buffer.Append(packet1->GetAmbe(), AMBE_FRAME_SIZE);
            Buffer.Append((uint8)m_uiCodecOut2);
            Buffer.Append(packet2->GetAmbe(), AMBE_FRAME_SIZE);
            Buffer.Append((uint8)m_uiCodecOut3);
            Buffer.Append(Imbe, IMBE_FRAME_SIZE);
            m_Socket.SendVoice(Buffer, m_Ip, m_uiPort);

            delete packet1;
            delete packet2;
            ready = true;
        }
    } while (ready);
}

bool CStream::IsValidAcelpFramePacket(const CBuffer &Buffer, uint8 *pid, uint8 *packed)
{
    // Wire format from xlxd (matches the other codecs via EncodeAmbePacket):
    //   [codec(1)] [pid(1)] [35 bytes: 2 x 137-bit ACELP frames packed MSB-first].
    const int kBytes = 2 + ACELP_PACKED_BYTES;
    if ( (int)Buffer.size() < kBytes ) return false;
    const uint8 *d = Buffer.data();
    if ( d[0] != CODEC_ACELP ) return false;
    *pid = d[1];
    ::memcpy(packed, d + 2, ACELP_PACKED_BYTES);
    return true;
}

////////////////////////////////////////////////////////////////////////////////////////
// packet decoding helpers

bool CStream::IsValidDvFramePacket(const CBuffer &Buffer, uint8 *pid, uint8 *ambe)
{
    bool valid = false;

    if ( Buffer.size() == 11 )
    {
        uint8 codec = Buffer.data()[0];
        *pid = Buffer.data()[1];
        ::memcpy(ambe, &(Buffer.data()[2]), 9);
        valid = (codec == GetCodecIn());
    }

    return valid;
}

bool CStream::IsValidCodec2FramePacket(const CBuffer &Buffer, uint8 *pid, uint8 *codec2)
{
    bool valid = false;

    // Codec2 packet format: codec(1) + pid(1) + codec2_data(8) = 10 bytes
    if ( Buffer.size() == 10 )
    {
        uint8 codec = Buffer.data()[0];
        *pid = Buffer.data()[1];
        ::memcpy(codec2, &(Buffer.data()[2]), CODEC2_FRAME_SIZE);
        valid = (codec == CODEC_CODEC2);
    }

    return valid;
}

bool CStream::IsValidImbeFramePacket(const CBuffer &Buffer, uint8 *pid, uint8 *imbe)
{
    bool valid = false;

    // IMBE packet format: codec(1) + pid(1) + imbe_data(11) = 13 bytes
    if ( Buffer.size() == 13 )
    {
        uint8 codec = Buffer.data()[0];
        *pid = Buffer.data()[1];
        ::memcpy(imbe, &(Buffer.data()[2]), IMBE_FRAME_SIZE);
        valid = (codec == CODEC_IMBE);
    }

    return valid;
}

////////////////////////////////////////////////////////////////////////////////////////
// packet encoding helpers

void CStream::EncodeDvFramePacket(CBuffer *Buffer, uint8 Pid, uint8 *Ambe, uint8 *Codec2, uint8 *Imbe)
{
    Buffer->clear();

    // Combined response format:
    // codec1(1) + pid(1) + ambe1(9) + codec2(1) + codec2_data(8) + codec3(1) + imbe(11) = 32 bytes
    // + codec4(1) + valid(1) + acelp(35) = 69 bytes when TETRA is the fourth output
    // First output codec (AMBE+ or AMBE2+)
    Buffer->Append((uint8)GetCodecOut1());
    Buffer->Append((uint8)Pid);
    Buffer->Append(Ambe, AMBE_FRAME_SIZE);

    // Second output codec (Codec2 for M17)
    Buffer->Append((uint8)GetCodecOut2());
    Buffer->Append(Codec2, CODEC2_FRAME_SIZE);

    // Third output codec: IMBE for P25, or TETRA ACELP as a valid flag + 35
    // packed bytes (flag 0 on the 2 of every 3 frames that carry no TETRA
    // message; xlxd recognises this 57-byte layout by its size)
    Buffer->Append((uint8)GetCodecOut3());
    if ( GetCodecOut3() == CODEC_ACELP )
    {
        uint8 acelp[ACELP_OUT_BYTES];
        ::memset(acelp, 0, sizeof(acelp));
        if ( m_VocodecChannel != NULL )
        {
            m_VocodecChannel->GetAcelpData(acelp);
        }
        Buffer->Append(acelp, ACELP_OUT_BYTES);
    }
    else
    {
        Buffer->Append(Imbe, IMBE_FRAME_SIZE);
    }

    // Fourth output codec, only when asked for: TETRA ACELP beside P25 in the
    // third slot, so P25 keeps its audio while a TETRA radio is connected
    // (69-byte layout, again recognised by xlxd by its size)
    if ( GetCodecOut4() == CODEC_ACELP )
    {
        uint8 acelp[ACELP_OUT_BYTES];
        ::memset(acelp, 0, sizeof(acelp));
        if ( m_VocodecChannel != NULL )
        {
            m_VocodecChannel->GetAcelpData(acelp);
        }
        Buffer->Append((uint8)CODEC_ACELP);
        Buffer->Append(acelp, ACELP_OUT_BYTES);
    }
}

