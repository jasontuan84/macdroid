#include "ui/MirrorWindow.h"

#include "app/Settings.h"
#include "app/Theme.h"
#include "core/MirrorSession.h"
#include "platform/AudioPlayer.h"
#include "platform/MacPlatform.h"
#include "platform/ScreenRecorder.h"
#include "ui/GlassWidgets.h"
#include "ui/Icons.h"
#include "ui/MirrorView.h"

#include <QClipboard>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QShortcut>
#include <QStandardPaths>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QPainter>
#include <QLocale>

namespace {

// android.view.KeyEvent key codes for the side buttons.
enum : int {
    AKEYCODE_HOME = 3,
    AKEYCODE_BACK = 4,
    AKEYCODE_VOLUME_UP = 24,
    AKEYCODE_VOLUME_DOWN = 25,
    AKEYCODE_POWER = 26,
    AKEYCODE_SYSRQ = 120,      // takes a screenshot on the phone
    AKEYCODE_APP_SWITCH = 187, // recent apps
};

constexpr int kBarWidth = 4 + 36 + 4 + 12; // capsule padding + button + right margin
constexpr int kViewMargin = 12;   // MirrorView draws the screen 12 px inside its rect

} // namespace

// Phone battery in the button column: a battery icon with the charge below
// it. A bolt shows while it charges; red at 20% or less when not charging.
class BatteryBadge : public QWidget
{
public:
    using State = MirrorSession::BatteryState;

    explicit BatteryBadge(QWidget *parent)
        : QWidget(parent)
    {
        setFixedSize(36, 36);
        clear();
    }

    void setBattery(const State &b)
    {
        if (b.percent < 0) {
            clear();
            return;
        }
        m_state = b;
        QString status;
        switch (b.status) {
        case State::Status::Charging: status = MirrorWindow::tr("charging"); break;
        case State::Status::Full: status = MirrorWindow::tr("fully charged"); break;
        case State::Status::NotCharging: status = MirrorWindow::tr("plugged in, not charging"); break;
        case State::Status::Discharging: status = MirrorWindow::tr("on battery"); break;
        case State::Status::Unknown: break;
        }
        setToolTip(status.isEmpty() ? MirrorWindow::tr("Phone battery: %1%").arg(b.percent)
                                    : MirrorWindow::tr("Phone battery: %1%, %2").arg(b.percent).arg(status));
        update();
    }

    void clear()
    {
        m_state = {};
        setToolTip(MirrorWindow::tr("Phone battery"));
        update();
    }

private:
    bool charging() const
    {
        return m_state.status == State::Status::Charging || m_state.status == State::Status::Full;
    }

    QString symbol() const
    {
        if (m_state.percent < 0)
            return QStringLiteral("battery.0percent");
        if (charging())
            return QStringLiteral("battery.100percent.bolt");
        const int p = m_state.percent;
        if (p >= 88)
            return QStringLiteral("battery.100percent");
        if (p >= 63)
            return QStringLiteral("battery.75percent");
        if (p >= 38)
            return QStringLiteral("battery.50percent");
        if (p >= 13)
            return QStringLiteral("battery.25percent");
        return QStringLiteral("battery.0percent");
    }

    QColor color() const
    {
        if (m_state.percent < 0)
            return Glass::secondaryInk(this);
        if (charging())
            return QColor(48, 209, 88);    // green while charging or full
        if (m_state.percent <= 20)
            return QColor(255, 69, 58);    // red: low and not charging
        return Glass::ink(this);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor c = color();
        const QPixmap icon = Icons::symbol(symbol(), 14, c, devicePixelRatioF());
        const QSizeF isz = icon.deviceIndependentSize();
        p.drawPixmap(QPointF((width() - isz.width()) / 2, 2), icon);
        QFont f = font();
        f.setPixelSize(9);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(c);
        const QRectF textRect(0, 2 + isz.height(), width(), height() - 2 - isz.height());
        p.drawText(textRect, Qt::AlignHCenter | Qt::AlignVCenter,
                   m_state.percent < 0 ? QStringLiteral("–") : QString::number(m_state.percent) + u'%');
    }

private:
    State m_state;
};

