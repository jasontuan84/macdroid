#include "ui/MirrorView.h"

#include "core/MirrorSession.h"
#include "ui/GlassWidgets.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

namespace {

// android.view.KeyEvent constants.
enum AndroidKey {
    AKEYCODE_HOME = 3,
    AKEYCODE_0 = 7,
    AKEYCODE_DPAD_UP = 19,
    AKEYCODE_DPAD_DOWN = 20,
    AKEYCODE_DPAD_LEFT = 21,
    AKEYCODE_DPAD_RIGHT = 22,
    AKEYCODE_A = 29,
    AKEYCODE_TAB = 61,
    AKEYCODE_ENTER = 66,
    AKEYCODE_DEL = 67,
    AKEYCODE_PAGE_UP = 92,
    AKEYCODE_PAGE_DOWN = 93,
    AKEYCODE_ESCAPE = 111,
    AKEYCODE_FORWARD_DEL = 112,
    AKEYCODE_MOVE_HOME = 122,
    AKEYCODE_MOVE_END = 123,
};

enum AndroidMeta {
    AMETA_SHIFT_ON = 0x1 | 0x40,     // SHIFT_ON | SHIFT_LEFT_ON
    AMETA_ALT_ON = 0x2 | 0x10,       // ALT_ON | ALT_LEFT_ON
    AMETA_CTRL_ON = 0x1000 | 0x2000, // CTRL_ON | CTRL_LEFT_ON
};

// Keys that are not text: editing, navigation.
int specialKeycode(int qtKey)
{
    switch (qtKey) {
    case Qt::Key_Return:
    case Qt::Key_Enter: return AKEYCODE_ENTER;
    case Qt::Key_Backspace: return AKEYCODE_DEL;
    case Qt::Key_Delete: return AKEYCODE_FORWARD_DEL;
    case Qt::Key_Tab:
    case Qt::Key_Backtab: return AKEYCODE_TAB;
    case Qt::Key_Escape: return AKEYCODE_ESCAPE;
    case Qt::Key_Left: return AKEYCODE_DPAD_LEFT;
    case Qt::Key_Right: return AKEYCODE_DPAD_RIGHT;
    case Qt::Key_Up: return AKEYCODE_DPAD_UP;
    case Qt::Key_Down: return AKEYCODE_DPAD_DOWN;
    case Qt::Key_Home: return AKEYCODE_MOVE_HOME;
    case Qt::Key_End: return AKEYCODE_MOVE_END;
    case Qt::Key_PageUp: return AKEYCODE_PAGE_UP;
    case Qt::Key_PageDown: return AKEYCODE_PAGE_DOWN;
    default: return 0;
    }
}

// Letters and digits, for ⌘/⌃ shortcuts sent as Ctrl+key.
int letterKeycode(int qtKey)
{
    if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z)
        return AKEYCODE_A + (qtKey - Qt::Key_A);
    if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9)
        return AKEYCODE_0 + (qtKey - Qt::Key_0);
    return 0;
}

int metaState(Qt::KeyboardModifiers mods)
{
    int m = 0;
    if (mods & Qt::ShiftModifier)
        m |= AMETA_SHIFT_ON;
    if (mods & Qt::AltModifier)
        m |= AMETA_ALT_ON;
    return m;
}

// On macOS Qt maps ⌘ to ControlModifier and ⌃ to MetaModifier.
constexpr Qt::KeyboardModifier kCommand = Qt::ControlModifier;
constexpr Qt::KeyboardModifier kControl = Qt::MetaModifier;

// Shortcuts the window keeps (close, quit, hide, minimise).
bool isWindowShortcut(const QKeyEvent *e)
{
    if (!(e->modifiers() & kCommand))
        return false;
    const int k = e->key();
    if (k == Qt::Key_R && (e->modifiers() & Qt::ShiftModifier))
        return true;   // ⇧⌘R: start / stop recording
    return k == Qt::Key_W || k == Qt::Key_Q || k == Qt::Key_H || k == Qt::Key_M;
}

} // namespace

MirrorView::MirrorView(MirrorSession *session, QWidget *parent)
    : QWidget(parent)
    , m_session(session)
{
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    setMouseTracking(false);
    setMinimumSize(160, 240);
    m_toastTimer.setSingleShot(true);
    connect(&m_toastTimer, &QTimer::timeout, this, [this] {
        m_toast.clear();
        update();
    });
}

