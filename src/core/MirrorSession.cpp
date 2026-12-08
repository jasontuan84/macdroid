#include "core/MirrorSession.h"

#include "core/AdbClient.h"
#include "platform/H264Decoder.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHostAddress>
#include <QProcess>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTimer>
#include <QtEndian>

namespace {

// Must match third_party/scrcpy/scrcpy-server exactly: the server refuses a
// client that announces another version.
constexpr const char *kServerVersion = "5.0.1";
constexpr const char *kDeviceServerPath = "/data/local/tmp/macdroid-scrcpy-server.jar";

constexpr int kDeviceNameLength = 64;
constexpr int kHeaderSize = 12;
constexpr quint32 kCodecH264 = 0x68323634; // "h264"
constexpr quint32 kCodecRaw = 0x00726177;  // "raw": PCM s16le, 48 kHz, stereo
constexpr quint64 kFlagConfig = quint64(1) << 62;
constexpr int kMaxConnectAttempts = 100;   // x 100 ms
constexpr int kMaxTextLength = 300;

// Control message types (scrcpy app/src/control_msg.h).
enum ControlType : quint8 {
    InjectKeycode = 0,
    InjectText = 1,
    InjectTouch = 2,
    InjectScroll = 3,
    BackOrScreenOn = 4,
    ExpandNotificationPanel = 5,
    ExpandSettingsPanel = 6,
    CollapsePanels = 7,
    GetClipboard = 8,
    SetClipboard = 9,
    SetDisplayPower = 10,
    RotateDevice = 11,
};

// Device message types (scrcpy app/src/device_msg.h).
enum DeviceType : quint8 { DeviceClipboard = 0, DeviceAckClipboard = 1, DeviceUhidOutput = 2 };

void put8(QByteArray &b, quint8 v) { b.append(char(v)); }
void put16(QByteArray &b, quint16 v)
{
    char d[2];
    qToBigEndian(v, d);
    b.append(d, 2);
}
void put32(QByteArray &b, quint32 v)
{
    char d[4];
    qToBigEndian(v, d);
    b.append(d, 4);
}
void put64(QByteArray &b, quint64 v)
{
    char d[8];
    qToBigEndian(v, d);
    b.append(d, 8);
}
// Length-prefixed UTF-8, truncated at a character boundary.
void putString(QByteArray &b, const QString &text, int maxBytes)
{
    QByteArray utf8 = text.toUtf8();
    if (utf8.size() > maxBytes) {
        int cut = maxBytes;
        while (cut > 0 && (quint8(utf8.at(cut)) & 0xC0) == 0x80)
            --cut;
        utf8.truncate(cut);
    }
    put32(b, quint32(utf8.size()));
    b.append(utf8);
}

quint16 toU16Fixed(float f)
{
    f = qBound(0.0f, f, 1.0f);
    const quint32 u = quint32(f * 65536.0f);
    return quint16(qMin<quint32>(u, 0xffff));
}

qint16 toI16Fixed(float f)
{
    f = qBound(-1.0f, f, 1.0f);
    const qint32 i = qint32(f * 32768.0f);
    return qint16(qBound<qint32>(-0x8000, i, 0x7fff));
}

QString serverPath()
{
    // Contents/MacOS/MacDroid -> Contents/Resources/scrcpy-server
    return QFileInfo(QCoreApplication::applicationDirPath() + QStringLiteral("/../Resources/scrcpy-server"))
        .absoluteFilePath();
}

} // namespace

MirrorSession::MirrorSession(QObject *parent)
    : QObject(parent)
    , m_adb(new AdbClient(this))
    , m_pendingFrames(std::make_shared<std::atomic<int>>(0))
{
}

MirrorSession::~MirrorSession()
{
    stop();
}

const char *MirrorSession::serverVersion()
{
    return kServerVersion;
}

void MirrorSession::setState(State s, Problem p, const QString &detail)
{
    m_state = s;
    m_problem = p;
    m_detail = detail;
    emit stateChanged();
}

void MirrorSession::fail(Problem p, const QString &detail)
{
    if (!detail.isEmpty())
        qWarning("Screen Mirror: %s", qPrintable(detail));
    cleanupConnection();
    setState(State::Failed, p, detail);
}

