#include "platform/ScreenRecorder.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QPainter>

#include <cstring>

struct ScreenRecorder::Impl {
    AVAssetWriter *writer = nil;
    AVAssetWriterInput *input = nil;
    AVAssetWriterInputPixelBufferAdaptor *adaptor = nil;
    AVAssetWriterInput *audioInput = nil;
    CMAudioFormatDescriptionRef audioFormat = nullptr;
    qint64 audioAnchorUs = -1;   // recording time of the first audio sample
    qint64 audioFrames = 0;      // audio frames written so far
    QSize canvas;
    QString path;
    QElapsedTimer clock;
    qint64 lastPtsUs = -1;
    qint64 frames = 0;

    void reset()
    {
        writer = nil;
        input = nil;
        adaptor = nil;
        audioInput = nil;
        if (audioFormat) {
            CFRelease(audioFormat);
            audioFormat = nullptr;
        }
        audioAnchorUs = -1;
        audioFrames = 0;
        lastPtsUs = -1;
        frames = 0;
    }
};

ScreenRecorder::ScreenRecorder()
    : d(std::make_unique<Impl>())
{
}

ScreenRecorder::~ScreenRecorder()
{
    // Destroyed while recording: the file cannot be finished any more.
    if (d->writer && d->writer.status == AVAssetWriterStatusWriting)
        [d->writer cancelWriting];
}

bool ScreenRecorder::isRecording() const
{
    return d->writer != nil;
}

qint64 ScreenRecorder::elapsedMs() const
{
    return d->writer ? d->clock.elapsed() : 0;
}

QString ScreenRecorder::path() const
{
    return d->path;
}

bool ScreenRecorder::start(const QString &path, QSize canvas, bool withAudio, QString *error)
{
    if (d->writer)
        return false;
    // H.264 needs even dimensions.
    canvas = QSize(canvas.width() & ~1, canvas.height() & ~1);
    if (canvas.isEmpty()) {
        if (error)
            *error = QStringLiteral("invalid video size");
        return false;
    }
    QFile::remove(path);
    @autoreleasepool {
        NSError *err = nil;
        NSURL *url = [NSURL fileURLWithPath:path.toNSString()];
        AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeMPEG4 error:&err];
        if (!writer) {
            if (error)
                *error = QString::fromNSString(err.localizedDescription);
            return false;
        }
        const double pixels = double(canvas.width()) * canvas.height();
        // ~0.07 bit per pixel at 60 fps, between 4 and 20 Mbit/s.
        const NSInteger bitRate = NSInteger(qBound(4.0e6, pixels * 60 * 0.07, 20.0e6));
        NSDictionary *settings = @{
            AVVideoCodecKey: AVVideoCodecTypeH264,
            AVVideoWidthKey: @(canvas.width()),
            AVVideoHeightKey: @(canvas.height()),
            AVVideoCompressionPropertiesKey: @{
                AVVideoAverageBitRateKey: @(bitRate),
                AVVideoExpectedSourceFrameRateKey: @60,
                AVVideoMaxKeyFrameIntervalKey: @120,
                AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
            },
        };
        AVAssetWriterInput *input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
                                                                      outputSettings:settings];
        input.expectsMediaDataInRealTime = YES;
        NSDictionary *pbAttrs = @{
            (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
            (id)kCVPixelBufferWidthKey: @(canvas.width()),
            (id)kCVPixelBufferHeightKey: @(canvas.height()),
            (id)kCVPixelBufferIOSurfacePropertiesKey: @{},
        };
        AVAssetWriterInputPixelBufferAdaptor *adaptor =
            [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input
                                                                             sourcePixelBufferAttributes:pbAttrs];
        if (![writer canAddInput:input]) {
            if (error)
                *error = QStringLiteral("the video encoder is not available");
            return false;
        }
        [writer addInput:input];

        AVAssetWriterInput *audioInput = nil;
        if (withAudio) {
            AudioChannelLayout layout{};
            layout.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;
            NSDictionary *audioSettings = @{
                AVFormatIDKey: @(kAudioFormatMPEG4AAC),
                AVSampleRateKey: @48000,
                AVNumberOfChannelsKey: @2,
                AVEncoderBitRateKey: @160000,
                AVChannelLayoutKey: [NSData dataWithBytes:&layout length:sizeof(layout)],
            };
            audioInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:audioSettings];
            audioInput.expectsMediaDataInRealTime = YES;
            if ([writer canAddInput:audioInput]) {
                [writer addInput:audioInput];
                // Source format: interleaved signed 16-bit PCM, as sent by the phone.
                AudioStreamBasicDescription asbd{};
                asbd.mSampleRate = 48000;
                asbd.mFormatID = kAudioFormatLinearPCM;
                asbd.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
                asbd.mChannelsPerFrame = 2;
                asbd.mBitsPerChannel = 16;
                asbd.mBytesPerFrame = 4;
                asbd.mFramesPerPacket = 1;
                asbd.mBytesPerPacket = 4;
                CMAudioFormatDescriptionRef fmt = nullptr;
                if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &asbd, sizeof(layout), &layout, 0, nullptr,
                                                   nullptr, &fmt) == noErr)
                    d->audioFormat = fmt;
            } else {
                audioInput = nil;
            }
        }

        if (![writer startWriting]) {
            if (error)
                *error = QString::fromNSString(writer.error.localizedDescription);
            if (d->audioFormat) {
                CFRelease(d->audioFormat);
                d->audioFormat = nullptr;
            }
            return false;
        }
        // The timeline starts now; video and audio use the same clock.
        [writer startSessionAtSourceTime:kCMTimeZero];
        d->audioInput = d->audioFormat ? audioInput : nil;
        d->writer = writer;
        d->input = input;
        d->adaptor = adaptor;
    }
    d->canvas = canvas;
    d->path = path;
    d->lastPtsUs = -1;
    d->frames = 0;
    d->audioAnchorUs = -1;
    d->audioFrames = 0;
    d->clock.start();
    return true;
}