void MirrorView::setRecordingTime(qint64 ms)
{
    if (m_recordingMs == ms)
        return;
    m_recordingMs = ms;
    update();
}

void MirrorView::showToast(const QString &text, int ms)
{
    m_toast = text;
    m_toastTimer.start(ms);
    update();
}

void MirrorView::setFrame(const QImage &frame)
{
    m_frame = frame;
    update();
}

void MirrorView::clearFrame()
{
    m_frame = {};
    releaseFingers();
    update();
}

QRectF MirrorView::screenRect() const
{
    QSizeF src = m_session->videoSize();
    if (src.isEmpty())
        src = m_frame.size();
    // 12 px all round, a margin between the screen and the window edges.
    const QRectF area = QRectF(rect()).adjusted(12, 12, -12, -12);
    if (src.isEmpty() || area.isEmpty())
        return area;
    const QSizeF fitted = src.scaled(area.size(), Qt::KeepAspectRatio);
    return QRectF(area.center() - QPointF(fitted.width() / 2, fitted.height() / 2), fitted);
}

void MirrorView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF r = screenRect();
    const qreal radius = qMin(r.width(), r.height()) * 0.045;
    QPainterPath path;
    path.addRoundedRect(r, radius, radius);

    // Device bezel
    p.setPen(QPen(Glass::border(this), 1));
    p.setBrush(QColor(0, 0, 0));
    p.drawPath(path);

    if (!m_frame.isNull()) {
        p.save();
        p.setClipPath(path);
        p.drawImage(r, m_frame);
        p.restore();
    }

    qreal toastTop = r.top() + 44;
    if (m_recordingMs >= 0) {
        QFont f = font();
        f.setWeight(QFont::DemiBold);
        f.setFeature(QFont::Tag("tnum"), 1);   // digits keep their width while counting
        p.setFont(f);
        const qint64 s = m_recordingMs / 1000;
        const QString text = s >= 3600 ? QStringLiteral("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'))
                                       : QStringLiteral("%1:%2").arg(s / 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'));
        const QFontMetricsF fm(f);
        const QRectF badge(r.left() + 14, r.top() + 44, fm.horizontalAdvance(text) + 40, 28);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 150));
        p.drawRoundedRect(badge, badge.height() / 2, badge.height() / 2);
        p.setBrush(QColor(255, 59, 48));   // systemRed
        p.drawEllipse(QPointF(badge.left() + 15, badge.center().y()), 5, 5);
        p.setPen(Qt::white);
        p.drawText(badge.adjusted(26, 0, -10, 0), Qt::AlignVCenter | Qt::AlignLeft, text);
        toastTop = badge.bottom() + 10;
    }

    if (!m_toast.isEmpty()) {
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() + 1);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        const QFontMetricsF fm(f);
        const qreal maxW = r.width() - 32;
        const QString text = fm.elidedText(m_toast, Qt::ElideRight, maxW - 32);
        const qreal w = fm.horizontalAdvance(text) + 32;
        const QRectF bubble(r.center().x() - w / 2, toastTop, w, 34);
        Glass::paintCapsule(p, bubble, this);
        p.setPen(Glass::ink(this));
        p.drawText(bubble, Qt::AlignCenter, text);
    }

    // Text being composed by an input method (e.g. Vietnamese Telex).
    if (!m_preedit.isEmpty()) {
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() + 2);
        p.setFont(f);
        const QFontMetricsF fm(f);
        const qreal w = fm.horizontalAdvance(m_preedit) + 28;
        const QRectF bubble(r.center().x() - w / 2, r.bottom() - 56, w, 32);
        Glass::paintCapsule(p, bubble, this);
        p.setPen(Glass::ink(this));
        p.drawText(bubble, Qt::AlignCenter, m_preedit);
        QPen underline(Glass::ink(this), 1);
        p.setPen(underline);
        const qreal tx = bubble.center().x() - fm.horizontalAdvance(m_preedit) / 2;
        p.drawLine(QPointF(tx, bubble.center().y() + fm.ascent() / 2 + 2),
                   QPointF(tx + fm.horizontalAdvance(m_preedit), bubble.center().y() + fm.ascent() / 2 + 2));
    }
}

