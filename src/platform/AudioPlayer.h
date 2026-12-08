#pragma once

#include <QByteArray>

#include <memory>

// Plays the phone's audio on the Mac (AVAudioEngine). Input: 16-bit
// little-endian PCM, 48 kHz, stereo, interleaved, pushed as it arrives.
// Keeps latency low: playback starts after a short pre-buffer, and when the
// buffer grows too large (Mac busy, clock drift) the oldest audio is dropped.
class AudioPlayer
{
public:
    AudioPlayer();
    ~AudioPlayer();
    AudioPlayer(const AudioPlayer &) = delete;
    AudioPlayer &operator=(const AudioPlayer &) = delete;

    bool start();          // false if no audio output is available
    void stop();
    bool isRunning() const;
    void push(const QByteArray &pcm);   // any thread

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