// Phone storage in the button column: a drive icon with the free space
// below it. Both turn orange below 25% free and red below 10% free.
class StorageBadge : public QWidget
{
public:
    explicit StorageBadge(QWidget *parent)
        : QWidget(parent)
    {
        setFixedSize(36, 36);
        clear();
    }

    void setStorage(qint64 total, qint64 free)
    {
        if (total <= 0) {
            clear();
            return;
        }
        m_known = true;
        m_freeFraction = double(free) / double(total);
        m_freeText = compactSize(free);
        const QLocale loc;
        setToolTip(MirrorWindow::tr("Phone storage: %1 used of %2 (%3%), %4 free")
                       .arg(loc.formattedDataSize(total - free, 1, QLocale::DataSizeSIFormat),
                            loc.formattedDataSize(total, 0, QLocale::DataSizeSIFormat))
                       .arg(qRound((1 - m_freeFraction) * 100))
                       .arg(loc.formattedDataSize(free, 1, QLocale::DataSizeSIFormat)));
        update();
    }

    void clear()
    {
        m_known = false;
        m_freeText.clear();
        setToolTip(MirrorWindow::tr("Phone storage"));
        update();
    }

private:
    // Short enough for the 36 px column: "128 GB", "9.5 GB", "850 MB".
    static QString compactSize(qint64 bytes)
    {
        const QLocale loc;
        const auto fmt = [&loc](double v, const char *unit) {
            return loc.toString(v, 'f', v < 10 ? 1 : 0) + u' ' + QLatin1StringView(unit);
        };
        if (bytes >= 1000LL * 1000 * 1000 * 1000)
            return fmt(bytes / 1e12, "TB");
        if (bytes >= 1000LL * 1000 * 1000)
            return fmt(bytes / 1e9, "GB");
        return fmt(bytes / 1e6, "MB");
    }

    QColor color() const
    {
        if (!m_known)
            return Glass::secondaryInk(this);
        if (m_freeFraction < 0.10)
            return QColor(255, 69, 58);    // red: less than 10% free
        if (m_freeFraction < 0.25)
            return QColor(255, 159, 10);   // orange: less than 25% free
        return Glass::ink(this);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor c = color();
        const QPixmap icon = Icons::symbol(QStringLiteral("internaldrive"), 14, c, devicePixelRatioF());
        const QSizeF isz = icon.deviceIndependentSize();
        p.drawPixmap(QPointF((width() - isz.width()) / 2, 2), icon);
        QFont f = font();
        f.setPixelSize(9);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(c);
        const QRectF textRect(0, 2 + isz.height(), width(), height() - 2 - isz.height());
        p.drawText(textRect, Qt::AlignHCenter | Qt::AlignVCenter, m_known ? m_freeText : QStringLiteral("–"));
    }

private:
    bool m_known = false;
    double m_freeFraction = 0;
    QString m_freeText;
};