void ScreenRecorder::addFrame(const QImage &frame)
{
    if (!d->writer || frame.isNull() || d->writer.status != AVAssetWriterStatusWriting)
        return;
    if (!d->input.readyForMoreMediaData)
        return; // encoder busy: drop this frame, the next one follows soon
    qint64 ptsUs = d->clock.nsecsElapsed() / 1000;
    if (ptsUs <= d->lastPtsUs)
        ptsUs = d->lastPtsUs + 1;
    @autoreleasepool {
        CVPixelBufferRef pb = nullptr;
        if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, d->adaptor.pixelBufferPool, &pb) != kCVReturnSuccess || !pb)
            return;
        CVPixelBufferLockBaseAddress(pb, 0);
        auto *base = static_cast<uchar *>(CVPixelBufferGetBaseAddress(pb));
        const qsizetype stride = qsizetype(CVPixelBufferGetBytesPerRow(pb));
        // BGRA memory == QImage::Format_RGB32 on little-endian.
        QImage canvasImage(base, d->canvas.width(), d->canvas.height(), stride, QImage::Format_RGB32);
        const QImage src = frame.format() == QImage::Format_RGB32 ? frame : frame.convertToFormat(QImage::Format_RGB32);
        if (src.size() == d->canvas) {
            const qsizetype rowBytes = qsizetype(d->canvas.width()) * 4;
            for (int y = 0; y < d->canvas.height(); ++y)
                std::memcpy(base + y * stride, src.constScanLine(y), size_t(rowBytes));
        } else {
            // Rotated (or resized) phone screen: fit it into the canvas.
            canvasImage.fill(Qt::black);
            QPainter p(&canvasImage);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            const QSize fitted = src.size().scaled(d->canvas, Qt::KeepAspectRatio);
            const QRect target(QPoint((d->canvas.width() - fitted.width()) / 2,
                                      (d->canvas.height() - fitted.height()) / 2), fitted);
            p.drawImage(target, src);
        }
        CVPixelBufferUnlockBaseAddress(pb, 0);
        if ([d->adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMake(ptsUs, 1000000)]) {
            d->lastPtsUs = ptsUs;
            ++d->frames;
        }
        CVPixelBufferRelease(pb);
    }
}

