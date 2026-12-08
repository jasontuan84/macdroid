#include "platform/H264Decoder.h"

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>

#include <QVector>

#include <cstring>

namespace {

struct Nal {
    const uint8_t *data;
    int size;
    int type() const { return size > 0 ? (data[0] & 0x1f) : -1; }
};

enum : int { NalSei = 6, NalSps = 7, NalPps = 8, NalAud = 9 };

// Splits an Annex B byte stream (00 00 01 / 00 00 00 01 start codes) into NAL units.
QVector<Nal> splitAnnexB(const QByteArray &bytes)
{
    QVector<Nal> nals;
    const auto *p = reinterpret_cast<const uint8_t *>(bytes.constData());
    const int n = int(bytes.size());
    int i = 0;
    int start = -1;
    while (i + 2 < n) {
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
            if (start >= 0) {
                int end = i;
                if (end > start && p[end - 1] == 0) // 4-byte start code
                    --end;
                if (end > start)
                    nals.append({p + start, end - start});
            }
            i += 3;
            start = i;
        } else {
            ++i;
        }
    }
    if (start >= 0 && start < n)
        nals.append({p + start, n - start});
    return nals;
}

} // namespace

struct H264Decoder::Impl {
    FrameCallback onFrame;
    QByteArray sps;
    QByteArray pps;
    CMVideoFormatDescriptionRef format = nullptr;
    VTDecompressionSessionRef session = nullptr;

    ~Impl() { destroySession(); }

    void destroySession()
    {
        if (session) {
            VTDecompressionSessionWaitForAsynchronousFrames(session);
            VTDecompressionSessionInvalidate(session);
            CFRelease(session);
            session = nullptr;
        }
        if (format) {
            CFRelease(format);
            format = nullptr;
        }
    }

    // Takes SPS/PPS from the NAL list; (re)creates the session when they change.
    bool updateParameterSets(const QVector<Nal> &nals)
    {
        QByteArray newSps = sps, newPps = pps;
        for (const Nal &nal : nals) {
            if (nal.type() == NalSps)
                newSps = QByteArray(reinterpret_cast<const char *>(nal.data), nal.size);
            else if (nal.type() == NalPps)
                newPps = QByteArray(reinterpret_cast<const char *>(nal.data), nal.size);
        }
        if (newSps.isEmpty() || newPps.isEmpty())
            return false;
        if (session && newSps == sps && newPps == pps)
            return true;
        sps = newSps;
        pps = newPps;
        return createSession();
    }

    bool createSession()
    {
        destroySession();
        const uint8_t *sets[2] = {reinterpret_cast<const uint8_t *>(sps.constData()),
                                  reinterpret_cast<const uint8_t *>(pps.constData())};
        const size_t sizes[2] = {size_t(sps.size()), size_t(pps.size())};
        OSStatus st = CMVideoFormatDescriptionCreateFromH264ParameterSets(kCFAllocatorDefault, 2, sets, sizes, 4, &format);
        if (st != noErr) {
            qWarning("H264Decoder: invalid parameter sets (%d)", int(st));
            format = nullptr;
            return false;
        }
        NSDictionary *attrs = @{
            (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
            (id)kCVPixelBufferIOSurfacePropertiesKey: @{},
        };
        NSDictionary *spec = @{
            (id)kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder: @YES,
        };
        VTDecompressionOutputCallbackRecord cb{&outputCallback, this};
        st = VTDecompressionSessionCreate(kCFAllocatorDefault, format, (__bridge CFDictionaryRef)spec,
                                          (__bridge CFDictionaryRef)attrs, &cb, &session);
        if (st != noErr) {
            qWarning("H264Decoder: VTDecompressionSessionCreate failed (%d)", int(st));
            session = nullptr;
            return false;
        }
        VTSessionSetProperty(session, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
        return true;
    }

    static void outputCallback(void *refcon, void *, OSStatus status, VTDecodeInfoFlags, CVImageBufferRef image,
                               CMTime, CMTime)
    {
        if (status == noErr && image)
            static_cast<Impl *>(refcon)->deliver(image);
    }

    void deliver(CVImageBufferRef image)
    {
        CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        const int w = int(CVPixelBufferGetWidth(image));
        const int h = int(CVPixelBufferGetHeight(image));
        const size_t stride = CVPixelBufferGetBytesPerRow(image);
        const auto *base = static_cast<const uchar *>(CVPixelBufferGetBaseAddress(image));
        QImage frame;
        if (base && w > 0 && h > 0) {
            // BGRA in memory is QImage::Format_RGB32 on little-endian (alpha ignored).
            frame = QImage(w, h, QImage::Format_RGB32);
            const size_t rowBytes = size_t(w) * 4;
            for (int y = 0; y < h; ++y)
                std::memcpy(frame.scanLine(y), base + size_t(y) * stride, rowBytes);
        }
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        if (!frame.isNull() && onFrame)
            onFrame(frame);
    }
};

H264Decoder::H264Decoder(FrameCallback onFrame)
    : d(std::make_unique<Impl>())
{
    d->onFrame = std::move(onFrame);
}

H264Decoder::~H264Decoder() = default;

void H264Decoder::setConfig(const QByteArray &annexB)
{
    d->updateParameterSets(splitAnnexB(annexB));
}

void H264Decoder::reset()
{
    d->destroySession();
    d->sps.clear();
    d->pps.clear();
}

bool H264Decoder::decode(const QByteArray &annexB)
{
    const QVector<Nal> nals = splitAnnexB(annexB);
    if (!d->updateParameterSets(nals))
        return false;

    // AVCC: every NAL unit prefixed by its 4-byte big-endian length.
    size_t total = 0;
    for (const Nal &nal : nals) {
        const int t = nal.type();
        if (t != NalSps && t != NalPps && t != NalAud)
            total += 4 + size_t(nal.size);
    }
    if (total == 0)
        return true; // parameter sets only

    auto *buf = static_cast<uint8_t *>(malloc(total));
    if (!buf)
        return false;
    uint8_t *w = buf;
    for (const Nal &nal : nals) {
        const int t = nal.type();
        if (t == NalSps || t == NalPps || t == NalAud)
            continue;
        const uint32_t len = uint32_t(nal.size);
        w[0] = uint8_t(len >> 24);
        w[1] = uint8_t(len >> 16);
        w[2] = uint8_t(len >> 8);
        w[3] = uint8_t(len);
        std::memcpy(w + 4, nal.data, nal.size);
        w += 4 + nal.size;
    }

    CMBlockBufferRef block = nullptr;
    // kCFAllocatorMalloc frees `buf` together with the block buffer.
    OSStatus st = CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, buf, total, kCFAllocatorMalloc, nullptr,
                                                     0, total, 0, &block);
    if (st != kCMBlockBufferNoErr) {
        free(buf);
        return false;
    }
    CMSampleBufferRef sample = nullptr;
    const size_t sampleSize = total;
    st = CMSampleBufferCreateReady(kCFAllocatorDefault, block, d->format, 1, 0, nullptr, 1, &sampleSize, &sample);
    CFRelease(block);
    if (st != noErr)
        return false;

    const VTDecodeFrameFlags flags = kVTDecodeFrame_EnableAsynchronousDecompression | kVTDecodeFrame_1xRealTimePlayback;
    st = VTDecompressionSessionDecodeFrame(d->session, sample, flags, nullptr, nullptr);
    CFRelease(sample);
    if (st == kVTInvalidSessionErr) {
        // Happens after the Mac sleeps: rebuild from the stored parameter sets.
        d->createSession();
        return false;
    }
    return st == noErr;
}