MirrorWindow::MirrorWindow(QWidget *parent)
    : QWidget(parent, Qt::Window)
    , m_session(new MirrorSession(this))
    , m_recorder(std::make_unique<ScreenRecorder>())
    , m_audio(std::make_unique<AudioPlayer>())
{
    setWindowTitle(tr("Screen Mirror"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    resize(460, 860);

    auto *h = new QHBoxLayout(this);
    // The bar sits right of the phone screen, its top level with the
    // screen's top (MirrorView draws the screen kViewMargin inside).
    h->setContentsMargins(0, kViewMargin, 12, kViewMargin);
    h->setSpacing(0);

    m_stack = new QStackedWidget(this);
    m_view = new MirrorView(m_session, m_stack);
    m_stack->addWidget(m_view);
    m_stack->addWidget(buildStatusPage());
    h->addWidget(m_stack, 1);

    // Phone buttons float in a glass column at the top right, beside the screen.
    m_side = buildSideBar();
    h->addWidget(m_side, 0, Qt::AlignTop);
    setMinimumHeight(m_side->sizeHint().height() + 2 * kViewMargin);

    connect(m_session, &MirrorSession::stateChanged, this, &MirrorWindow::onStateChanged);
    connect(m_session, &MirrorSession::frameReady, m_view, &MirrorView::setFrame);
    connect(m_session, &MirrorSession::frameReady, this, [this](const QImage &frame) {
        if (m_recorder->isRecording())
            m_recorder->addFrame(frame);
    });
    // Phone audio (Android 11+): while mirroring the phone's speaker is
    // silent, so it plays on the Mac, and goes into recordings.
    connect(m_session, &MirrorSession::audioAvailableChanged, this, [this](bool on) {
        if (on)
            m_audio->start();
        else
            m_audio->stop();
    });
    connect(m_session, &MirrorSession::audioReceived, this, [this](const QByteArray &pcm) {
        m_audio->push(pcm);
        if (m_recorder->isRecording())
            m_recorder->addAudio(pcm);
    });

    // Free space changes slowly; a df every 30 s is enough.
    m_storageTimer.setInterval(30000);
    connect(&m_storageTimer, &QTimer::timeout, this, &MirrorWindow::refreshStorage);
    // The battery changes faster, and the charge state when the cable or a
    // charge limit changes: every 10 s.
    m_batteryTimer.setInterval(10000);
    connect(&m_batteryTimer, &QTimer::timeout, this, &MirrorWindow::refreshBattery);

    // ⇧⌘R starts / stops recording (MirrorView lets this shortcut through).
    auto *rec = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+R")), this);
    connect(rec, &QShortcut::activated, this, &MirrorWindow::toggleRecording);
    m_recordTick.setInterval(250);
    connect(&m_recordTick, &QTimer::timeout, this, [this] { m_view->setRecordingTime(m_recorder->elapsedMs()); });
    connect(m_session, &MirrorSession::videoSizeChanged, this, &MirrorWindow::onVideoSizeChanged);
    connect(m_session, &MirrorSession::clipboardReceived, this, [](const QString &text) {
        if (!text.isEmpty())
            QGuiApplication::clipboard()->setText(text);
    });

    // While waiting for the user to enable or allow USB debugging, check
    // again every two seconds so the mirror appears as soon as it can.
    m_pollTimer.setInterval(2000);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] {
        if (isVisible() && m_session->state() == MirrorSession::State::Failed)
            start();
    });

    onStateChanged();
}

MirrorWindow::~MirrorWindow() = default;

QWidget *MirrorWindow::buildSideBar()
{
    auto *col = new Glass::Group(this, 4, Qt::Vertical);
    auto *v = static_cast<QBoxLayout *>(col->layout());

    struct Spec {
        const char *symbol;
        QString name;
        std::function<void()> action;
    };
    const QList<Spec> groups[] = {
        {
            {"chevron.backward", tr("Back"), [this] { pressKey(AKEYCODE_BACK); }},
            {"circle", tr("Home"), [this] { pressKey(AKEYCODE_HOME); }},
            {"square.on.square", tr("Recent Apps"), [this] { pressKey(AKEYCODE_APP_SWITCH); }},
        },
        {
            {"speaker.wave.3", tr("Volume Up"), [this] { pressKey(AKEYCODE_VOLUME_UP); }},
            {"speaker.wave.1", tr("Volume Down"), [this] { pressKey(AKEYCODE_VOLUME_DOWN); }},
            {"power", tr("Power"), [this] { pressKey(AKEYCODE_POWER); }},
            {"lock.open", tr("Unlock Phone (⌥-click to enter a different PIN)"), [this] { unlockClicked(); }},
        },
        {
            {"bell", tr("Notifications"), [this] { m_session->expandNotificationPanel(); }},
            {"rotate.right", tr("Rotate"), [this] { m_session->rotateDevice(); }},
            {"camera.viewfinder", tr("Take Screenshot (saved on the phone and the Desktop)"), [this] { takeScreenshot(); }},
            {"record.circle", tr("Record Screen (⇧⌘R)"), [this] { toggleRecording(); }},
        },
        {
            {"pin", tr("Keep on Top"), [this] { setOnTop(!Settings::mirrorOnTop()); }},
            {"folder", tr("Open Phone Browser"), [this] { emit browserRequested(); }},
        },
    };
    // A compact column: buttons stacked tightly, a wider gap between groups.
    v->setContentsMargins(4, 8, 4, 8);
    bool firstGroup = true;
    for (const auto &group : groups) {
        bool firstButton = true;
        for (const Spec &s : group) {
            if (!firstButton || !firstGroup)
                v->addSpacing(firstButton ? 10 : 2);
            firstButton = false;
            auto *b = new Glass::Button(QString::fromLatin1(s.symbol), s.name, col);
            if (qstrcmp(s.symbol, "record.circle") == 0)
                m_recordBtn = b;
            // Phone Browser (MTP) and Keep on Top work without the mirror connection.
            const bool needsPhone = qstrcmp(s.symbol, "folder") != 0 && qstrcmp(s.symbol, "pin") != 0;
            if (qstrcmp(s.symbol, "pin") == 0) {
                m_onTopBtn = b;
                b->setCheckable(true);
            }
            if (needsPhone)
                m_phoneButtons.append(b);
            b->setToolTip(s.name);
            b->setFixedSize(36, 34);
            b->setFocusPolicy(Qt::NoFocus);   // keep the keyboard on the phone view
            const auto action = s.action;
            connect(b, &QAbstractButton::clicked, this, [this, action, needsPhone] {
                if (!needsPhone || m_session->canControl())
                    action();
            });
            v->addWidget(b, 0, Qt::AlignHCenter);
        }
        firstGroup = false;
    }
    v->addSpacing(10);
    m_battery = new BatteryBadge(col);
    v->addWidget(m_battery, 0, Qt::AlignHCenter);
    v->addSpacing(4);
    m_storage = new StorageBadge(col);
    v->addWidget(m_storage, 0, Qt::AlignHCenter);
    updateOnTopButton();
    col->setToolTip(tr("Click and drag to swipe. Hold ⌥ while dragging to pinch. Right-click goes Back."));
    return col;
}

