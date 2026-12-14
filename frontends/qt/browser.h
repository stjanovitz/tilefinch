#pragma once

#include <tilefinch/embed.h>
#include <QElapsedTimer>
#include <QImage>
#include <QMainWindow>
#include <QTimer>
#include <atomic>

class QLineEdit;
class QMessageBox;
class QMediaPlayer;

class Browser final : public QMainWindow {
public:
    Browser();
    ~Browser() override;
    static constexpr unsigned DefaultMemoryMiB = TILEFINCH_DESKTOP_DEFAULT_MIB;
    bool start(const QString &url = {}, const QString &fixture = {},
               unsigned memoryMiB = DefaultMemoryMiB,
               const QString &profile = {}, const QString &downloads = {});

private:
    bool eventFilter(QObject *, QEvent *) override;
    void closeEvent(QCloseEvent *) override;
    void confirmDeparture(uint64_t request);
    void openWindow(const QString &url);
    unsigned windowMemoryMiB = DefaultMemoryMiB;
    bool closing = false;
    static void wake(void *);
    void step();
    void refreshControls();
    void dispatchRequests();
    void pickFile(uint64_t id);
    void offerDownload(const TilefinchEvent &event);
    void checkDownload();
    uint32_t downloadId = 0;
    bool downloadsEnabled = false;
    QDialog *fileDialog = nullptr;
    uint64_t fileId = 0;
#ifdef TILEFINCH_QT_AUDIO
    void playSound(const TilefinchEvent &event);
    void reportSound();
    QMediaPlayer *sound = nullptr;
    uint64_t soundId = 0;
    QByteArray soundData;
    QElapsedTimer soundClock;
#endif
    void history(bool forward);
    bool home();
    bool open(const QString &text, bool search);
    bool started(bool accepted);
    void fitViewport();
    QRect imageRect() const;
    bool key(QKeyEvent *);

    TilefinchContext *context = nullptr;
    TilefinchView *view = nullptr;
    QTimer timer, resizeTimer;
    QElapsedTimer elapsed;
    std::atomic_bool wakeQueued{false};
    QWidget *page = nullptr;
    QLineEdit *address;
    QAction *back, *forward, *reload, *showHome, *go;
    QMessageBox *draft = nullptr;
    uint64_t draftId = 0;
    QImage image;
    QSize viewport{TILEFINCH_DEFAULT_WIDTH, TILEFINCH_DEFAULT_HEIGHT};
    QByteArray fixturePath;
    QString location;
    bool loading = false, pressed = false;
};
