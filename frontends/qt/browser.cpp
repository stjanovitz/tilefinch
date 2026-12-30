#include "browser.h"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QFile>
#include <QFileDialog>
#include <QMimeDatabase>
#include <QSaveFile>
#ifdef TILEFINCH_QT_AUDIO
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QBuffer>
#endif
#include <QKeyEvent>
#include <QPointingDevice>
#include <QTouchEvent>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <chrono>

namespace {
constexpr char homeUrl[] = "https://home.invalid/";
constexpr char fixtureUrl[] = "https://fixture.invalid/";
constexpr char homeHtml[] = R"HTML(<!doctype html><meta charset=utf-8>
<meta name=viewport content="width=device-width, initial-scale=1">
<title>Tilefinch Home</title>
<style>
body{margin:9%;background:#122337;color:#f5fbff;font-family:sans-serif}
small{color:#7ce1cd;font-weight:bold;letter-spacing:2px}
h1{font-size:42px;margin:12px 0}
p{color:#c2d5e6;margin-bottom:28px}
a{display:inline-block;color:white;background:#264560;text-decoration:none;
  padding:14px 22px;margin:0 10px 10px 0;border-radius:8px}
a:focus,a:hover{background:#165e65}
</style>
<small>LIBTILEFINCH / QT</small>
<h1>Tilefinch</h1>
<p>Press Ctrl+L to enter an address or a search.</p>
<a href="https://en.wikipedia.org/">Wikipedia</a>
<a href="https://www.qt.io/">Qt</a>
<a href="https://github.com/stjanovitz/tilefinch">Tilefinch on GitHub</a>
)HTML";
}

Browser::Browser()
{
    auto *bar = addToolBar("Navigation");
    bar->setMovable(false);
    bar->setContentsMargins(5, 4, 5, 4);
    auto action = [this, bar](QStyle::StandardPixmap icon, const char *name,
                              QKeySequence shortcut, auto handler) {
        auto *a = bar->addAction(icon == QStyle::SP_DirHomeIcon ? QIcon::fromTheme("go-home")
                                                               : style()->standardIcon(icon),
                                 name, this, handler);
        a->setObjectName(name);
        a->setShortcut(shortcut);
        return a;
    };
    back = action(QStyle::SP_ArrowBack, "Back", QKeySequence::Back, [this] { history(false); });
    forward = action(QStyle::SP_ArrowForward, "Forward", QKeySequence::Forward, [this] { history(true); });
    reload = action(QStyle::SP_BrowserReload, "Reload", QKeySequence::Refresh, [this] {
        if (loading) {
            tilefinch_view_cancel(view);
            timer.start(0);
        } else started(tilefinch_view_reload(view));
    });
    showHome = action(QStyle::SP_DirHomeIcon, "Home", QKeySequence("Alt+Home"), [this] { home(); });

    address = new QLineEdit;
    address->setMinimumHeight(30);
    address->setPlaceholderText("Search or enter an address");
    address->setClearButtonEnabled(true);
    address->setMaxLength(TILEFINCH_URL_CAPACITY - 1);
    address->installEventFilter(this);
    bar->addWidget(address);
    auto submit = [this] { if (!loading) open(address->text(), true); };
    connect(address, &QLineEdit::returnPressed, this, submit);
    go = action(QStyle::SP_ArrowRight, "Go", {}, submit);
    auto *focus = new QAction(this);
    focus->setShortcut(QKeySequence("Ctrl+L"));
    connect(focus, &QAction::triggered, this, [this] {
        address->setFocus();
        address->selectAll();
    });
    addAction(focus);

    page = new QWidget;
    page->setObjectName("page");
    page->setFocusPolicy(Qt::StrongFocus);
    page->setMouseTracking(true);
    page->setAttribute(Qt::WA_OpaquePaintEvent);
    page->installEventFilter(this);
    setCentralWidget(page);
    statusBar()->setSizeGripEnabled(false);
    resize(viewport.width(), viewport.height() + bar->sizeHint().height() + statusBar()->sizeHint().height());
    setMinimumSize(360, 280);
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    connect(&timer, &QTimer::timeout, this, &Browser::step);
    resizeTimer.setSingleShot(true);
    connect(&resizeTimer, &QTimer::timeout, this, &Browser::fitViewport);
}

bool Browser::start(const QString &url, const QString &fixture, unsigned memoryMiB,
                    const QString &profile, const QString &downloads)
{
    if (memoryMiB < TILEFINCH_MIN_MIB || memoryMiB > TILEFINCH_MAX_MIB) return false;
    if (!TILEFINCH_COMPATIBLE(0)) {
        qCritical("Incompatible libtilefinch SDK");
        return false;
    }
    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);
    config.memory_bytes = size_t(memoryMiB) * 1024 * 1024;
    TilefinchHostServices host{};
    host.struct_size = sizeof(host);
    host.context = this;
    host.wake = wake;
    host.monotonic_time_ns = [](void *) -> uint64_t {
        using namespace std::chrono;
        return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
    };
    context = tilefinch_context_create(config.memory_bytes, &host);
    if (!context) {
        qCritical("Could not create browser context");
        return false;
    }
    config.context = context;
    config.desktop = true;
    config.media_preferences = TILEFINCH_MEDIA_POINTER_FINE | TILEFINCH_MEDIA_HOVER;
    fixturePath = QFile::encodeName(fixture);
    config.resolve_pages = true;
    config.tab_user = this;
    config.tab_source = [](void *user, const char *address, const char **data, size_t *length) {
        if (!qstrcmp(address, homeUrl)) {
            *data = homeHtml;
            *length = sizeof(homeHtml) - 1;
            return TILEFINCH_TAB_HTML;
        }
        if (qstrcmp(address, fixtureUrl)) return TILEFINCH_TAB_NETWORK;
        const auto &path = static_cast<Browser *>(user)->fixturePath;
        if (path.isEmpty()) return TILEFINCH_TAB_REFUSE;
        *data = path.constData();
        return TILEFINCH_TAB_FILE;
    };
    if (tilefinch_features() & TILEFINCH_FEATURE_MULTITOUCH) {
        for (auto *device : QInputDevice::devices())
            if (device->type() == QInputDevice::DeviceType::TouchScreen) {
                config.multitouch = true;
                config.media_preferences |= TILEFINCH_MEDIA_ADDITIONAL_COARSE;
            }
    }
    page->setAttribute(Qt::WA_AcceptTouchEvents, config.multitouch);
    const auto directory = QFile::encodeName(profile);
    TilefinchProfile storage{};
    if (!profile.isEmpty()) {
        storage.site_directory = directory.constData();
        config.profile = &storage;
    }
    config.handle_file_inputs = true;
    config.download_actions = TILEFINCH_DOWNLOAD_GENERATED | TILEFINCH_DOWNLOAD_NETWORK;
#ifdef TILEFINCH_QT_AUDIO
    config.handle_media = true;
#endif
    config.defer_draft_loss = true;
    config.handle_new_windows = tilefinch_features() & TILEFINCH_FEATURE_WINDOW_ACTIONS;
    windowMemoryMiB = memoryMiB;
    config.sans_font_path = DEFAULT_FONT;
    char error[256]{};
    view = tilefinch_view_create(&config, error, sizeof(error));
    if (!view) {
        qCritical("Could not create browser view: %s", error);
        return false;
    }
    if (config.profile) {
        char origin[TILEFINCH_URL_CAPACITY];
        if (url.isEmpty() || !fixture.isEmpty() ||
            !tilefinch_resolve_address(url.toUtf8().constData(), false, origin, sizeof(origin)) ||
            !tilefinch_view_persist_site(view, origin, true)) {
            qCritical("Could not open storage for the initial site");
            return false;
        }
    }
    if (!downloads.isEmpty()) {
        downloadsEnabled = tilefinch_view_open_downloads(view, QFile::encodeName(downloads).constData());
        if (!downloadsEnabled) {
            qCritical("Could not open downloads directory");
            return false;
        }
    }
    elapsed.start();
    if (!fixture.isEmpty()) return started(tilefinch_view_navigate(view, fixtureUrl));
    if (!url.isEmpty()) return open(url, false);
    return home();
}

Browser::~Browser()
{
    timer.stop();
    resizeTimer.stop();
    // A failed teardown still owns the callback target. Never leave a
    // worker referring to a destroyed window.
    if (!tilefinch_view_destroy(view) && !tilefinch_view_destroy(view))
        qFatal("Could not retire Tilefinch view");
    if (context && !tilefinch_context_destroy(context))
        qFatal("Could not retire Tilefinch context");
}

// The SDK can signal from a worker. Only the GUI thread touches the timer or view.
void Browser::wake(void *user)
{
    auto *self = static_cast<Browser *>(user);
    if (!self->wakeQueued.exchange(true))
        QMetaObject::invokeMethod(self, [self] {
            self->wakeQueued = false;
            self->timer.start(0);
        }, Qt::QueuedConnection);
}

bool Browser::started(bool accepted)
{
    if (accepted) {
        page->setFocus();
        statusBar()->clearMessage();
    } else {
        statusBar()->showMessage("Could not open page");
    }
    timer.start(0);
    return accepted;
}

bool Browser::open(const QString &text, bool search)
{
    char url[TILEFINCH_URL_CAPACITY];
    if (!tilefinch_resolve_address(text.toUtf8().constData(), search, url, sizeof(url))) {
        statusBar()->showMessage("Invalid address");
        return false;
    }
    tilefinch_view_note_user_input(view);
    if (qstrcmp(url, homeUrl) == 0) return home();
    return started(tilefinch_view_navigate(view, url));
}

bool Browser::home()
{
    return started(location == homeUrl ||
                   tilefinch_view_load_html(view, homeUrl, homeHtml, sizeof(homeHtml) - 1));
}

void Browser::history(bool next)
{
    tilefinch_view_note_user_input(view);
    if (!next && tilefinch_view_jump_back(view)) started(true);
    else if (tilefinch_view_history_target(view, next, nullptr, 0))
        started(tilefinch_view_history(view, next));
}

void Browser::refreshControls()
{
    TilefinchViewState state{};
    tilefinch_view_state(view, &state);
    back->setEnabled(!loading && state.can_back);
    forward->setEnabled(!loading && state.can_forward);
    showHome->setEnabled(!loading);
    go->setEnabled(!loading);
    reload->setText(loading ? "Stop" : "Reload");
    reload->setIcon(style()->standardIcon(loading ? QStyle::SP_BrowserStop : QStyle::SP_BrowserReload));
    char url[TILEFINCH_URL_CAPACITY]{};
    tilefinch_view_location(view, url, sizeof(url));
    location = QString::fromUtf8(url);
    reload->setEnabled(loading || (state.page_loaded && location != homeUrl));
    if (!address->hasFocus() || !address->isModified())
        address->setText(location == homeUrl ? QString() : location);
}

void Browser::pickFile(uint64_t id)
{
    auto *dialog = new QFileDialog(this, "Choose a file to share");
    dialog->setFileMode(QFileDialog::ExistingFile);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    fileDialog = dialog;
    fileId = id;
    connect(dialog, &QDialog::finished, this, [this, id, dialog](int result) {
        fileDialog = nullptr;
        if (tilefinch_view_pending_request(view) != id) return;
        if (result == QDialog::Accepted) {
            QFile f(dialog->selectedFiles().value(0));
            const QFileInfo info(f);
            if (info.isFile() && info.size() <= TILEFINCH_FILE_LIMIT && f.open(QFile::ReadOnly)) {
                const auto bytes = f.read(TILEFINCH_FILE_LIMIT + 1);
                auto mime = QMimeDatabase().mimeTypeForFile(info, QMimeDatabase::MatchExtension);
                if (f.error() == QFile::NoError && bytes.size() == info.size() &&
                    tilefinch_view_answer_file(view, id, info.fileName().toUtf8().constData(),
                        mime.name().toUtf8().constData(), bytes.constData(), size_t(bytes.size()))) {
                    timer.start(0);
                    return;
                }
            }
            statusBar()->showMessage("Could not select file (maximum 256 KiB)", 5000);
        }
        tilefinch_view_answer_request(view, id, false);
        timer.start(0);
    });
    dialog->open();
}

void Browser::offerDownload(const TilefinchEvent &event)
{
    const auto id = event.request_id;
    const void *bytes;
    size_t length;
    if (tilefinch_view_request_bytes(view, id, &bytes, &length)) {
        auto *dialog = new QFileDialog(this, "Save generated file");
        dialog->setAcceptMode(QFileDialog::AcceptSave);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->selectFile(QString::fromUtf8(event.filename));
        fileDialog = dialog;
        fileId = id;
        connect(dialog, &QDialog::finished, this, [this, dialog, id](int result) {
            fileDialog = nullptr;
            if (tilefinch_view_pending_request(view) != id) return;
            const void *data;
            size_t size;
            bool ok = false;
            if (result == QDialog::Accepted && tilefinch_view_request_bytes(view, id, &data, &size)) {
                QSaveFile f(dialog->selectedFiles().value(0));
                ok = f.open(QFile::WriteOnly) &&
                    f.write(static_cast<const char *>(data), qint64(size)) == qint64(size) && f.commit();
                statusBar()->showMessage(ok ? "Saved" : "Save failed", 4000);
            }
            tilefinch_view_answer_request(view, id, ok);
            timer.start(0);
        });
        dialog->open();
        return;
    }
    if (!downloadsEnabled || downloadId) {
        statusBar()->showMessage(downloadId ? "Download already active" : "Use --downloads DIR to enable HTTPS downloads", 5000);
        tilefinch_view_answer_request(view, id, false);
        return;
    }
    auto *ask = new QMessageBox(QMessageBox::Question, "Download", QString::fromUtf8(event.url),
                                QMessageBox::Save | QMessageBox::Cancel, this);
    ask->setTextFormat(Qt::PlainText);
    ask->setDefaultButton(QMessageBox::Cancel);
    ask->setAttribute(Qt::WA_DeleteOnClose);
    fileDialog = ask;
    fileId = id;
    connect(ask, &QDialog::finished, this, [this, id](int result) {
        fileDialog = nullptr;
        if (tilefinch_view_pending_request(view) != id) return;
        if (result != QMessageBox::Save || !tilefinch_view_queue_download(view, id, &downloadId)) {
            if (result == QMessageBox::Save) statusBar()->showMessage("Cannot queue download", 4000);
            tilefinch_view_answer_request(view, id, false);
        } else if (!tilefinch_view_start_download(view, downloadId)) {
            tilefinch_view_cancel_download(view, downloadId);
            downloadId = 0;
            statusBar()->showMessage("Cannot start download", 4000);
        } else statusBar()->showMessage("Downloading…");
        timer.start(0);
    });
    ask->open();
}

void Browser::checkDownload()
{
    if (!downloadId || tilefinch_view_active_download(view)) return;
    char path[2048];
    if (tilefinch_view_download_path(view, downloadId, path, sizeof(path)))
        statusBar()->showMessage("Saved: " + QFile::decodeName(path), 8000);
    else statusBar()->showMessage("Download interrupted", 5000);
    downloadId = 0;
}

#ifdef TILEFINCH_QT_AUDIO
void Browser::playSound(const TilefinchEvent &event)
{
    const void *bytes;
    size_t size;
    if (!tilefinch_view_request_bytes(view, event.request_id, &bytes, &size) || !size) {
        tilefinch_view_answer_request(view, event.request_id, false);
        return;
    }
    soundData = QByteArray(static_cast<const char *>(bytes), qsizetype(size));
    TilefinchMediaBackend backend{
        this,
        [](void *context, const TilefinchEvent *ev, uint64_t previous) {
            auto *b = static_cast<Browser *>(context);
            if (!previous) {
                auto *p = b->sound = new QMediaPlayer(b);
                auto *buffer = new QBuffer(p);
                buffer->setData(b->soundData);
                buffer->open(QIODevice::ReadOnly);
                p->setAudioOutput(new QAudioOutput(p));
                // Older backends report NoMedia when the stream has no URL.
                // Give the buffer a local identifier, never a page URL.
                p->setSourceDevice(buffer, QUrl("memory:/clip"));
            }
            b->soundId = ev->request_id;
            auto *p = b->sound;
            switch (ev->command) {
            case TILEFINCH_MEDIA_PLAY: p->play(); break;
            case TILEFINCH_MEDIA_PAUSE: p->pause(); break;
            case TILEFINCH_MEDIA_SEEK: p->setPosition(qint64(qBound(0., ev->seconds, 86400.) * 1000)); break;
            case TILEFINCH_MEDIA_LOAD: break;
            }
            return true;
        },
        [](void *context, uint64_t id) {
            auto *b = static_cast<Browser *>(context);
            if (b->soundId != id) return;
            delete b->sound;
            b->sound = nullptr;
            b->soundId = 0;
        }};
    tilefinch_view_dispatch_media(view, event.request_id, &backend);
    soundData.clear();
    soundClock.invalidate();
    timer.start(0);
}

void Browser::reportSound()
{
    if (!sound || (soundClock.isValid() && soundClock.elapsed() < 100)) return;
    soundClock.start();
    // Only the owner thread reports state. This call can retire the player.
    auto state = TILEFINCH_PLAYER_LOADING;
    if (sound->error() != QMediaPlayer::NoError || sound->mediaStatus() == QMediaPlayer::InvalidMedia)
        state = TILEFINCH_PLAYER_FAILED;
    else if (sound->mediaStatus() == QMediaPlayer::EndOfMedia) state = TILEFINCH_PLAYER_ENDED;
    else if (sound->playbackState() == QMediaPlayer::PlayingState) state = TILEFINCH_PLAYER_PLAYING;
    else if (sound->playbackState() == QMediaPlayer::PausedState) state = TILEFINCH_PLAYER_PAUSED;
    if (state == TILEFINCH_PLAYER_FAILED) statusBar()->showMessage("Audio playback failed", 4000);
    if (state != TILEFINCH_PLAYER_LOADING)
        tilefinch_view_player_state(
            view, soundId, state,
            qMax<qint64>(0, sound->position()) / 1000.,
            qMax<qint64>(0, sound->duration()) / 1000.);
}
#endif

void Browser::openWindow(const QString &url)
{
    // Each window has a new transient context, never the opener's profile.
    constexpr int kMaxWindows = 8;
    int count = 0;
    for (auto *widget : QApplication::topLevelWidgets())
        if (dynamic_cast<Browser *>(widget)) ++count;
    if (count >= kMaxWindows) {
        statusBar()->showMessage("Close another window first", 4000);
        return;
    }
    auto *child = new Browser;
    if (!child->start(url, {}, windowMemoryMiB)) {
        delete child;
        statusBar()->showMessage("Could not open window", 4000);
        return;
    }
    child->setAttribute(Qt::WA_DeleteOnClose);
    child->show();
}

void Browser::closeEvent(QCloseEvent *event)
{
    if (closing || !view || (!draft && !tilefinch_view_should_confirm_close(view))) {
        event->accept();
        return;
    }
    event->ignore();
    if (draft) draft->raise();
    else confirmDeparture(0);
}

void Browser::confirmDeparture(uint64_t request)
{
    draftId = request;
    draft = new QMessageBox(QMessageBox::Question, "Leave this page?",
        "Changes you made may not be saved.", QMessageBox::Discard | QMessageBox::Cancel, this);
    draft->setDefaultButton(QMessageBox::Cancel);
    draft->setAttribute(Qt::WA_DeleteOnClose);
    connect(draft, &QMessageBox::finished, this, [this, request](int result) {
        draft = nullptr;
        bool discard = result == QMessageBox::Discard;
        if (request) {
            if (tilefinch_view_pending_request(view) == request)
                tilefinch_view_answer_request(view, request, discard);
        } else if (discard) {
            closing = true;
            close();
            return;
        }
        timer.start(0);
    });
    draft->open();
}

void Browser::dispatchRequests()
{
    if (fileDialog && fileId != tilefinch_view_pending_request(view)) fileDialog->reject();
    checkDownload();
    if (draft && draftId && draftId != tilefinch_view_pending_request(view)) draft->reject();
    TilefinchEvent event;
    for (int i = 0; i < 4 && tilefinch_view_poll_event(view, &event); ++i) {
#ifdef TILEFINCH_QT_AUDIO
        if (event.kind == TILEFINCH_EVENT_AUDIO && event.request_id) {
            playSound(event);
            break;
        }
#endif
        if (event.kind == TILEFINCH_EVENT_FILE_INPUT && event.request_id) {
            pickFile(event.request_id);
            break;
        }
        if (event.kind == TILEFINCH_EVENT_DOWNLOAD && event.request_id) {
            offerDownload(event);
            break;
        }
        if (event.kind == TILEFINCH_EVENT_NEW_WINDOW) {
            openWindow(QString::fromUtf8(event.url));
            continue;
        }
        if (event.kind == TILEFINCH_EVENT_DRAFT_LOSS) {
            confirmDeparture(event.request_id);
            break;
        }
        if (event.request_id) tilefinch_view_answer_request(view, event.request_id, false);
        statusBar()->showMessage(event.message ? QString::fromUtf8(event.message)
                                               : "Page requested an unsupported action", 4000);
    }
}

void Browser::step()
{
    if (draft && !draftId) return; // Resume the same document on Cancel.
    const auto turn = tilefinch_view_step(view, unsigned(qMin<qint64>(TILEFINCH_MAX_STEP_MS, elapsed.restart())));
    // The engine owns this pointer only until the next mutation. Qt may paint much later.
    if (turn.paint == TILEFINCH_PAINT_READY) {
        const auto &f = turn.frame;
        const QSize size(f.width, f.height);
        if (image.size() == size && image.isDetached()) {
            TilefinchRect changed{};
            if (tilefinch_frame_copy(&f, TILEFINCH_RGB565, image.bits(), image.bytesPerLine(),
                                     image.sizeInBytes(), true, &changed) && changed.width) {
                // update() unions outstanding regions. During resize the old
                // frame may be scaled or letterboxed; repaint it as a unit.
                if (page->size() == size)
                    page->update(changed.x, changed.y, changed.width, changed.height);
                else
                    page->update();
            }
        } else {
            const QImage borrowed(reinterpret_cast<const uchar *>(f.pixels), f.width, f.height,
                                  qsizetype(f.stride_pixels * 2), QImage::Format_RGB16);
            auto copy = borrowed.copy();
            if (!copy.isNull()) {
                image = std::move(copy);
                page->update();
            }
        }
    }
    if (turn.navigation_changed) {
        loading = turn.navigation == TILEFINCH_NAV_LOADING;
        if (loading) statusBar()->showMessage("Loading…");
        else if (turn.navigation == TILEFINCH_NAV_FAILED) statusBar()->showMessage("Page unavailable");
        else if (turn.navigation == TILEFINCH_NAV_CANCELLED) statusBar()->showMessage("Cancelled", 3000);
        else statusBar()->clearMessage();
        if (!loading && !resizeTimer.isActive()) fitViewport();
    }
    if (turn.paint == TILEFINCH_PAINT_FAILED) statusBar()->showMessage("Could not render page");
    if (turn.navigation_changed || (turn.changes & (TILEFINCH_CHANGE_HISTORY | TILEFINCH_CHANGE_LOCATION)))
        refreshControls();
    if (turn.changes & (TILEFINCH_CHANGE_TITLE | TILEFINCH_CHANGE_DOCUMENT)) {
        char title[256]{};
        tilefinch_view_title(view, title, sizeof(title));
        setWindowTitle(*title ? QString::fromUtf8(title) + " — Tilefinch" : "Tilefinch");
    }
    if (turn.changes & TILEFINCH_CHANGE_CURSOR)
        page->setCursor(turn.cursor == TILEFINCH_CURSOR_POINTER ? Qt::PointingHandCursor :
                        turn.cursor == TILEFINCH_CURSOR_TEXT ? Qt::IBeamCursor : Qt::ArrowCursor);
    dispatchRequests();
#ifdef TILEFINCH_QT_AUDIO
    reportSound();
    if (sound && !timer.isActive()) timer.start(int(qMin<unsigned>(TILEFINCH_MAX_STEP_MS, turn.next_wakeup_ms)));
#endif
    if (!timer.isActive()) timer.start(int(turn.next_wakeup_ms));
}

void Browser::fitViewport()
{
    if (loading || !view || draft) return;
    const auto size = page->size().boundedTo(QSize(TILEFINCH_MAX_WIDTH, TILEFINCH_MAX_HEIGHT));
    if (size != viewport && tilefinch_view_resize(view, size.width(), size.height())) {
        pressed = false;
        viewport = size;
        timer.start(0);
    }
}

QRect Browser::imageRect() const
{
    QRect area(QPoint(), image.size().scaled(page->size(), Qt::KeepAspectRatio));
    area.moveCenter(page->rect().center());
    return area;
}

bool Browser::key(QKeyEvent *event)
{
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    if (event->matches(QKeySequence::Copy)) {
        QByteArray text(TILEFINCH_FIELD_BYTE_LIMIT + 1, Qt::Uninitialized);
        if (tilefinch_view_copy_selection(view, text.data(), text.size()))
            QApplication::clipboard()->setText(QString::fromUtf8(text.constData()));
        return true;
    }
    if (event->matches(QKeySequence::SelectAll))
        return tilefinch_view_key(view, TILEFINCH_KEY_SELECT_ALL, false);
    const bool paste = event->matches(QKeySequence::Paste);
    if (!paste && (event->modifiers() & (Qt::AltModifier | Qt::ControlModifier | Qt::MetaModifier)))
        return false;
    static constexpr struct { int key; TilefinchKey code; } keys[] = {
        {Qt::Key_Tab, TILEFINCH_KEY_TAB}, {Qt::Key_Backtab, TILEFINCH_KEY_TAB},
        {Qt::Key_Enter, TILEFINCH_KEY_ENTER}, {Qt::Key_Return, TILEFINCH_KEY_ENTER},
        {Qt::Key_Backspace, TILEFINCH_KEY_BACKSPACE}, {Qt::Key_Delete, TILEFINCH_KEY_DELETE},
        {Qt::Key_Up, TILEFINCH_KEY_UP}, {Qt::Key_Down, TILEFINCH_KEY_DOWN},
        {Qt::Key_Left, TILEFINCH_KEY_LEFT}, {Qt::Key_Right, TILEFINCH_KEY_RIGHT},
        {Qt::Key_PageUp, TILEFINCH_KEY_PAGE_UP}, {Qt::Key_PageDown, TILEFINCH_KEY_PAGE_DOWN},
        {Qt::Key_Home, TILEFINCH_KEY_HOME}, {Qt::Key_End, TILEFINCH_KEY_END},
        {Qt::Key_Escape, TILEFINCH_KEY_ESCAPE}
    };
    for (auto entry : keys) {
        if (entry.key == event->key()) {
            tilefinch_view_key(view, entry.code, shift || event->key() == Qt::Key_Backtab);
            return true;
        }
    }
    const auto text = paste ? QApplication::clipboard()->text() : event->text();
    if (text.isEmpty() || (!paste && text.front().unicode() < 32)) return false;
    TilefinchViewState state{};
    if (!tilefinch_view_state(view, &state) || !state.editable) return false;
    if (text.size() <= TILEFINCH_FIELD_BYTE_LIMIT && !text.contains(QChar::Null)) {
        const auto bytes = text.toUtf8();
        if (tilefinch_view_insert_text(view, bytes.constData(), bytes.size())) return true;
    }
    statusBar()->showMessage("Text could not be inserted", 3000);
    return true;
}

bool Browser::eventFilter(QObject *target, QEvent *event)
{
    if (target == address && event->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        address->setText(location == homeUrl ? QString() : location);
        page->setFocus();
        return true;
    }
    if (target != page) return false;
    switch (event->type()) {
    case QEvent::Paint: {
        QPainter painter(page);
        painter.fillRect(page->rect(), palette().base());
        if (!image.isNull()) painter.drawImage(imageRect(), image);
        return true;
    }
    case QEvent::Resize:
        resizeTimer.start(90);
        return false;
    case QEvent::KeyPress:
        if (!key(static_cast<QKeyEvent *>(event))) return false;
        break;
    case QEvent::Wheel: {
        auto *wheel = static_cast<QWheelEvent *>(event);
        int dy = wheel->pixelDelta().y();
        if (!dy) dy = wheel->angleDelta().y() * 2 / 3;
        tilefinch_view_scroll(view, -dy);
        break;
    }
    case QEvent::FocusOut:
    case QEvent::WindowDeactivate:
        pressed = false;
        tilefinch_view_cancel_input(view);
        timer.start(0);
        return false;
    case QEvent::UngrabMouse:
        if (pressed) {
            pressed = false;
            tilefinch_view_pointer(view, TILEFINCH_POINTER_CANCEL, 0, 0);
            timer.start(0);
        }
        return false;
    case QEvent::TouchCancel:
        tilefinch_view_cancel_contacts(view);
        event->accept();
        break;
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd: {
        auto *touch = static_cast<QTouchEvent *>(event);
        if (!page->testAttribute(Qt::WA_AcceptTouchEvents) ||
            touch->deviceType() != QInputDevice::DeviceType::TouchScreen) return false;
        const QRect area = imageRect();
        touch->accept(); // Never synthesize a second mouse click for this sequence.
        if (viewport != image.size() || area.isEmpty()) {
            tilefinch_view_cancel_contacts(view);
            break;
        }
        if (event->type() == QEvent::TouchBegin) page->setFocus();
        for (const auto &point : touch->points()) {
            TilefinchPointer phase;
            switch (point.state()) {
            case QEventPoint::State::Pressed: phase = TILEFINCH_POINTER_DOWN; break;
            case QEventPoint::State::Updated: phase = TILEFINCH_POINTER_MOVE; break;
            case QEventPoint::State::Released: phase = TILEFINCH_POINTER_UP; break;
            default: continue;
            }
            auto pos = point.position() - area.topLeft();
            tilefinch_view_contact(view, quint64(point.id()), phase,
                qFloor(pos.x() * viewport.width() / area.width()),
                qFloor(pos.y() * viewport.height() / area.height()));
        }
        break;
    }
    case QEvent::MouseMove:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseButtonRelease: {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const bool move = event->type() == QEvent::MouseMove;
        const bool up = event->type() == QEvent::MouseButtonRelease;
        if (!move && mouse->button() != Qt::LeftButton) return false;
        if (up && !pressed) return false;
        const QRect area = imageRect();
        if (viewport != image.size() || !area.contains(mouse->pos())) {
            if (pressed && up) {
                pressed = false;
                tilefinch_view_pointer(view, TILEFINCH_POINTER_CANCEL, 0, 0);
            }
            return true;
        }
        if (!move) pressed = !up;
        const QPoint pos = mouse->pos() - area.topLeft();
        tilefinch_view_pointer(view, move ? TILEFINCH_POINTER_MOVE :
                                up ? TILEFINCH_POINTER_UP : TILEFINCH_POINTER_DOWN,
                                pos.x() * viewport.width() / area.width(),
                                pos.y() * viewport.height() / area.height());
        break;
    }
    default:
        return false;
    }
    timer.start(0);
    return true;
}
