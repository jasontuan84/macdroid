#pragma once

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>

#include <functional>
#include <memory>

// Records Screen Mirror frames to an H.264 MP4 file with the Mac's hardware
// encoder (AVAssetWriter). The canvas size is fixed when recording starts;
// frames of another size (the phone rotated) are scaled to fit, with black
// bars, so one recording is always one file. Frames keep their arrival time,
// so a still screen costs almost nothing. With audio, the phone's PCM
// (16-bit, 48 kHz, stereo) is encoded to AAC in the same file. Main thread only.
class ScreenRecorder
{
public:
    ScreenRecorder();
    ~ScreenRecorder();
    ScreenRecorder(const ScreenRecorder &) = delete;
    ScreenRecorder &operator=(const ScreenRecorder &) = delete;

    bool start(const QString &path, QSize canvas, bool withAudio, QString *error);
    void addFrame(const QImage &frame);
    void addAudio(const QByteArray &pcm);
    bool isRecording() const;
    qint64 elapsedMs() const;
    QString path() const;

    // Finishes the file. `done` runs on the main thread; on failure the
    // partial file is removed. Safe to call when not recording (no-op).
    using Finished = std::function<void(bool ok, const QString &path, const QString &error)>;
    void stop(Finished done);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