void MirrorSession::start(const QString &preferredSerial, int maxSize)
{
    cleanupConnection();
    m_maxSize = maxSize;
    m_deviceName.clear();
    m_videoSize = {};
    setState(State::Starting);
    const int gen = m_generation;

    m_adb->listDevices([this, gen, preferredSerial](bool adbFound, const AdbClient::Devices &devices) {
        if (gen != m_generation)
            return;
        if (!adbFound)
            return fail(Problem::AdbMissing, {});
        const AdbClient::Device *chosen = nullptr;
        for (const auto &d : devices) {
            if (d.serial == preferredSerial && d.ready())
                chosen = &d;
        }
        for (const auto &d : devices) {
            if (!chosen && d.ready())
                chosen = &d;
        }
        if (!chosen) {
            for (const auto &d : devices) {
                if (d.state == QLatin1String("unauthorized"))
                    return fail(Problem::Unauthorized, {});
            }
            if (!devices.isEmpty())
                return fail(Problem::Offline, devices.first().state);
            return fail(Problem::NoDevice, {});
        }
        m_serial = chosen->serial;
        m_deviceName = chosen->model;
        m_adbModel = chosen->model;
        m_usbTransport = chosen->usb;
        pushServer();
    });
}

void MirrorSession::stop()
{
    cleanupConnection();
    if (m_state != State::Idle)
        setState(State::Idle);
}

void MirrorSession::cleanupConnection()
{
    ++m_generation;
    if (m_video) {
        m_video->disconnect(this);
        m_video->abort();
        m_video->deleteLater();
        m_video = nullptr;
    }
    if (m_audio) {
        m_audio->disconnect(this);
        m_audio->abort();
        m_audio->deleteLater();
        m_audio = nullptr;
    }
    m_audioStage = AudioStage::CodecId;
    m_audioBuf.clear();
    setAudioAvailable(false);
    if (m_control) {
        m_control->disconnect(this);
        m_control->abort();
        m_control->deleteLater();
        m_control = nullptr;
    }
    if (m_server) {
        // Closing the sockets already makes scrcpy-server exit and restore the
        // phone's settings; killing the local `adb shell` just ends our side.
        m_server->disconnect(this);
        m_server->kill();
        m_server->waitForFinished(500);
        m_server->deleteLater();
        m_server = nullptr;
    }
    if (m_port) {
        m_adb->run({QStringLiteral("-s"), m_serial, QStringLiteral("forward"), QStringLiteral("--remove"),
                    QStringLiteral("tcp:%1").arg(m_port)},
                   [](const AdbClient::Result &) {});
        m_port = 0;
    }
    m_decoder.reset();   // waits for frames still being decoded
    m_buf.clear();
    m_controlIn.clear();
    m_stage = Stage::Dummy;
    m_serverLog.clear();
}

void MirrorSession::pushServer()
{
    const QString local = serverPath();
    if (!QFileInfo::exists(local))
        return fail(Problem::ServerFailed, tr("scrcpy-server is missing from the app bundle (%1).").arg(local));
    const int gen = m_generation;
    m_adb->run({QStringLiteral("-s"), m_serial, QStringLiteral("push"), local, QString::fromLatin1(kDeviceServerPath)},
               [this, gen](const AdbClient::Result &r) {
        if (gen != m_generation)
            return;
        if (!r.ok())
            return fail(Problem::ServerFailed, tr("Could not copy the mirror service to the phone: %1").arg(r.message()));
        forwardPort();
    });
}

void MirrorSession::forwardPort()
{
    // Random id so two sessions (or scrcpy itself) never share a socket name.
    m_scid = QRandomGenerator::global()->generate() & 0x7fffffff;
    const QString socket = QStringLiteral("localabstract:scrcpy_%1").arg(m_scid, 8, 16, QLatin1Char('0'));
    const int gen = m_generation;
    m_adb->run({QStringLiteral("-s"), m_serial, QStringLiteral("forward"), QStringLiteral("tcp:0"), socket},
               [this, gen](const AdbClient::Result &r) {
        if (gen != m_generation)
            return;
        bool ok = false;
        const uint port = QString::fromUtf8(r.out).trimmed().toUInt(&ok);
        if (!r.ok() || !ok || port == 0 || port > 0xffff)
            return fail(Problem::ServerFailed, tr("Could not open a connection to the phone: %1").arg(r.message()));
        m_port = quint16(port);
        startServer();
    });
}