QWidget *MirrorWindow::buildStatusPage()
{
    auto *page = new QWidget(this);
    auto *v = new QVBoxLayout(page);
    v->setContentsMargins(24, 24, 24, 12);
    v->addStretch(1);
    m_stIcon = new QLabel(page);
    m_stIcon->setAlignment(Qt::AlignCenter);
    v->addWidget(m_stIcon);
    m_stTitle = new QLabel(page);
    m_stTitle->setAlignment(Qt::AlignCenter);
    m_stTitle->setWordWrap(true);
    QFont tf = m_stTitle->font();
    tf.setPointSizeF(tf.pointSizeF() + 4);
    tf.setWeight(QFont::Bold);
    m_stTitle->setFont(tf);
    v->addSpacing(8);
    v->addWidget(m_stTitle);
    m_stBody = new QLabel(page);
    m_stBody->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_stBody->setWordWrap(true);
    m_stBody->setTextFormat(Qt::RichText);
    m_stBody->setTextInteractionFlags(Qt::TextSelectableByMouse);
    Theme::setSecondary(m_stBody, 0.7);
    v->addSpacing(6);
    v->addWidget(m_stBody);
    m_stRetry = new QPushButton(tr("Try Again"), page);
    m_stRetry->setDefault(true);
    connect(m_stRetry, &QPushButton::clicked, this, &MirrorWindow::start);
    v->addSpacing(12);
    v->addWidget(m_stRetry, 0, Qt::AlignHCenter);
    v->addStretch(2);
    return page;
}

void MirrorWindow::showAndStart()
{
    show();
    raise();
    activateWindow();
    if (m_session->state() != MirrorSession::State::Streaming && m_session->state() != MirrorSession::State::Starting)
        start();
    m_view->setFocus();
}

void MirrorWindow::start()
{
    m_session->start(m_preferredSerial);
}

void MirrorWindow::usbDevicesChanged()
{
    if (!isVisible())
        return;
    if (m_session->state() == MirrorSession::State::Failed)
        QTimer::singleShot(1500, this, [this] {
            if (isVisible() && m_session->state() == MirrorSession::State::Failed)
                start();
        });
}

void MirrorWindow::pressKey(int keycode)
{
    m_session->injectKeycode(MirrorSession::KeyDown, keycode);
    m_session->injectKeycode(MirrorSession::KeyUp, keycode);
}

