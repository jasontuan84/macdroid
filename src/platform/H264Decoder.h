#pragma once

#include <QByteArray>
#include <QImage>

#include <functional>
#include <memory>

// Hardware H.264 decoder (VideoToolbox) for the Screen Mirror stream.
// Input: Annex B access units as sent by scrcpy-server (SPS/PPS arrive in a
// config packet, and again whenever the encoder restarts, e.g. on rotation).
// Output: BGRA frames, delivered on a VideoToolbox thread.
class H264Decoder
{
public:
    using FrameCallback = std::function<void(const QImage &frame)>;

    explicit H264Decoder(FrameCallback onFrame);
    ~H264Decoder();
    H264Decoder(const H264Decoder &) = delete;
    H264Decoder &operator=(const H264Decoder &) = delete;

    // Parameter sets (SPS/PPS) from a config packet.
    void setConfig(const QByteArray &annexB);
    // One encoded frame. May also carry SPS/PPS, which are taken into account.
    // Returns false if the frame could not be submitted (e.g. no config yet).
    bool decode(const QByteArray &annexB);
    // Drops the session; the next config packet creates a new one.
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