void ScreenRecorder::addAudio(const QByteArray &pcm)
{
    if (!d->writer || !d->audioInput || !d->audioFormat || d->writer.status != AVAssetWriterStatusWriting)
        return;
    const CMItemCount count = CMItemCount(pcm.size() / 4);   // 4 bytes per stereo frame
    if (count <= 0)
        return;
    if (d->audioAnchorUs < 0) {
        // This chunk was captured just before it arrived.
        d->audioAnchorUs = qMax<qint64>(0, d->clock.nsecsElapsed() / 1000 - count * 1000000 / 48000);
    }
    const CMTime pts = CMTimeAdd(CMTimeMake(d->audioAnchorUs, 1000000), CMTimeMake(d->audioFrames, 48000));
    d->audioFrames += count;   // advance even if dropped, to keep audio and video in sync
    if (!d->audioInput.readyForMoreMediaData)
        return;

    CMBlockBufferRef block = nullptr;
    if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, size_t(count) * 4, kCFAllocatorDefault, nullptr,
                                           0, size_t(count) * 4, kCMBlockBufferAssureMemoryNowFlag, &block) != kCMBlockBufferNoErr)
        return;
    CMBlockBufferReplaceDataBytes(pcm.constData(), block, 0, size_t(count) * 4);
    CMSampleBufferRef sample = nullptr;
    const OSStatus st = CMAudioSampleBufferCreateReadyWithPacketDescriptions(kCFAllocatorDefault, block, d->audioFormat,
                                                                              count, pts, nullptr, &sample);
    CFRelease(block);
    if (st != noErr || !sample)
        return;
    [d->audioInput appendSampleBuffer:sample];
    CFRelease(sample);
}

void ScreenRecorder::stop(Finished done)
{
    if (!d->writer) {
        if (done)
            done(false, QString(), QString());
        return;
    }
    // An audio track that received nothing would make the file invalid:
    // give it a moment of silence.
    if (d->audioInput && d->audioFrames == 0 && d->writer.status == AVAssetWriterStatusWriting)
        addAudio(QByteArray(4800 * 4, '\0'));
    AVAssetWriter *writer = d->writer;
    AVAssetWriterInput *input = d->input;
    AVAssetWriterInput *audioInput = d->audioInput;
    const QString path = d->path;
    const bool hasFrames = d->frames > 0;
    const qint64 endUs = qMax<qint64>(d->clock.nsecsElapsed() / 1000, d->lastPtsUs + 1);
    d->reset();

    if (!hasFrames || writer.status != AVAssetWriterStatusWriting) {
        const QString err = hasFrames ? QString::fromNSString(writer.error.localizedDescription)
                                      : QStringLiteral("no video was received from the phone");
        [writer cancelWriting];
        QFile::remove(path);
        if (done)
            done(false, path, err);
        return;
    }
    // Hold the last frame until the moment Stop was clicked.
    [writer endSessionAtSourceTime:CMTimeMake(endUs, 1000000)];
    [input markAsFinished];
    [audioInput markAsFinished];
    [writer finishWritingWithCompletionHandler:^{
        const bool ok = writer.status == AVAssetWriterStatusCompleted;
        const QString err = ok ? QString() : QString::fromNSString(writer.error.localizedDescription);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [done, ok, path, err] {
            if (!ok)
                QFile::remove(path);
            if (done)
                done(ok, path, err);
        }, Qt::QueuedConnection);
    }];
}
