#include "ui/MirrorWindow.h"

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

constexpr int kBarHeight = 34 + 8 + 12; // button + capsule padding + bottom margin
constexpr int kViewMargin = 12;   // MirrorView draws the screen 12 px inside its rect

} // namespace

// Donut chart of the phone's storage in the button bar: the ring shows the
// used part, with the used percentage in the middle. Its color follows the
// free space left: green, orange below 25% free, red below 10% free.
class StorageRing : public QWidget
{
public:
    explicit StorageRing(QWidget *parent)
        : QWidget(parent)
    {
        setFixedSize(36, 34);
        clear();
    }

    void setStorage(qint64 total, qint64 free)
    {
        if (total <= 0) {
            clear();
            return;
        }
        m_known = true;
        m_free = double(free) / double(total);
        const QLocale loc;
        setToolTip(MirrorWindow::tr("Phone storage: %1 used of %2 (%3%), %4 free")
                       .arg(loc.formattedDataSize(total - free, 1, QLocale::DataSizeSIFormat),
                            loc.formattedDataSize(total, 0, QLocale::DataSizeSIFormat))
                       .arg(qRound((1 - m_free) * 100))
                       .arg(loc.formattedDataSize(free, 1, QLocale::DataSizeSIFormat)));
        update();
    }

    void clear()
    {
        m_known = false;
        setToolTip(MirrorWindow::tr("Phone storage"));
        update();
    }

    static QColor colorFor(double freeFraction)
    {
        if (freeFraction < 0.10)
            return QColor(255, 69, 58);    // red: less than 10% free
        if (freeFraction < 0.25)
            return QColor(255, 159, 10);   // orange: less than 25% free
        return QColor(48, 209, 88);        // green
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        constexpr qreal kStroke = 3.5;
        const qreal d = 26;
        const QRectF ring(QPointF((width() - d) / 2, (height() - d) / 2) + QPointF(kStroke / 2, kStroke / 2),
                          QSizeF(d - kStroke, d - kStroke));
        QColor track = Glass::secondaryInk(this);
        track.setAlphaF(0.25);
        p.setPen(QPen(track, kStroke));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(ring);
        if (!m_known)
            return;
        const QColor c = colorFor(m_free);
        p.setPen(QPen(c, kStroke, Qt::SolidLine, Qt::RoundCap));
        const double used = 1 - m_free;
        const int span = qMax(1, qRound(used * 360 * 16));
        p.drawArc(ring, 90 * 16, -span);   // clockwise from 12 o'clock
        QFont f = font();
        const int pct = qRound(used * 100);
        f.setPixelSize(pct >= 100 ? 7 : 8);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(Glass::ink(this));
        p.drawText(ring, Qt::AlignCenter, QString::number(pct) + u'%');
    }

private:
    bool m_known = false;
    double m_free = 0;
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

    auto *v = new QVBoxLayout(this);
    // The bar sits flush against the phone screen and the window bottom.
    v->setContentsMargins(0, 0, 0, 12);
    v->setSpacing(0);

    m_stack = new QStackedWidget(this);
    m_view = new MirrorView(m_session, m_stack);
    m_stack->addWidget(m_view);
    m_stack->addWidget(buildStatusPage());
    v->addWidget(m_stack, 1);

    // Phone buttons float in a glass capsule centred below the screen.
    m_side = buildSideBar();
    v->addWidget(m_side, 0, Qt::AlignHCenter);
    setMinimumWidth(m_side->sizeHint().width() + 2 * kViewMargin);
    m_view->installEventFilter(this);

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
    auto *col = new Glass::Group(this, 4);
    auto *v = static_cast<QHBoxLayout *>(col->layout());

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
            {"folder", tr("Open Phone Browser"), [this] { emit browserRequested(); }},
        },
    };
    // The bar is as wide as the phone screen (see updateBarWidth()): spread
    // the buttons with stretches, a wider gap between groups.
    v->setContentsMargins(10, 4, 10, 4);
    bool firstGroup = true;
    for (const auto &group : groups) {
        bool firstButton = true;
        for (const Spec &s : group) {
            if (!firstButton || !firstGroup) {
                v->addSpacing(firstButton ? 8 : 0);
                v->addStretch(firstButton ? 2 : 1);
            }
            firstButton = false;
            auto *b = new Glass::Button(QString::fromLatin1(s.symbol), s.name, col);
            if (qstrcmp(s.symbol, "record.circle") == 0)
                m_recordBtn = b;
            if (qstrcmp(s.symbol, "folder") != 0)
                m_phoneButtons.append(b);
            b->setToolTip(s.name);
            b->setFixedSize(36, 34);
            b->setFocusPolicy(Qt::NoFocus);   // keep the keyboard on the phone view
            const auto action = s.action;
            // Phone Browser works over MTP, without the mirror connection.
            const bool needsPhone = qstrcmp(s.symbol, "folder") != 0;
            connect(b, &QAbstractButton::clicked, this, [this, action, needsPhone] {
                if (!needsPhone || m_session->canControl())
                    action();
            });
            v->addWidget(b, 0, Qt::AlignVCenter);
        }
        firstGroup = false;
    }
    v->addStretch(1);
    m_storage = new StorageRing(col);
    v->addWidget(m_storage, 0, Qt::AlignVCenter);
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
    } else if (!m_storageTimer.isActive()) {
        refreshStorage();
        m_storageTimer.start();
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

bool MirrorWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view && event->type() == QEvent::Resize)
        updateBarWidth();
    return QWidget::eventFilter(watched, event);
}

void MirrorWindow::updateBarWidth()
{
    // Same width as the phone screen drawn above it, never narrower than the buttons.
    const int screenW = qRound(m_view->screenRect().width());
    m_side->setFixedWidth(qMax(m_side->minimumSizeHint().width(), screenW));
}

void MirrorWindow::onVideoSizeChanged(QSize size)
{
    // Resize the window when mirroring starts and when the phone rotates.
    const bool landscape = size.width() > size.height();
    const bool wasLandscape = m_fittedFor.width() > m_fittedFor.height();
    if (m_fittedFor.isEmpty() || landscape != wasLandscape)
        fitToVideo(size);
    m_fittedFor = size;
    updateBarWidth();
    m_view->update();
}

void MirrorWindow::fitToVideo(QSize size)
{
    if (size.isEmpty())
        return;
    QScreen *scr = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect avail = scr->availableGeometry();
    const qreal aspect = qreal(size.width()) / size.height();
    qreal viewH = avail.height() * 0.85 - 2 * kViewMargin - kBarHeight;
    qreal viewW = viewH * aspect;
    const qreal maxW = avail.width() * 0.8 - 2 * kViewMargin;
    if (viewW > maxW) {
        viewW = maxW;
        viewH = viewW / aspect;
    }
    // The button bar may be wider than a narrow portrait screen: never narrower than it.
    const QSize win(qMax(qRound(viewW) + 2 * kViewMargin, minimumWidth()),
                    qRound(viewH) + 2 * kViewMargin + kBarHeight);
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