void MirrorSession::startServer()
{
    const QString adb = AdbClient::executable();
    QStringList args{QStringLiteral("-s"), m_serial, QStringLiteral("shell"),
                     QStringLiteral("CLASSPATH=%1").arg(QString::fromLatin1(kDeviceServerPath)),
                     QStringLiteral("app_process"), QStringLiteral("/"), QStringLiteral("com.genymobile.scrcpy.Server"),
                     QString::fromLatin1(kServerVersion),
                     QStringLiteral("scid=%1").arg(m_scid, 8, 16, QLatin1Char('0')),
                     QStringLiteral("log_level=info"),
                     // Uncompressed audio: nothing to decode on the Mac, lowest latency
                     // (about 1.5 Mbit/s). Phones without audio capture just disable it.
                     QStringLiteral("audio_codec=raw"),
                     QStringLiteral("video_bit_rate=8000000"),
                     QStringLiteral("max_fps=60"),
                     QStringLiteral("tunnel_forward=true"),
                     QStringLiteral("clipboard_autosync=false"),
                     QStringLiteral("stay_awake=true")};
    if (m_maxSize > 0)
        args << QStringLiteral("max_size=%1").arg(m_maxSize);

    m_server = new QProcess(this);
    m_server->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_server, &QProcess::readyRead, this, [this] {
        const QByteArray chunk = m_server->readAll();
        for (const QByteArray &line : chunk.split('\n')) {
            if (!line.trimmed().isEmpty())
                qInfo("scrcpy-server: %s", line.trimmed().constData());
        }
        m_serverLog += chunk;
        if (m_serverLog.size() > 4096)
            m_serverLog = m_serverLog.right(4096);
    });
    const int gen = m_generation;
    connect(m_server, &QProcess::finished, this, [this, gen] {
        if (gen != m_generation)
            return;
        // Pick the most useful line of the log, e.g. "ERROR: ...".
        QString reason;
        for (const QByteArray &line : m_serverLog.split('\n')) {
            const QString l = QString::fromUtf8(line).trimmed();
            if (l.startsWith(QLatin1String("ERROR")) || l.contains(QLatin1String("Exception")))
                reason = l;
        }
        if (m_state == State::Streaming)
            fail(Problem::Disconnected, reason);
        else
            fail(Problem::ServerFailed, reason.isEmpty() ? QString::fromUtf8(m_serverLog).trimmed() : reason);
    });
    m_server->start(adb, args);
    m_connectAttempts = 0;
    // The server needs a moment to start listening behind the tunnel.
    QTimer::singleShot(150, this, [this, gen] {
        if (gen == m_generation)
            connectVideo();
    });
}

void MirrorSession::connectVideo()
{
    // `adb forward` accepts the TCP connection even before the server listens
    // on the phone, then closes it. A working connection is only proven once
    // the server's dummy byte arrives, so retry until it does.
    const int gen = m_generation;
    if (m_video) {
        m_video->disconnect(this);
        m_video->deleteLater();
    }
    auto *sock = new QTcpSocket(this);
    m_video = sock;
    m_stage = Stage::Dummy;
    m_buf.clear();
    // Called from both disconnected() and errorOccurred(): act once per socket.
    auto retry = [this, gen, sock] {
        if (gen != m_generation || sock != m_video || m_stage != Stage::Dummy)
            return;
        sock->disconnect(this);
        if (++m_connectAttempts >= kMaxConnectAttempts)
            return fail(Problem::ServerFailed, tr("The mirror service on the phone did not answer."));
        QTimer::singleShot(100, this, [this, gen] {
            if (gen == m_generation)
                connectVideo();
        });
    };
    connect(sock, &QTcpSocket::readyRead, this, &MirrorSession::onVideoData);
    connect(sock, &QTcpSocket::disconnected, this, [this, gen, retry] {
        if (gen != m_generation)
            return;
        if (m_stage == Stage::Dummy)
            retry();
        else
            fail(Problem::Disconnected, {});
    });
    connect(sock, &QTcpSocket::errorOccurred, this, [this, gen, retry, sock](QAbstractSocket::SocketError e) {
        if (gen != m_generation || e == QAbstractSocket::RemoteHostClosedError)
            return; // handled by disconnected()
        if (m_stage == Stage::Dummy)
            retry();
        else
            fail(Problem::Disconnected, sock->errorString());
    });
    m_video->connectToHost(QHostAddress::LocalHost, m_port);
}