void MirrorWindow::showStatus(const QString &symbol, const QString &title, const QString &body, bool retry)
{
    const qreal dpr = devicePixelRatioF();
    m_stIcon->setPixmap(Icons::symbol(symbol, 44, Glass::secondaryInk(this), dpr, -1));
    m_stTitle->setText(title);
    m_stBody->setText(body);
    m_stBody->setVisible(!body.isEmpty());
    m_stRetry->setVisible(retry);
    m_stack->setCurrentIndex(1);
    setControlsEnabled(false);
}

void MirrorWindow::setControlsEnabled(bool on)
{
    for (QAbstractButton *b : std::as_const(m_phoneButtons))
        b->setEnabled(on);
}

void MirrorWindow::refreshStorage()
{
    QPointer<MirrorWindow> self(this);
    m_session->queryStorage([self](qint64 total, qint64 free) {
        if (self && self->m_session->state() == MirrorSession::State::Streaming)
            self->m_storage->setStorage(total, free);
    });
}

void MirrorWindow::refreshBattery()
{
    QPointer<MirrorWindow> self(this);
    m_session->queryBattery([self](const MirrorSession::BatteryState &b) {
        if (self && self->m_session->state() == MirrorSession::State::Streaming)
            self->m_battery->setBattery(b);
    });
}

void MirrorWindow::onStateChanged()
{
    using State = MirrorSession::State;
    using Problem = MirrorSession::Problem;
    const State st = m_session->state();
    // Disconnected or closed: keep what was recorded so far.
    if (st != State::Streaming && m_recorder->isRecording())
        stopRecording();
    if (st != State::Streaming) {
        m_audio->stop();
        m_storageTimer.stop();
        m_storage->clear();
        m_batteryTimer.stop();
        m_battery->clear();
    } else if (!m_storageTimer.isActive()) {
        refreshStorage();
        m_storageTimer.start();
        refreshBattery();
        m_batteryTimer.start();
    }

    const QString name = m_session->deviceName();
    setWindowTitle(name.isEmpty() ? tr("Screen Mirror") : tr("%1 · Screen Mirror").arg(name));

    // Keep polling quietly while a waiting page is shown.
    const bool waiting = st == State::Failed
        && (m_session->problem() == Problem::NoDevice || m_session->problem() == Problem::Unauthorized
            || m_session->problem() == Problem::Offline);
    if (waiting)
        m_pollTimer.start();
    else if (st != State::Starting)
        m_pollTimer.stop();

    switch (st) {
    case State::Idle:
        m_view->clearFrame();
        showStatus(QStringLiteral("smartphone"), tr("Screen Mirror"), QString(), true);
        break;
    case State::Starting:
        // A poll restarting in the background must not flash "Connecting".
        if (m_pollTimer.isActive() && m_stack->currentIndex() == 1)
            break;
        m_view->clearFrame();
        showStatus(QStringLiteral("smartphone"), tr("Connecting to the phone…"), QString(), false);
        break;
    case State::Streaming:
        m_unlocking = false;
        m_stack->setCurrentIndex(0);
        setControlsEnabled(true);
        m_view->setFocus();
        break;
    case State::Failed: {
        m_view->clearFrame();
        const QString steps = QStringLiteral("<ol style=\"margin-left:-20px\"><li>%1</li><li>%2</li><li>%3</li></ol>");
        switch (m_session->problem()) {
        case Problem::AdbMissing:
            showStatus(QStringLiteral("wrench.and.screwdriver"), tr("Android Platform Tools needed"),
                       tr("Screen Mirror uses <b>adb</b> from the Android SDK Platform Tools. Install them, then "
                          "click Try Again:<br><br><code>brew install --cask android-platform-tools</code><br><br>"
                          "Android Studio also installs them."),
                       true);
            break;
        case Problem::NoDevice:
            showStatus(QStringLiteral("cable.connector"), tr("Turn on USB debugging"),
                       tr("Screen Mirror needs USB debugging. File transfer alone is not enough.")
                           + steps.arg(tr("On the phone, open <b>Settings › About phone</b> and tap "
                                          "<b>Build number</b> seven times."),
                                       tr("Open <b>Settings › System › Developer options</b> and turn on "
                                          "<b>USB debugging</b>."),
                                       tr("Connect the phone with a USB cable and tap <b>Allow</b> on the phone.")),
                       true);
            break;
        case Problem::Unauthorized:
            showStatus(QStringLiteral("lock.iphone"), tr("Allow USB debugging on the phone"),
                       tr("Unlock the phone and tap <b>Allow</b> in the <i>Allow USB debugging?</i> dialog. "
                          "Select <i>Always allow from this computer</i> to skip this step next time.<br><br>"
                          "If the dialog does not appear, unplug the phone and plug it in again."),
                       true);
            break;
        case Problem::Offline:
            showStatus(QStringLiteral("exclamationmark.triangle"), tr("The phone is not responding"),
                       tr("Unplug the phone and plug it in again. If that does not help, turn USB debugging "
                          "off and on again in Developer options."),
                       true);
            break;
        case Problem::ServerFailed:
            showStatus(QStringLiteral("exclamationmark.triangle"), tr("Screen Mirror could not start"),
                       m_session->detail().toHtmlEscaped(), true);
            break;
        case Problem::Disconnected:
        case Problem::None:
            showStatus(QStringLiteral("cable.connector.slash"), tr("The phone was disconnected"),
                       tr("Connect the phone again and click Try Again."), true);
            break;
        }
        break;
    }
    }
}

