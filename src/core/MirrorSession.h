#pragma once

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QPoint>
#include <QSize>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

class AdbClient;
class H264Decoder;
class QProcess;
class QTcpSocket;

// One Screen Mirror connection to a phone over ADB, speaking the scrcpy
// protocol (see third_party/scrcpy/README.md):
//   1. push scrcpy-server to /data/local/tmp and start it with app_process,
//   2. `adb forward` a local TCP port to the server's abstract socket,
//   3. socket 1 = H.264 video (decoded with VideoToolbox), socket 2 = control
//      messages (touch, scroll, keys, text, clipboard) in both directions.
// Lives on the main thread; frames are delivered there too.
class MirrorSession : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Starting, Streaming, Failed };
    enum class Problem {
        None,
        AdbMissing,       // adb not installed
        NoDevice,         // no phone with USB debugging visible to adb
        Unauthorized,     // phone has not accepted this Mac yet
        Offline,          // adb sees the phone but cannot talk to it
        ServerFailed,     // push / start of scrcpy-server failed
        Disconnected,     // stream ended (unplugged, phone locked down, ...)
    };

    // Android constants used by the control protocol.
    enum KeyAction { KeyDown = 0, KeyUp = 1 };
    enum MotionAction { MotionDown = 0, MotionUp = 1, MotionMove = 2 };
    static constexpr quint64 kPointerGenericFinger = quint64(-2);
    static constexpr quint64 kPointerVirtualFinger = quint64(-3);

    explicit MirrorSession(QObject *parent = nullptr);
    ~MirrorSession() override;

    static const char *serverVersion();

    // Starts mirroring the phone with `preferredSerial` if adb sees it, else
    // the first authorised phone. `maxSize` limits the longest video side.
    void start(const QString &preferredSerial = {}, int maxSize = 1920);
    void stop();

    State state() const { return m_state; }
    Problem problem() const { return m_problem; }
    QString detail() const { return m_detail; }
    QString deviceName() const { return m_deviceName; }
    QString serial() const { return m_serial; }
    // Keychain account for this phone's unlock secret: serial + model, and
    // only for a phone on a USB cable. Empty means "never use a saved secret"
    // (ADB over the network, where any host could claim the serial).
    QString unlockSecretKey() const;
    QSize videoSize() const { return m_videoSize; }
    // Internal storage (/data, which holds apps and the user's files) in
    // bytes; both 0 when it could not be read. `done` runs on the main thread.
    void queryStorage(std::function<void(qint64 total, qint64 free)> done);
    // Battery from `dumpsys battery`. percent is -1 when it could not be read.
    struct BatteryState {
        enum class Status { Unknown, Charging, Discharging, NotCharging, Full };
        int percent = -1;
        Status status = Status::Unknown;
        bool pluggedIn = false;   // AC, USB, wireless or dock power
    };
    void queryBattery(std::function<void(const BatteryState &)> done);
    bool canControl() const { return m_state == State::Streaming && m_control; }
    // True once the phone streams audio (Android 11+); the phone's own
    // speaker is muted meanwhile, so the sound must be played on the Mac.
    bool audioAvailable() const { return m_audioAvailable; }
    static constexpr int kAudioSampleRate = 48000;
    static constexpr int kAudioChannels = 2;

    // ---- input (coordinates are in video pixels, see videoSize())
    void injectTouch(MotionAction action, quint64 pointerId, QPoint pos, float pressure);
    void injectScroll(QPoint pos, float hscroll, float vscroll);
    void injectKeycode(KeyAction action, int keycode, int repeat = 0, int metaState = 0);
    void injectText(const QString &text);              // ASCII only on most phones
    void setClipboard(const QString &text, bool paste); // works for any Unicode text
    void requestClipboard(bool cut);                   // answer: clipboardReceived()
    void backOrScreenOn(KeyAction action);
    void expandNotificationPanel();
    void expandSettingsPanel();
    void collapsePanels();
    void rotateDevice();
    void setDisplayPower(bool on);

    // Unlocks the phone with its PIN or password: wakes the screen, swipes
    // up to the PIN pad and types `secret` + Enter. Android hides the PIN pad
    // from the mirror (secure window), but input still reaches it.
    // The secret is only sent over the control socket, never logged. It is
    // typed only after a fresh check shows a lock screen that is awake,
    // showing and not covered by another window; otherwise unlock() stops
    // (fail closed) and reports Unknown.
    enum class UnlockResult { AlreadyUnlocked, Unlocked, StillLocked, Unknown, NotConnected };
    void unlock(const QString &secret, std::function<void(UnlockResult)> done);

signals:
    void stateChanged();
    void frameReady(const QImage &frame);
    void videoSizeChanged(QSize size);
    void clipboardReceived(const QString &text);
    // Phone audio: 16-bit little-endian PCM, 48 kHz, stereo, interleaved.
    void audioReceived(const QByteArray &pcm);
    void audioAvailableChanged(bool available);

private:
    void setState(State s, Problem p = Problem::None, const QString &detail = {});
    void fail(Problem p, const QString &detail);
    void pushServer();
    void forwardPort();
    void startServer();
    void connectVideo();
    void connectAudio();
    void connectControl();
    void onAudioData();
    void setAudioAvailable(bool on);
    void onVideoData();
    void onControlData();
    bool parseVideo();
    void sendControl(const QByteArray &msg);
    void cleanupConnection();
    struct LockState {
        bool known = false;     // false: dumpsys output could not be parsed
        bool awake = false;     // mWakefulness=Awake
        bool locked = false;    // isKeyguardShowing=true
        bool occluded = false;  // mKeyguardOccluded=true (an app covers the lock screen)
        bool readyForSecret() const { return known && awake && locked && !occluded; }
    };
    void queryLockState(std::function<void(const LockState &)> done);
    void after(int ms, std::function<void()> fn);

    AdbClient *m_adb;
    State m_state = State::Idle;
    Problem m_problem = Problem::None;
    QString m_detail;
    int m_generation = 0;   // bumps on every start/stop: stale callbacks bail out

    QString m_serial;
    QString m_deviceName;
    QString m_adbModel;
    bool m_usbTransport = false;
    int m_maxSize = 1920;
    quint32 m_scid = 0;
    quint16 m_port = 0;
    int m_connectAttempts = 0;
    QProcess *m_server = nullptr;
    QByteArray m_serverLog;
    QTcpSocket *m_video = nullptr;
    QTcpSocket *m_control = nullptr;
    QTcpSocket *m_audio = nullptr;
    enum class AudioStage { CodecId, Header, Payload, Off };
    AudioStage m_audioStage = AudioStage::CodecId;
    QByteArray m_audioBuf;
    quint32 m_audioPayloadSize = 0;
    bool m_audioAvailable = false;

    // video stream parser
    enum class Stage { Dummy, DeviceMeta, CodecId, Header, Payload };
    Stage m_stage = Stage::Dummy;
    QByteArray m_buf;
    quint64 m_ptsFlags = 0;
    quint32 m_payloadSize = 0;
    QSize m_videoSize;
    std::unique_ptr<H264Decoder> m_decoder;
    std::shared_ptr<std::atomic<int>> m_pendingFrames;
    QByteArray m_controlIn;
};