void MirrorSession::connectAudio()
{
    // Sockets are accepted in order: video, audio, control.
    const int gen = m_generation;
    m_audio = new QTcpSocket(this);
    connect(m_audio, &QTcpSocket::connected, this, [this, gen] {
        if (gen == m_generation && !m_control)
            connectControl();
    });
    connect(m_audio, &QTcpSocket::readyRead, this, &MirrorSession::onAudioData);
    // Audio is optional: losing it never ends the session.
    connect(m_audio, &QTcpSocket::disconnected, this, [this, gen] {
        if (gen != m_generation)
            return;
        m_audioStage = AudioStage::Off;
        setAudioAvailable(false);
    });
    connect(m_audio, &QTcpSocket::errorOccurred, this, [this, gen](QAbstractSocket::SocketError) {
        if (gen != m_generation)
            return;
        if (!m_control)
            connectControl();   // keep the session going without audio
        m_audioStage = AudioStage::Off;
        setAudioAvailable(false);
    });
    m_audio->connectToHost(QHostAddress::LocalHost, m_port);
}

void MirrorSession::setAudioAvailable(bool on)
{
    if (m_audioAvailable == on)
        return;
    m_audioAvailable = on;
    emit audioAvailableChanged(on);
}

void MirrorSession::onAudioData()
{
    if (!m_audio)
        return;
    m_audioBuf += m_audio->readAll();
    qsizetype pos = 0;
    const auto *data = reinterpret_cast<const uchar *>(m_audioBuf.constData());
    const int gen = m_generation;
    while (true) {
        const qsizetype avail = m_audioBuf.size() - pos;
        if (m_audioStage == AudioStage::Off) {
            pos = m_audioBuf.size();
            break;
        }
        if (m_audioStage == AudioStage::CodecId) {
            if (avail < 4)
                break;
            const quint32 codec = qFromBigEndian<quint32>(data + pos);
            pos += 4;
            if (codec == kCodecRaw) {
                m_audioStage = AudioStage::Header;
                qInfo("Screen Mirror: phone audio on (PCM 48 kHz stereo)");
                setAudioAvailable(true);
            } else {
                // 0: the phone cannot capture audio (Android 10 or older),
                // 1: audio configuration error. Video goes on either way.
                qInfo("Screen Mirror: phone audio not available (code 0x%08x)", codec);
                m_audioStage = AudioStage::Off;
            }
        } else if (m_audioStage == AudioStage::Header) {
            if (avail < kHeaderSize)
                break;
            m_audioPayloadSize = qFromBigEndian<quint32>(data + pos + 8);
            pos += kHeaderSize;
            if (m_audioPayloadSize > 4u * 1024 * 1024) {
                m_audioStage = AudioStage::Off;
                setAudioAvailable(false);
                break;
            }
            m_audioStage = AudioStage::Payload;
        } else {
            if (avail < qsizetype(m_audioPayloadSize))
                break;
            const QByteArray pcm = m_audioBuf.mid(pos, m_audioPayloadSize);
            pos += m_audioPayloadSize;
            m_audioStage = AudioStage::Header;
            emit audioReceived(pcm);
            if (gen != m_generation)
                return; // a slot stopped the session (m_audioBuf already cleared)
        }
    }
    m_audioBuf.remove(0, pos);
}

void MirrorSession::connectControl()
{
    const int gen = m_generation;
    m_control = new QTcpSocket(this);
    connect(m_control, &QTcpSocket::connected, this, [this, gen] {
        if (gen != m_generation)
            return;
        m_control->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        // Both sockets are connected: the tunnel is no longer needed.
        m_adb->run({QStringLiteral("-s"), m_serial, QStringLiteral("forward"), QStringLiteral("--remove"),
                    QStringLiteral("tcp:%1").arg(m_port)},
                   [](const AdbClient::Result &) {});
        m_port = 0;
    });
    connect(m_control, &QTcpSocket::readyRead, this, &MirrorSession::onControlData);
    connect(m_control, &QTcpSocket::disconnected, this, [this, gen] {
        if (gen == m_generation)
            fail(Problem::Disconnected, {});
    });
    m_control->connectToHost(QHostAddress::LocalHost, m_port);
}

