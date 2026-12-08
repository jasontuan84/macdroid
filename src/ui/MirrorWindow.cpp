#include "ui/MirrorWindow.h"

#include "app/Theme.h"
#include "core/MirrorSession.h"
#include "ui/GlassWidgets.h"
#include "ui/Icons.h"
#include "ui/MirrorView.h"

#include <QClipboard>
#include <QCloseEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QVBoxLayout>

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

constexpr int kSideWidth = 56;
constexpr int kViewMargin = 12;   // MirrorView draws the screen 12 px inside its rect

// Vertical glass capsule holding the phone buttons.
class SideColumn : public QWidget
{
public:
    explicit SideColumn(QWidget *parent)
        : QWidget(parent)
    {
        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(4, 8, 4, 8);
        v->setSpacing(2);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal radius = r.width() / 2;
        p.setBrush(Glass::fill(this));
        p.setPen(QPen(Glass::border(this), 0.5));
        p.drawRoundedRect(r, radius, radius);
    }
};

} // namespace

MirrorWindow::MirrorWindow(QWidget *parent)
    : QWidget(parent, Qt::Window)
    , m_session(new MirrorSession(this))
{
    setWindowTitle(tr("Screen Mirror"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    resize(460, 860);

    auto *h = new QHBoxLayout(this);
    h->setContentsMargins(0, 0, 12, 0);
    h->setSpacing(0);

    m_stack = new QStackedWidget(this);
    m_view = new MirrorView(m_session, m_stack);
    m_stack->addWidget(m_view);
    m_stack->addWidget(buildStatusPage());
    h->addWidget(m_stack, 1);

    m_side = buildSideBar();
    h->addWidget(m_side, 0, Qt::AlignVCenter);

    connect(m_session, &MirrorSession::stateChanged, this, &MirrorWindow::onStateChanged);
    connect(m_session, &MirrorSession::frameReady, m_view, &MirrorView::setFrame);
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
    auto *col = new SideColumn(this);
    col->setFixedWidth(kSideWidth - 12);
    auto *v = static_cast<QVBoxLayout *>(col->layout());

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
        },
        {
            {"bell", tr("Notifications"), [this] { m_session->expandNotificationPanel(); }},
            {"rotate.right", tr("Rotate"), [this] { m_session->rotateDevice(); }},
            {"camera.viewfinder", tr("Take Screenshot on the Phone"), [this] { pressKey(AKEYCODE_SYSRQ); }},
        },
    };
    bool first = true;
    for (const auto &group : groups) {
        if (!first)
            v->addSpacing(10);
        first = false;
        for (const Spec &s : group) {
            auto *b = new Glass::Button(QString::fromLatin1(s.symbol), s.name, col);
            b->setToolTip(s.name);
            b->setFixedSize(36, 34);
            b->setFocusPolicy(Qt::NoFocus);   // keep the keyboard on the phone view
            const auto action = s.action;
            connect(b, &QAbstractButton::clicked, this, [this, action] {
                if (m_session->canControl())
                    action();
            });
            v->addWidget(b, 0, Qt::AlignHCenter);
        }
    }
    col->setToolTip(tr("Click and drag to swipe. Hold ⌥ while dragging to pinch. Right-click goes Back."));
    return col;
}

QWidget *MirrorWindow::buildStatusPage()
{
    auto *page = new QWidget(this);
    auto *v = new QVBoxLayout(page);
    v->setContentsMargins(24, 24, 12, 24);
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
    m_side->setEnabled(false);
}

void MirrorWindow::onStateChanged()
{
    using State = MirrorSession::State;
    using Problem = MirrorSession::Problem;
    const State st = m_session->state();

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
        m_stack->setCurrentIndex(0);
        m_side->setEnabled(true);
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
    const qreal maxW = avail.width() * 0.8 - kSideWidth - 2 * kViewMargin;
    if (viewW > maxW) {
        viewW = maxW;
        viewH = viewW / aspect;
    }
    const QSize win(qRound(viewW) + 2 * kViewMargin + kSideWidth, qRound(viewH) + 2 * kViewMargin);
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