void MirrorWindow::unlockClicked()
{
    if (m_unlocking)
        return;
    // Builds before serial+model keys stored the secret under the bare serial.
    MacPlatform::deleteUnlockSecret(m_session->serial());
    // Saved secrets are only replayed for this exact phone on a USB cable.
    const QString key = m_session->unlockSecretKey();
    const QString saved = key.isEmpty() ? QString() : MacPlatform::readUnlockSecret(key);
    const bool alt = QGuiApplication::keyboardModifiers() & Qt::AltModifier;
    if (!saved.isEmpty() && !alt)
        runUnlock(saved, true);
    else
        askAndUnlock(QString());
}

void MirrorWindow::askAndUnlock(const QString &error)
{
    const QString serial = m_session->unlockSecretKey();   // empty: never save (not on USB)
    const bool hasSaved = !serial.isEmpty() && !MacPlatform::readUnlockSecret(serial).isEmpty();
    const QString name = m_session->deviceName().isEmpty() ? tr("the phone") : m_session->deviceName();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Unlock Phone"));
    dlg.setWindowModality(Qt::WindowModal);   // sheet on macOS
    auto *v = new QVBoxLayout(&dlg);
    auto *title = new QLabel(tr("Unlock %1").arg(name), &dlg);
    QFont tf = title->font();
    tf.setWeight(QFont::Bold);
    title->setFont(tf);
    v->addWidget(title);
    auto *info = new QLabel(tr("Enter the PIN or password of the phone. MacDroid wakes the phone, opens the lock "
                               "screen and types it for you. Android hides the PIN pad from the mirror, so you "
                               "will not see it on the Mac."), &dlg);
    info->setWordWrap(true);
    info->setFixedWidth(340);
    Theme::setSecondary(info, 0.7);
    v->addWidget(info);
    if (!error.isEmpty()) {
        auto *err = new QLabel(error, &dlg);
        err->setWordWrap(true);
        err->setFixedWidth(340);
        err->setStyleSheet(QStringLiteral("color: #d70015;"));
        v->addWidget(err);
    }
    auto *field = new QLineEdit(&dlg);
    field->setEchoMode(QLineEdit::Password);
    field->setPlaceholderText(tr("PIN or password"));
    field->setAttribute(Qt::WA_MacShowFocusRect, true);
    v->addWidget(field);
    auto *remember = new QCheckBox(tr("Remember in my Keychain for this phone"), &dlg);
    remember->setChecked(!serial.isEmpty());
    remember->setVisible(!serial.isEmpty());
    remember->setToolTip(tr("Next time, one click on the lock button unlocks the phone."));
    v->addWidget(remember);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Unlock"));
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    connect(field, &QLineEdit::textChanged, &dlg, [buttons](const QString &t) {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!t.isEmpty());
    });
    if (hasSaved) {
        QPushButton *forget = buttons->addButton(tr("Forget Saved PIN"), QDialogButtonBox::DestructiveRole);
        connect(forget, &QPushButton::clicked, &dlg, [&dlg, serial, this] {
            MacPlatform::deleteUnlockSecret(serial);
            m_view->showToast(tr("Saved PIN removed"));
            dlg.reject();
        });
    }
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    v->addWidget(buttons);
    field->setFocus();

    if (dlg.exec() != QDialog::Accepted || field->text().isEmpty()) {
        m_view->setFocus();
        return;
    }
    const QString secret = field->text();
    field->clear();
    if (!serial.isEmpty()) {
        if (remember->isChecked())
            MacPlatform::saveUnlockSecret(serial, secret);
        else
            MacPlatform::deleteUnlockSecret(serial);
    }
    m_view->setFocus();
    runUnlock(secret, false);
}