void MirrorSession::onVideoData()
{
    if (!m_video)
        return;
    m_buf += m_video->readAll();
    if (m_stage == Stage::Dummy) {
        if (m_buf.isEmpty())
            return;
        m_buf.remove(0, 1);
        m_stage = Stage::DeviceMeta;
        connectAudio();
    }
    const int gen = m_generation;
    if (!parseVideo() && gen == m_generation)
        fail(Problem::Disconnected, tr("The video stream from the phone could not be read."));
}

bool MirrorSession::parseVideo()
{
    // Signals emitted below may stop the session (and clear m_buf): check
    // the generation after each of them.
    const int startGen = m_generation;
    qsizetype pos = 0;
    auto available = [&] { return m_buf.size() - pos; };
    const auto *data = reinterpret_cast<const uchar *>(m_buf.constData());
    bool ok = true;

    while (ok) {
        if (m_stage == Stage::DeviceMeta) {
            if (available() < kDeviceNameLength)
                break;
            const QByteArray raw = m_buf.mid(pos, kDeviceNameLength);
            const QString name = QString::fromUtf8(raw.left(raw.indexOf('\0') >= 0 ? raw.indexOf('\0') : raw.size()));
            if (!name.isEmpty())
                m_deviceName = name;
            pos += kDeviceNameLength;
            m_stage = Stage::CodecId;
        } else if (m_stage == Stage::CodecId) {
            if (available() < 4)
                break;
            const quint32 codec = qFromBigEndian<quint32>(data + pos);
            pos += 4;
            if (codec != kCodecH264) {
                qWarning("Screen Mirror: unexpected codec id 0x%08x", codec);
                ok = false;
                break;
            }
            const int gen = m_generation;
            auto pending = m_pendingFrames;
            pending->store(0);
            // Called on a VideoToolbox thread. Keep at most two frames queued so
            // a slow UI drops frames instead of falling behind the phone.
            m_decoder = std::make_unique<H264Decoder>([this, gen, pending](const QImage &frame) {
                if (pending->fetch_add(1) >= 2) {
                    pending->fetch_sub(1);
                    return;
                }
                QMetaObject::invokeMethod(this, [this, gen, pending, frame] {
                    pending->fetch_sub(1);
                    if (gen == m_generation)
                        emit frameReady(frame);
                }, Qt::QueuedConnection);
            });
            m_stage = Stage::Header;
        } else if (m_stage == Stage::Header) {
            if (available() < kHeaderSize)
                break;
            if (data[pos] & 0x80) {
                // Session packet: new video size (start, rotation, resize).
                const QSize size(int(qFromBigEndian<quint32>(data + pos + 4)), int(qFromBigEndian<quint32>(data + pos + 8)));
                pos += kHeaderSize;
                if (size.isEmpty()) {
                    ok = false;
                    break;
                }
                const bool first = m_state != State::Streaming;
                if (size != m_videoSize) {
                    m_videoSize = size;
                    emit videoSizeChanged(size);
                }
                if (first && startGen == m_generation)
                    setState(State::Streaming);
                if (startGen != m_generation)
                    return true;
            } else {
                m_ptsFlags = qFromBigEndian<quint64>(data + pos);
                m_payloadSize = qFromBigEndian<quint32>(data + pos + 8);
                pos += kHeaderSize;
                if (m_payloadSize > 64u * 1024 * 1024) {
                    ok = false;
                    break;
                }
                m_stage = Stage::Payload;
            }
        } else if (m_stage == Stage::Payload) {
            if (available() < qsizetype(m_payloadSize))
                break;
            const QByteArray packet = m_buf.mid(pos, m_payloadSize);
            pos += m_payloadSize;
            m_stage = Stage::Header;
            if (m_ptsFlags & kFlagConfig)
                m_decoder->setConfig(packet);
            else
                m_decoder->decode(packet);
        } else {
            break;
        }
    }
    m_buf.remove(0, pos);
    return ok;
}

