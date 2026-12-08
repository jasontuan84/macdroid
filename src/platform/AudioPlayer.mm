#include "platform/AudioPlayer.h"

#import <AVFoundation/AVFoundation.h>

#include <QtGlobal>

#include <mutex>
#include <vector>

namespace {
constexpr int kRate = 48000;
constexpr int kChannels = 2;
constexpr int kPrebufferFrames = kRate * 40 / 1000;   // start playing after 40 ms
constexpr int kMaxFrames = kRate * 250 / 1000;        // above 250 ms buffered...
constexpr int kTrimToFrames = kRate * 60 / 1000;      // ...drop down to 60 ms
constexpr int kCapacityFrames = kRate;                // 1 s ring buffer
} // namespace

struct AudioPlayer::Impl {
    AVAudioEngine *engine = nil;
    AVAudioSourceNode *source = nil;

    // Ring buffer of interleaved int16 frames, shared with the render thread.
    std::mutex lock;
    std::vector<int16_t> ring = std::vector<int16_t>(size_t(kCapacityFrames) * kChannels);
    size_t readFrame = 0;
    size_t frames = 0;        // buffered frames
    bool primed = false;      // pre-buffer reached

    void clear()
    {
        std::lock_guard<std::mutex> g(lock);
        readFrame = 0;
        frames = 0;
        primed = false;
    }
};

AudioPlayer::AudioPlayer()
    : d(std::make_unique<Impl>())
{
}

AudioPlayer::~AudioPlayer()
{
    stop();
}

bool AudioPlayer::isRunning() const
{
    return d->engine != nil;
}

bool AudioPlayer::start()
{
    if (d->engine)
        return true;
    d->clear();
    @autoreleasepool {
        AVAudioEngine *engine = [[AVAudioEngine alloc] init];
        AVAudioFormat *format = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:kRate channels:kChannels];
        Impl *impl = d.get();
        AVAudioSourceNode *source = [[AVAudioSourceNode alloc]
            initWithFormat:format
               renderBlock:^OSStatus(BOOL *isSilence, const AudioTimeStamp *, AVAudioFrameCount count,
                                     AudioBufferList *out) {
            // Standard format: deinterleaved float, one buffer per channel.
            auto *left = static_cast<float *>(out->mBuffers[0].mData);
            auto *right = out->mNumberBuffers > 1 ? static_cast<float *>(out->mBuffers[1].mData) : nullptr;
            AVAudioFrameCount done = 0;
            // Never block the render thread: on contention, play silence.
            if (impl->lock.try_lock()) {
                if (!impl->primed && impl->frames >= size_t(kPrebufferFrames))
                    impl->primed = true;
                if (impl->primed) {
                    const AVAudioFrameCount n = AVAudioFrameCount(qMin<size_t>(count, impl->frames));
                    for (AVAudioFrameCount i = 0; i < n; ++i) {
                        const size_t f = (impl->readFrame + i) % kCapacityFrames;
                        left[i] = impl->ring[f * 2] / 32768.0f;
                        if (right)
                            right[i] = impl->ring[f * 2 + 1] / 32768.0f;
                    }
                    impl->readFrame = (impl->readFrame + n) % kCapacityFrames;
                    impl->frames -= n;
                    done = n;
                    if (impl->frames == 0)
                        impl->primed = false;   // underrun: wait for the pre-buffer again
                }
                impl->lock.unlock();
            }
            for (AVAudioFrameCount i = done; i < count; ++i) {
                left[i] = 0;
                if (right)
                    right[i] = 0;
            }
            *isSilence = done == 0;
            return noErr;
        }];
        [engine attachNode:source];
        [engine connect:source to:engine.mainMixerNode format:format];
        NSError *err = nil;
        if (![engine startAndReturnError:&err]) {
            qWarning("AudioPlayer: could not start audio output: %s", err.localizedDescription.UTF8String);
            return false;
        }
        d->engine = engine;
        d->source = source;
    }
    return true;
}

void AudioPlayer::stop()
{
    if (!d->engine)
        return;
    [d->engine stop];
    [d->engine detachNode:d->source];
    d->engine = nil;
    d->source = nil;
    d->clear();
}

void AudioPlayer::push(const QByteArray &pcm)
{
    if (!d->engine)
        return;
    const auto *samples = reinterpret_cast<const int16_t *>(pcm.constData());
    const size_t count = size_t(pcm.size()) / (sizeof(int16_t) * kChannels);
    std::lock_guard<std::mutex> g(d->lock);
    for (size_t i = 0; i < count; ++i) {
        if (d->frames == size_t(kCapacityFrames)) {   // full: drop the oldest frame
            d->readFrame = (d->readFrame + 1) % kCapacityFrames;
            --d->frames;
        }
        const size_t w = (d->readFrame + d->frames) % kCapacityFrames;
        d->ring[w * 2] = samples[i * 2];
        d->ring[w * 2 + 1] = samples[i * 2 + 1];
        ++d->frames;
    }
    // Too far behind the phone: drop old audio to stay in sync with the picture.
    if (d->frames > size_t(kMaxFrames)) {
        const size_t drop = d->frames - size_t(kTrimToFrames);
        d->readFrame = (d->readFrame + drop) % kCapacityFrames;
        d->frames -= drop;
    }
}