void MirrorWindow::runUnlock(const QString &secret, bool usedSaved)
{
    if (!m_session->canControl())
        return;
    m_unlocking = true;
    m_view->showToast(tr("Unlocking…"), 10000);
    QPointer<MirrorWindow> self(this);
    m_session->unlock(secret, [self, usedSaved](MirrorSession::UnlockResult r) {
        if (!self)
            return;
        self->m_unlocking = false;
        using R = MirrorSession::UnlockResult;
        switch (r) {
        case R::AlreadyUnlocked:
            self->m_view->showToast(tr("The phone is already unlocked"));
            break;
        case R::Unlocked:
            self->m_view->showToast(tr("Phone unlocked"));
            break;
        case R::Unknown:
            self->m_view->showToast(tr("Could not confirm the lock screen. Unlock the phone by hand if needed."), 4000);
            break;
        case R::StillLocked:
            self->m_view->showToast(QString(), 1);
            self->askAndUnlock(usedSaved ? tr("The saved PIN did not unlock the phone. Enter it again.")
                                         : tr("The phone is still locked. Check the PIN and try again."));
            break;
        case R::NotConnected:
            self->m_view->showToast(QString(), 1);
            break;
        }
    });
}

void MirrorWindow::toggleRecording()
{
    if (m_recorder->isRecording())
        stopRecording();
    else
        startRecording();
}

// A new file on the Desktop: "<phone> <kind> yyyy-MM-dd HH.mm.ss.<ext>",
// with " 2", " 3"... if that name is taken.
QString MirrorWindow::desktopFile(const QString &kind, const QString &extension) const
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/Desktop");
    QDir().mkpath(dir);
    QString name = m_session->deviceName().isEmpty() ? QStringLiteral("Android") : m_session->deviceName();
    name.replace(QLatin1Char('/'), QLatin1Char('-')).replace(QLatin1Char(':'), QLatin1Char('-'));
    const QString base = QStringLiteral("%1/%2 %3 %4")
        .arg(dir, name, kind, QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH.mm.ss")));
    QString file = base + u'.' + extension;
    for (int i = 2; QFileInfo::exists(file); ++i)
        file = QStringLiteral("%1 %2.%3").arg(base).arg(i).arg(extension);
    return file;
}

void MirrorWindow::takeScreenshot()
{
    // The phone saves its own screenshot (Pictures/Screenshots)...
    pressKey(AKEYCODE_SYSRQ);
    // ...and the Mac keeps the frame on screen, at the phone's resolution.
    const QImage frame = m_view->currentFrame();
    if (frame.isNull())
        return;
    const QString file = desktopFile(QStringLiteral("Screenshot"), QStringLiteral("png"));
    if (frame.save(file, "PNG"))
        m_view->showToast(tr("Screenshot saved on the phone and the Desktop"), 3000);
    else
        m_view->showToast(tr("Could not save the screenshot on the Desktop"), 4000);
}

void MirrorWindow::startRecording()
{
    if (!m_session->canControl() || m_session->videoSize().isEmpty())
        return;
    const QString file = desktopFile(QStringLiteral("Recording"), QStringLiteral("mp4"));

    QString error;
    if (!m_recorder->start(file, m_session->videoSize(), m_session->audioAvailable(), &error)) {
        m_view->showToast(tr("Could not start recording: %1").arg(error), 4000);
        return;
    }
    // Start with the frame on screen: a still phone sends no new frames.
    m_recorder->addFrame(m_view->currentFrame());
    m_view->setRecordingTime(0);
    m_recordTick.start();
    updateRecordButton();
}