void MirrorSession::onControlData()
{
    if (!m_control)
        return;
    m_controlIn += m_control->readAll();
    while (!m_controlIn.isEmpty()) {
        const auto *d = reinterpret_cast<const uchar *>(m_controlIn.constData());
        const qsizetype n = m_controlIn.size();
        qsizetype used = 0;
        switch (d[0]) {
        case DeviceClipboard: {
            if (n < 5)
                return;
            const quint32 len = qFromBigEndian<quint32>(d + 1);
            if (n < 5 + qsizetype(len))
                return;
            emit clipboardReceived(QString::fromUtf8(m_controlIn.mid(5, len)));
            used = 5 + len;
            break;
        }
        case DeviceAckClipboard:
            if (n < 9)
                return;
            used = 9;
            break;
        case DeviceUhidOutput: {
            if (n < 5)
                return;
            const quint16 size = qFromBigEndian<quint16>(d + 3);
            if (n < 5 + qsizetype(size))
                return;
            used = 5 + size;
            break;
        }
        default:
            // Unknown message: the stream can no longer be framed.
            m_controlIn.clear();
            return;
        }
        m_controlIn.remove(0, used);
    }
}

void MirrorSession::sendControl(const QByteArray &msg)
{
    if (canControl())
        m_control->write(msg);
}

void MirrorSession::injectTouch(MotionAction action, quint64 pointerId, QPoint pos, float pressure)
{
    if (m_videoSize.isEmpty())
        return;
    QByteArray b;
    put8(b, InjectTouch);
    put8(b, quint8(action));
    put64(b, pointerId);
    put32(b, quint32(qBound(0, pos.x(), m_videoSize.width() - 1)));
    put32(b, quint32(qBound(0, pos.y(), m_videoSize.height() - 1)));
    put16(b, quint16(m_videoSize.width()));
    put16(b, quint16(m_videoSize.height()));
    put16(b, toU16Fixed(pressure));
    put32(b, 0); // action button: none (finger)
    put32(b, 0); // buttons
    sendControl(b);
}

void MirrorSession::injectScroll(QPoint pos, float hscroll, float vscroll)
{
    if (m_videoSize.isEmpty())
        return;
    QByteArray b;
    put8(b, InjectScroll);
    put32(b, quint32(qBound(0, pos.x(), m_videoSize.width() - 1)));
    put32(b, quint32(qBound(0, pos.y(), m_videoSize.height() - 1)));
    put16(b, quint16(m_videoSize.width()));
    put16(b, quint16(m_videoSize.height()));
    // The protocol carries [-16, 16] normalised to [-1, 1].
    put16(b, quint16(toI16Fixed(hscroll / 16.0f)));
    put16(b, quint16(toI16Fixed(vscroll / 16.0f)));
    put32(b, 0);
    sendControl(b);
}

void MirrorSession::injectKeycode(KeyAction action, int keycode, int repeat, int metaState)
{
    QByteArray b;
    put8(b, InjectKeycode);
    put8(b, quint8(action));
    put32(b, quint32(keycode));
    put32(b, quint32(repeat));
    put32(b, quint32(metaState));
    sendControl(b);
}

void MirrorSession::injectText(const QString &text)
{
    if (text.isEmpty())
        return;
    QByteArray b;
    put8(b, InjectText);
    putString(b, text, kMaxTextLength);
    sendControl(b);
}

void MirrorSession::setClipboard(const QString &text, bool paste)
{
    QByteArray b;
    put8(b, SetClipboard);
    put64(b, 0);   // sequence 0: no acknowledgement wanted
    put8(b, paste ? 1 : 0);
    putString(b, text, (1 << 18) - 14);
    sendControl(b);
}

void MirrorSession::requestClipboard(bool cut)
{
    QByteArray b;
    put8(b, GetClipboard);
    put8(b, cut ? 2 : 1);   // SC_COPY_KEY_CUT / SC_COPY_KEY_COPY
    sendControl(b);
}

void MirrorSession::backOrScreenOn(KeyAction action)
{
    QByteArray b;
    put8(b, BackOrScreenOn);
    put8(b, quint8(action));
    sendControl(b);
}

void MirrorSession::expandNotificationPanel()
{
    sendControl(QByteArray(1, char(ExpandNotificationPanel)));
}

void MirrorSession::expandSettingsPanel()
{
    sendControl(QByteArray(1, char(ExpandSettingsPanel)));
}

void MirrorSession::collapsePanels()
{
    sendControl(QByteArray(1, char(CollapsePanels)));
}

