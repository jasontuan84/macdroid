#pragma once

#include <QImage>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class MirrorSession;

// Shows the phone screen and turns Mac input into phone input:
//   left button drag      -> one finger (tap, swipe, long press)
//   Option + drag         -> two-finger pinch / rotate around the centre
//   right click           -> Back (turns the screen on when it is off)
//   middle click          -> Home
//   scroll wheel/trackpad -> scroll
//   typing                -> text, including macOS input methods (Vietnamese)
//   ⌘C / ⌘X / ⌘V          -> copy, cut, paste between the Mac and the phone
//   other ⌘ shortcuts     -> Ctrl shortcuts on the phone (⌘A, ⌘Z, ...)
class MirrorView : public QWidget
{
    Q_OBJECT
public:
    explicit MirrorView(MirrorSession *session, QWidget *parent = nullptr);

    void setFrame(const QImage &frame);
    void clearFrame();
    // Short message in a capsule at the top of the phone screen.
    void showToast(const QString &text, int ms = 2500);
    // Red "recording" badge with the elapsed time; ms < 0 hides it.
    void setRecordingTime(qint64 ms);
    QImage currentFrame() const { return m_frame; }
    // Area the phone screen is drawn in (letterboxed, keeps aspect ratio).
    QRectF screenRect() const;

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void keyReleaseEvent(QKeyEvent *e) override;
    void inputMethodEvent(QInputMethodEvent *e) override;
    bool event(QEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;

private:
    QPoint toDevice(const QPointF &widgetPos) const;
    void sendText(const QString &text);
    void sendKey(int keycode, int metaState);
    bool handleCommandShortcut(QKeyEvent *e);
    void releaseFingers();

    MirrorSession *m_session;
    QImage m_frame;
    QString m_preedit;
    QString m_toast;
    QTimer m_toastTimer;
    qint64 m_recordingMs = -1;
    bool m_fingerDown = false;
    bool m_pinch = false;
    QPoint m_lastDevicePos;
    int m_repeat = 0;
};
