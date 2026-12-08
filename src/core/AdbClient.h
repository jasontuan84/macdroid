#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

// Minimal asynchronous wrapper around the `adb` command line tool. Used by
// Screen Mirror, which needs USB debugging (MTP alone gives no screen access).
class AdbClient : public QObject
{
    Q_OBJECT
public:
    struct Device {
        QString serial;
        QString state;   // "device", "unauthorized", "offline", ...
        QString model;   // from `adb devices -l`, may be empty
        bool usb = false; // connected by cable (not ADB over Wi-Fi / TCP)
        bool ready() const { return state == QLatin1String("device"); }
    };
    using Devices = QVector<Device>;

    struct Result {
        int exitCode = -1;
        bool started = false;   // false: adb could not be run at all
        QByteArray out;
        QByteArray err;
        bool ok() const { return started && exitCode == 0; }
        QString message() const;   // trimmed stderr, else stdout
    };

    explicit AdbClient(QObject *parent = nullptr);

    // Full path of adb, or empty if not found. Looks inside the app bundle,
    // then $ANDROID_HOME / $ANDROID_SDK_ROOT, the default Android Studio SDK,
    // Homebrew and $PATH.
    static QString executable();

    // Runs `adb <args>` and calls `done` on the main thread.
    void run(const QStringList &args, std::function<void(const Result &)> done, int timeoutMs = 30000);
    void listDevices(std::function<void(bool adbFound, const Devices &)> done);

    static Devices parseDevices(const QByteArray &output);
};