void MirrorSession::rotateDevice()
{
    sendControl(QByteArray(1, char(RotateDevice)));
}

void MirrorSession::after(int ms, std::function<void()> fn)
{
    const int gen = m_generation;
    QTimer::singleShot(ms, this, [this, gen, fn] {
        if (gen == m_generation && canControl())
            fn();
    });
}

QString MirrorSession::unlockSecretKey() const
{
    if (!m_usbTransport || m_serial.isEmpty() || m_serial.contains(QLatin1Char(':')))
        return {};
    return m_serial + QLatin1Char('|') + m_adbModel;
}

void MirrorSession::queryStorage(std::function<void(qint64 total, qint64 free)> done)
{
    if (m_serial.isEmpty() || m_state != State::Streaming) {
        done(0, 0);
        return;
    }
    // toybox df: "Filesystem 1K-blocks Used Available Use% Mounted on",
    // then one line for /data.
    m_adb->run({QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("df -k /data")},
               [done](const AdbClient::Result &r) {
        qint64 total = 0, free = 0;
        const QList<QByteArray> lines = r.out.trimmed().split('\n');
        if (r.ok() && lines.size() >= 2) {
            const QList<QByteArray> f = lines.last().simplified().split(' ');
            if (f.size() >= 4) {
                bool ok1 = false, ok2 = false;
                total = f.at(1).toLongLong(&ok1) * 1024;
                free = f.at(3).toLongLong(&ok2) * 1024;
                if (!ok1 || !ok2 || total <= 0 || free < 0 || free > total)
                    total = free = 0;
            }
        }
        done(total, free);
    }, 10000);
}

void MirrorSession::queryBattery(std::function<void(const BatteryState &)> done)
{
    if (m_serial.isEmpty() || m_state != State::Streaming) {
        done({});
        return;
    }
    // "Current Battery Service state:" then "  key: value" lines, among them
    // "AC powered: false", "USB powered: true", "status: 2", "level: 82", "scale: 100".
    m_adb->run({QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("dumpsys battery")},
               [done](const AdbClient::Result &r) {
        BatteryState b;
        if (!r.ok()) {
            done(b);
            return;
        }
        int level = -1, scale = 100, status = 1;
        for (const QByteArray &raw : r.out.split('\n')) {
            const int colon = raw.indexOf(':');
            if (colon < 0)
                continue;
            const QByteArray key = raw.left(colon).trimmed();
            const QByteArray value = raw.mid(colon + 1).trimmed();
            if (key == "level")
                level = value.toInt();
            else if (key == "scale")
                scale = value.toInt();
            else if (key == "status")
                status = value.toInt();
            else if (key.endsWith(" powered") && value == "true")
                b.pluggedIn = true;
        }
        if (level >= 0 && scale > 0)
            b.percent = qBound(0, qRound(level * 100.0 / scale), 100);
        // android.os.BatteryManager.BATTERY_STATUS_*
        switch (status) {
        case 2: b.status = BatteryState::Status::Charging; break;
        case 3: b.status = BatteryState::Status::Discharging; break;
        case 4: b.status = BatteryState::Status::NotCharging; break;
        case 5: b.status = BatteryState::Status::Full; break;
        default: break;
        }
        done(b);
    }, 10000);
}

void MirrorSession::queryLockState(std::function<void(const LockState &)> done)
{
    // These lines exist on Android 10-16: "mWakefulness=Awake|Asleep|Dozing|Dreaming"
    // (dumpsys power), "isKeyguardShowing=true|false" and "mKeyguardOccluded=..."
    // (dumpsys window).
    const QString cmd = QStringLiteral("dumpsys power | grep -m1 mWakefulness=; "
                                       "dumpsys window | grep -m1 isKeyguardShowing=; "
                                       "dumpsys window | grep -m1 mKeyguardOccluded=");
    m_adb->run({QStringLiteral("-s"), m_serial, QStringLiteral("shell"), cmd},
               [done](const AdbClient::Result &r) {
        const QString out = QString::fromUtf8(r.out);
        // Value of `key` (up to the next whitespace), or empty if missing.
        auto value = [&out](QLatin1StringView key) {
            const qsizetype i = out.indexOf(key);
            if (i < 0)
                return QString();
            qsizetype j = i + key.size();
            qsizetype e = j;
            while (e < out.size() && !out.at(e).isSpace())
                ++e;
            return out.mid(j, e - j);
        };
        const QString wake = value(QLatin1StringView("mWakefulness="));
        const QString keyguard = value(QLatin1StringView("isKeyguardShowing="));
        const QString occluded = value(QLatin1StringView("mKeyguardOccluded="));
        LockState st;
        st.known = r.started && !wake.isEmpty()
            && (keyguard == QLatin1String("true") || keyguard == QLatin1String("false"))
            && (occluded == QLatin1String("true") || occluded == QLatin1String("false"));
        st.awake = wake == QLatin1String("Awake");
        st.locked = keyguard == QLatin1String("true");
        st.occluded = occluded == QLatin1String("true");
        done(st);
    }, 5000);
}

