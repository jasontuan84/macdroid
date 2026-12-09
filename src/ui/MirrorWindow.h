#pragma once

#include <QTimer>
#include <QWidget>

#include <memory>

class MirrorSession;
class MirrorView;
class QLabel;
class QPushButton;
class QStackedWidget;
class AudioPlayer;
class StorageBadge;
class BatteryBadge;
class QAbstractButton;
class ScreenRecorder;
namespace Glass { class Button; }

// Screen Mirror window: the live phone screen plus a bar of phone buttons
// (Back, Home, Recents, volume, power, rotate, ...). Mirroring runs while the
// window is visible and stops when it is closed.
class MirrorWindow : public QWidget
{
    Q_OBJECT
public:
    explicit MirrorWindow(QWidget *parent = nullptr);
    ~MirrorWindow() override;

    // Serial number of the phone MacDroid browses over MTP; mirrored first
    // when several phones are connected.
    void setPreferredSerial(const QString &serial) { m_preferredSerial = serial; }
    void showAndStart();
    // USB devices changed: reconnect if the window waits for a phone.
    void usbDevicesChanged();

signals:
    void windowHidden();
    void browserRequested();

protected:
    void closeEvent(QCloseEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    QWidget *buildSideBar();
    QWidget *buildStatusPage();
    void start();
    void onStateChanged();
    void onVideoSizeChanged(QSize size);
    void showStatus(const QString &symbol, const QString &title, const QString &body, bool retry);
    void pressKey(int keycode);
    void fitToVideo(QSize size);
    void unlockClicked();
    void askAndUnlock(const QString &error);
    void runUnlock(const QString &secret, bool usedSaved);
    void takeScreenshot();
    QString desktopFile(const QString &kind, const QString &extension) const;
    void toggleRecording();
    void startRecording();
    void stopRecording();
    void updateRecordButton();
    void setControlsEnabled(bool on);
    void refreshStorage();
    void refreshBattery();
    void setOnTop(bool on);
    void updateOnTopButton();

    MirrorSession *m_session;
    MirrorView *m_view;
    QStackedWidget *m_stack;
    QWidget *m_side;
    QLabel *m_stIcon;
    QLabel *m_stTitle;
    QLabel *m_stBody;
    QPushButton *m_stRetry;
    QTimer m_pollTimer;
    QString m_preferredSerial;
    QSize m_fittedFor;
    bool m_unlocking = false;
    std::unique_ptr<ScreenRecorder> m_recorder;
    std::unique_ptr<AudioPlayer> m_audio;
    Glass::Button *m_recordBtn = nullptr;
    Glass::Button *m_onTopBtn = nullptr;
    QTimer m_recordTick;
    QList<QAbstractButton *> m_phoneButtons;   // need the mirror connection
    StorageBadge *m_storage = nullptr;
    QTimer m_storageTimer;
    BatteryBadge *m_battery = nullptr;
    QTimer m_batteryTimer;
};