QPoint MirrorView::toDevice(const QPointF &pos) const
{
    const QRectF r = screenRect();
    const QSize video = m_session->videoSize();
    if (r.isEmpty() || video.isEmpty())
        return {};
    const qreal x = (pos.x() - r.left()) * video.width() / r.width();
    const qreal y = (pos.y() - r.top()) * video.height() / r.height();
    return QPoint(qBound(0, qRound(x), video.width() - 1), qBound(0, qRound(y), video.height() - 1));
}

void MirrorView::mousePressEvent(QMouseEvent *e)
{
    setFocus(Qt::MouseFocusReason);
    if (!m_session->canControl())
        return;
    switch (e->button()) {
    case Qt::LeftButton: {
        if (m_fingerDown)
            return;
        const QPointF pos = e->position();
        if (!screenRect().contains(pos))
            return;
        m_fingerDown = true;
        m_pinch = e->modifiers() & Qt::AltModifier;
        m_lastDevicePos = toDevice(pos);
        m_session->injectTouch(MirrorSession::MotionDown, MirrorSession::kPointerGenericFinger, m_lastDevicePos, 1.0f);
        if (m_pinch) {
            const QSize v = m_session->videoSize();
            const QPoint mirror(v.width() - m_lastDevicePos.x(), v.height() - m_lastDevicePos.y());
            m_session->injectTouch(MirrorSession::MotionDown, MirrorSession::kPointerVirtualFinger, mirror, 1.0f);
        }
        break;
    }
    case Qt::RightButton:
        m_session->backOrScreenOn(MirrorSession::KeyDown);
        break;
    case Qt::MiddleButton:
        m_session->injectKeycode(MirrorSession::KeyDown, AKEYCODE_HOME);
        break;
    default:
        break;
    }
}

void MirrorView::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_fingerDown || !m_session->canControl())
        return;
    const QPoint pos = toDevice(e->position());
    if (pos == m_lastDevicePos)
        return;
    m_lastDevicePos = pos;
    m_session->injectTouch(MirrorSession::MotionMove, MirrorSession::kPointerGenericFinger, pos, 1.0f);
    if (m_pinch) {
        const QSize v = m_session->videoSize();
        m_session->injectTouch(MirrorSession::MotionMove, MirrorSession::kPointerVirtualFinger,
                               QPoint(v.width() - pos.x(), v.height() - pos.y()), 1.0f);
    }
}

void MirrorView::mouseReleaseEvent(QMouseEvent *e)
{
    if (!m_session->canControl())
        return;
    switch (e->button()) {
    case Qt::LeftButton:
        if (m_fingerDown) {
            m_lastDevicePos = toDevice(e->position());
            releaseFingers();
        }
        break;
    case Qt::RightButton:
        m_session->backOrScreenOn(MirrorSession::KeyUp);
        break;
    case Qt::MiddleButton:
        m_session->injectKeycode(MirrorSession::KeyUp, AKEYCODE_HOME);
        break;
    default:
        break;
    }
}

void MirrorView::releaseFingers()
{
    if (!m_fingerDown)
        return;
    m_fingerDown = false;
    if (m_pinch) {
        const QSize v = m_session->videoSize();
        m_session->injectTouch(MirrorSession::MotionUp, MirrorSession::kPointerVirtualFinger,
                               QPoint(v.width() - m_lastDevicePos.x(), v.height() - m_lastDevicePos.y()), 0.0f);
    }
    m_session->injectTouch(MirrorSession::MotionUp, MirrorSession::kPointerGenericFinger, m_lastDevicePos, 0.0f);
    m_pinch = false;
}

void MirrorView::wheelEvent(QWheelEvent *e)
{
    if (!m_session->canControl() || !screenRect().contains(e->position()))
        return;
    // One wheel notch (120) = one Android scroll step. Trackpads send many
    // small deltas, which Android accumulates smoothly.
    const QPoint delta = e->angleDelta();
    const float h = float(-delta.x()) / 120.0f;
    const float v = float(delta.y()) / 120.0f;
    if (h != 0.0f || v != 0.0f)
        m_session->injectScroll(toDevice(e->position()), h, v);
    e->accept();
}

void MirrorView::sendKey(int keycode, int meta)
{
    m_session->injectKeycode(MirrorSession::KeyDown, keycode, 0, meta);
    m_session->injectKeycode(MirrorSession::KeyUp, keycode, 0, meta);
}