void MirrorSession::unlock(const QString &secret, std::function<void(UnlockResult)> done)
{
    constexpr int AKEYCODE_ENTER = 66;
    constexpr int AKEYCODE_WAKEUP = 224;   // turns the screen on, no-op when already on
    if (!canControl() || m_videoSize.isEmpty())
        return done(UnlockResult::NotConnected);

    // Runs `fn` with a fresh lock state, or reports NotConnected if the
    // session changed meanwhile.
    auto check = [this](std::function<void(UnlockResult)> done, std::function<void(const LockState &)> fn) {
        const int gen = m_generation;
        queryLockState([this, gen, done, fn](const LockState &st) {
            if (gen != m_generation || !canControl())
                return done(UnlockResult::NotConnected);
            fn(st);
        });
    };

    check(done, [this, secret, done, check](const LockState &st) {
        // Fail closed: without a reliable reading, never type the secret.
        if (!st.known)
            return done(UnlockResult::Unknown);
        if (st.awake && !st.locked)
            return done(UnlockResult::AlreadyUnlocked);

        // 1. Screen on.
        injectKeycode(KeyDown, AKEYCODE_WAKEUP);
        injectKeycode(KeyUp, AKEYCODE_WAKEUP);
        if (!st.locked)
            return after(600, [done] { done(UnlockResult::Unlocked); }); // no lock screen (or Smart Lock)

        // 2. Swipe up from the bottom to bring up the PIN pad.
        after(700, [this, secret, done, check] {
            const int x = m_videoSize.width() / 2;
            const int y0 = m_videoSize.height() * 85 / 100;
            const int y1 = m_videoSize.height() * 30 / 100;
            constexpr int steps = 12;
            injectTouch(MotionDown, kPointerGenericFinger, {x, y0}, 1.0f);
            for (int i = 1; i <= steps; ++i) {
                after(i * 18, [this, x, y0, y1, i] {
                    injectTouch(i < steps ? MotionMove : MotionUp, kPointerGenericFinger,
                                {x, y0 + (y1 - y0) * i / steps}, i < steps ? 1.0f : 0.0f);
                });
            }
            // 3. Check again right before typing: the swipe may have
            //    dismissed a lock screen without PIN, or something else may
            //    now have the focus. Type only into a visible lock screen.
            after(steps * 18 + 800, [this, secret, done, check] {
                check(done, [this, secret, done, check](const LockState &st) {
                    if (!st.known || !st.awake)
                        return done(UnlockResult::Unknown);
                    if (!st.locked)
                        return done(UnlockResult::Unlocked);   // swipe was enough
                    if (!st.readyForSecret())
                        return done(UnlockResult::Unknown);    // lock screen covered
                    // Key events only: the lock screen does not accept a paste.
                    injectText(secret);
                    after(250, [this, done, check] {
                        injectKeycode(KeyDown, AKEYCODE_ENTER);
                        injectKeycode(KeyUp, AKEYCODE_ENTER);
                        // 4. Result.
                        after(1300, [done, check] {
                            check(done, [done](const LockState &st) {
                                if (!st.known)
                                    return done(UnlockResult::Unknown);
                                done(st.locked ? UnlockResult::StillLocked : UnlockResult::Unlocked);
                            });
                        });
                    });
                });
            });
        });
    });
}

void MirrorSession::setDisplayPower(bool on)
{
    QByteArray b;
    put8(b, SetDisplayPower);
    put8(b, on ? 1 : 0);
    sendControl(b);
}