void MirrorWindow::stopRecording()
{
    if (!m_recorder->isRecording())
        return;
    m_recordTick.stop();
    m_view->setRecordingTime(-1);
    QPointer<MirrorWindow> self(this);
    m_recorder->stop([self](bool ok, const QString &path, const QString &error) {
        const QString fileName = QFileInfo(path).fileName();
        if (ok)
            MacPlatform::postNotification(tr("Screen recording saved"), tr("%1 on the Desktop").arg(fileName));
        if (!self)
            return;
        if (ok)
            self->m_view->showToast(tr("Saved to the Desktop"), 3500);
        else if (!error.isEmpty())
            self->m_view->showToast(tr("Could not save the recording: %1").arg(error), 5000);
    });
    updateRecordButton();
}

void MirrorWindow::updateRecordButton()
{
    if (!m_recordBtn)
        return;
    const bool on = m_recorder->isRecording();
    m_recordBtn->setSymbol(on ? QStringLiteral("stop.circle") : QStringLiteral("record.circle"));
    const QString tip = on ? tr("Stop Recording (⇧⌘R)") : tr("Record Screen (⇧⌘R)");
    m_recordBtn->setToolTip(tip);
    m_recordBtn->setAccessibleName(tip);
}

void MirrorWindow::setOnTop(bool on)
{
    Settings::setMirrorOnTop(on);
    MacPlatform::setWindowOnTop(this, on);
    updateOnTopButton();
}

void MirrorWindow::updateOnTopButton()
{
    if (!m_onTopBtn)
        return;
    const bool on = Settings::mirrorOnTop();
    m_onTopBtn->setChecked(on);
    m_onTopBtn->setSymbol(on ? QStringLiteral("pin.fill") : QStringLiteral("pin"));
    const QString tip = on ? tr("Stop Keeping on Top") : tr("Keep on Top");
    m_onTopBtn->setToolTip(tip);
    m_onTopBtn->setAccessibleName(tip);
}

void MirrorWindow::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    // The native window may be new after a hide; apply the saved level again.
    if (!e->spontaneous())
        MacPlatform::setWindowOnTop(this, Settings::mirrorOnTop());
}

void MirrorWindow::onVideoSizeChanged(QSize size)
{
    // Resize the window when mirroring starts and when the phone rotates.
    const bool landscape = size.width() > size.height();
    const bool wasLandscape = m_fittedFor.width() > m_fittedFor.height();
    if (m_fittedFor.isEmpty() || landscape != wasLandscape)
        fitToVideo(size);
    m_fittedFor = size;
    m_view->update();
}

void MirrorWindow::fitToVideo(QSize size)
{
    if (size.isEmpty())
        return;
    QScreen *scr = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect avail = scr->availableGeometry();
    const qreal aspect = qreal(size.width()) / size.height();
    qreal viewH = avail.height() * 0.85 - 2 * kViewMargin;
    qreal viewW = viewH * aspect;
    const qreal maxW = avail.width() * 0.8 - 2 * kViewMargin - kBarWidth;
    if (viewW > maxW) {
        viewW = maxW;
        viewH = viewW / aspect;
    }
    // The button column may be taller than a short landscape screen: never shorter than it.
    const QSize win(qRound(viewW) + 2 * kViewMargin + kBarWidth,
                    qMax(qRound(viewH) + 2 * kViewMargin, minimumHeight()));
    const QPoint center = isVisible() ? geometry().center() : avail.center();
    QRect g(QPoint(0, 0), win);
    g.moveCenter(center);
    // Stay on screen.
    g.moveLeft(qBound(avail.left(), g.left(), qMax(avail.left(), avail.right() - g.width())));
    g.moveTop(qBound(avail.top(), g.top(), qMax(avail.top(), avail.bottom() - g.height())));
    setGeometry(g);
}

void MirrorWindow::closeEvent(QCloseEvent *e)
{
    m_session->stop();
    e->accept();
}

void MirrorWindow::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    if (!isMinimized()) {
        m_pollTimer.stop();
        m_session->stop();
        m_fittedFor = {};
        emit windowHidden();
    }
}