void MirrorView::sendText(const QString &text)
{
    if (text.isEmpty() || !m_session->canControl())
        return;
    bool ascii = true;
    for (QChar c : text) {
        if (c.unicode() < 0x20 || c.unicode() > 0x7e) {
            ascii = false;
            break;
        }
    }
    // Android can only type characters found on its virtual key map (ASCII).
    // Anything else (Vietnamese, emoji, ...) goes through the phone clipboard
    // and is pasted.
    if (ascii)
        m_session->injectText(text);
    else
        m_session->setClipboard(text, true);
}

bool MirrorView::handleCommandShortcut(QKeyEvent *e)
{
    const Qt::KeyboardModifiers mods = e->modifiers();
    if (!(mods & (kCommand | kControl)))
        return false;
    const int key = e->key();
    if (mods & kCommand) {
        if (key == Qt::Key_V) {
            const QString text = QGuiApplication::clipboard()->text();
            if (!text.isEmpty())
                m_session->setClipboard(text, true);
            return true;
        }
        if (key == Qt::Key_C || key == Qt::Key_X) {
            m_session->requestClipboard(key == Qt::Key_X);
            return true;
        }
    }
    // ⌘A, ⌘Z, ⌃A, ... -> Ctrl+key on the phone.
    int kc = letterKeycode(key);
    if (!kc)
        kc = specialKeycode(key);
    if (kc)
        sendKey(kc, AMETA_CTRL_ON | metaState(mods));
    return true;
}

void MirrorView::keyPressEvent(QKeyEvent *e)
{
    if (!m_session->canControl() || isWindowShortcut(e)) {
        QWidget::keyPressEvent(e);
        return;
    }
    if (handleCommandShortcut(e))
        return;
    if (const int kc = specialKeycode(e->key())) {
        int meta = metaState(e->modifiers());
        if (e->key() == Qt::Key_Backtab)
            meta |= AMETA_SHIFT_ON;
        m_repeat = e->isAutoRepeat() ? m_repeat + 1 : 0;
        m_session->injectKeycode(MirrorSession::KeyDown, kc, m_repeat, meta);
        return;
    }
    sendText(e->text());
}

void MirrorView::keyReleaseEvent(QKeyEvent *e)
{
    if (!m_session->canControl() || e->isAutoRepeat())
        return;
    if (e->modifiers() & (kCommand | kControl))
        return;
    if (const int kc = specialKeycode(e->key())) {
        int meta = metaState(e->modifiers());
        if (e->key() == Qt::Key_Backtab)
            meta |= AMETA_SHIFT_ON;
        m_session->injectKeycode(MirrorSession::KeyUp, kc, 0, meta);
        m_repeat = 0;
    }
}

void MirrorView::inputMethodEvent(QInputMethodEvent *e)
{
    sendText(e->commitString());
    if (m_preedit != e->preeditString()) {
        m_preedit = e->preeditString();
        update();
    }
    e->accept();
}

QVariant MirrorView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    switch (query) {
    case Qt::ImEnabled:
        return true;
    case Qt::ImCursorRectangle: {
        // Candidate windows appear near the bottom of the phone screen.
        const QRectF r = screenRect();
        return QRect(int(r.center().x()), int(r.bottom() - 40), 1, 24);
    }
    case Qt::ImHints:
        return int(Qt::ImhNoPredictiveText);
    case Qt::ImSurroundingText:
    case Qt::ImCurrentSelection:
        return QString();
    case Qt::ImCursorPosition:
    case Qt::ImAnchorPosition:
        return 0;
    default:
        return QWidget::inputMethodQuery(query);
    }
}

bool MirrorView::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride) {
        // Every key goes to the phone, except the window's own shortcuts.
        auto *ke = static_cast<QKeyEvent *>(e);
        if (m_session->canControl() && !isWindowShortcut(ke)) {
            e->accept();
            return true;
        }
    } else if (e->type() == QEvent::KeyPress) {
        // Tab would otherwise move the focus away from the view.
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
            keyPressEvent(ke);
            return true;
        }
    }
    return QWidget::event(e);
}

void MirrorView::focusOutEvent(QFocusEvent *e)
{
    // A drag that leaves the window must not leave a finger on the screen.
    releaseFingers();
    if (!m_preedit.isEmpty()) {
        m_preedit.clear();
        update();
    }
    QWidget::focusOutEvent(e);
}
