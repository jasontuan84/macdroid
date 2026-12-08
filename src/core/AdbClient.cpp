#include "core/AdbClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

AdbClient::AdbClient(QObject *parent)
    : QObject(parent)
{
}

QString AdbClient::Result::message() const
{
    const QString e = QString::fromUtf8(err).trimmed();
    return e.isEmpty() ? QString::fromUtf8(out).trimmed() : e;
}

QString AdbClient::executable()
{
    QStringList candidates;
    // A copy shipped inside the bundle wins (Contents/MacOS/adb).
    candidates << QCoreApplication::applicationDirPath() + QStringLiteral("/adb");
    for (const char *var : {"ANDROID_HOME", "ANDROID_SDK_ROOT"}) {
        const QString root = qEnvironmentVariable(var);
        if (!root.isEmpty())
            candidates << root + QStringLiteral("/platform-tools/adb");
    }
    candidates << QDir::homePath() + QStringLiteral("/Library/Android/sdk/platform-tools/adb")
               << QStringLiteral("/opt/homebrew/bin/adb")
               << QStringLiteral("/usr/local/bin/adb");
    for (const QString &c : candidates) {
        const QFileInfo fi(c);
        if (fi.isFile() && fi.isExecutable())
            return fi.absoluteFilePath();
    }
    // Apps started from Finder get a minimal PATH, so this is the last resort.
    return QStandardPaths::findExecutable(QStringLiteral("adb"));
}

void AdbClient::run(const QStringList &args, std::function<void(const Result &)> done, int timeoutMs)
{
    const QString adb = executable();
    if (adb.isEmpty()) {
        QTimer::singleShot(0, this, [done] { done(Result{}); });
        return;
    }
    auto *proc = new QProcess(this);
    auto *timer = new QTimer(proc);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, proc, [proc] { proc->kill(); });
    auto finish = [proc, done](bool started) {
        Result r;
        r.started = started;
        r.exitCode = started && proc->exitStatus() == QProcess::NormalExit ? proc->exitCode() : -1;
        r.out = proc->readAllStandardOutput();
        r.err = proc->readAllStandardError();
        proc->deleteLater();
        done(r);
    };
    connect(proc, &QProcess::finished, this, [finish] { finish(true); });
    // A crash or timeout kill still emits finished(); only a failed start does not.
    connect(proc, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            finish(false);
    });
    proc->start(adb, args);
    timer->start(timeoutMs);
}

void AdbClient::listDevices(std::function<void(bool, const Devices &)> done)
{
    if (executable().isEmpty()) {
        QTimer::singleShot(0, this, [done] { done(false, {}); });
        return;
    }
    // The first call also starts the adb server, which can take a few seconds.
    run({QStringLiteral("devices"), QStringLiteral("-l")}, [done](const Result &r) {
        done(r.started, r.ok() ? parseDevices(r.out) : Devices{});
    });
}

AdbClient::Devices AdbClient::parseDevices(const QByteArray &output)
{
    // List of devices attached
    // R5CT1234ABC            device usb:1-1 product:x model:ROG_Phone6 device:y transport_id:1
    // 0123456789ABCDEF       unauthorized usb:1-2 transport_id:2
    Devices list;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &raw : lines) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("List of devices")) || line.startsWith(QLatin1Char('*')))
            continue;
        const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (parts.size() < 2)
            continue;
        Device d;
        d.serial = parts.at(0);
        d.state = parts.at(1);
        for (const QString &p : parts) {
            if (p.startsWith(QLatin1String("model:")))
                d.model = p.mid(6).replace(QLatin1Char('_'), QLatin1Char(' '));
            else if (p.startsWith(QLatin1String("usb:")))
                d.usb = true;
        }
        list.append(d);
    }
    return list;
}
