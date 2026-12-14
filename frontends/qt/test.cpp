#include "browser.h"
#include <QAbstractButton>
#include <QAction>
#include <QClipboard>
#include <QFileDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QPaintEvent>
#include <QStatusBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QtTest>

class Smoke : public QObject {
    Q_OBJECT
private slots:
    void partialRepaint()
    {
        struct Paints : QObject {
            bool partial = false;
            bool eventFilter(QObject *object, QEvent *event) override {
                if (event->type() == QEvent::Paint) {
                    const QRect r = static_cast<QPaintEvent *>(event)->rect();
                    if (r.contains(QPoint(30, 30)) && r.width() < 200 && r.height() < 200)
                        partial = true;
                }
                return QObject::eventFilter(object, event);
            }
        } paints;
        QTemporaryFile fixture;
        QVERIFY(fixture.open());
        fixture.write(R"HTML(<!doctype html><meta name=viewport content="width=device-width">
          <style>body{margin:0}div{width:80px;height:80px;background:red}</style>
          <div onclick="this.style.background='lime'"></div>)HTML");
        fixture.close();
        Browser browser;
        QVERIFY(browser.start({}, fixture.fileName()));
        browser.show();
        auto *page = browser.centralWidget();
        auto color = [page] {
            const auto pix = page->grab();
            return pix.toImage().pixelColor(QPoint(30, 30) * pix.devicePixelRatio());
        };
        QTRY_COMPARE(color(), QColor(Qt::red));
        page->installEventFilter(&paints);
        QTest::mouseClick(page, Qt::LeftButton, {}, QPoint(30, 30));
        QTRY_COMPARE(color(), QColor(Qt::green));
        QTRY_VERIFY(paints.partial);
    }

    void touch()
    {
        if (!(tilefinch_features() & TILEFINCH_FEATURE_MULTITOUCH)) return;
        auto *screen = QTest::createTouchDevice();
        QTemporaryFile fixture;
        QVERIFY(fixture.open());
        fixture.write(R"HTML(<meta name=viewport content="width=device-width,initial-scale=1">
          <title>Ready</title><body style="margin:0">
          <div style="width:100%;height:320px;background:red;touch-action:none"
          onclick="document.title='Click'" ontouchmove="document.title='Contacts '+event.touches.length"></div>)HTML");
        fixture.close();
        Browser browser;
        QVERIFY(browser.start({}, fixture.fileName()));
        browser.show();
        auto *page = browser.centralWidget();
        QTRY_COMPARE(page->grab().toImage().pixelColor(20, 20), QColor(Qt::red));
        QVERIFY(page->testAttribute(Qt::WA_AcceptTouchEvents));
        auto gesture = QTest::touchEvent(page, screen, false);
        gesture.press(0, QPoint(40,60)).press(1, QPoint(140,60)).commit();
        gesture.stationary(0).move(1, QPoint(240,60)).commit();
        gesture.release(1, QPoint(240,60)).release(0, QPoint(40,60)).commit();
        QTRY_VERIFY(browser.windowTitle().startsWith("Contacts 2"));
        gesture.press(0, QPoint(40,60)).commit();
        gesture.release(0, QPoint(40,60)).commit();
        QTRY_VERIFY(browser.windowTitle().startsWith("Click"));
    }

    void windowsAndClose()
    {
        if (!(tilefinch_features() & TILEFINCH_FEATURE_WINDOW_ACTIONS)) QSKIP("SDK has no window actions");
        if (!(tilefinch_features() & TILEFINCH_FEATURE_BUILTIN_HTTP)) QSKIP("SDK has no HTTP");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *client = server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [client] {
                if (!client->peek(8192).contains("\r\n\r\n")) return;
                const bool child = client->readAll().startsWith("GET /plugin ");
                client->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n");
                client->write(child ? "<title>Child</title>" :
                    "<title>Original</title><body style='margin:0'>"
                    "<button style='width:300px;height:180px;background:red' onclick=\"document.title='Original clicked';window.open('/plugin')\">Plugin</button>"
                    "<script>window.onbeforeunload=e=>{e.preventDefault();e.returnValue='custom'}</script>");
                client->disconnectFromHost();
            });
        });
        Browser browser;
        QVERIFY(browser.start(QString("http://127.0.0.1:%1/").arg(server.serverPort())));
        browser.show();
        QTRY_VERIFY(browser.windowTitle().startsWith("Original"));
        QTRY_COMPARE(browser.centralWidget()->grab().toImage().pixelColor(60,60), QColor(Qt::red));
        QTest::mouseClick(browser.centralWidget(), Qt::LeftButton, {}, QPoint(80, 80));
        QTRY_VERIFY(browser.windowTitle().startsWith("Original clicked"));
        auto child = [&]() -> Browser * {
            for (auto *widget : QApplication::topLevelWidgets())
                if (widget != &browser && widget->windowTitle().startsWith("Child"))
                    return dynamic_cast<Browser *>(widget);
            return nullptr;
        };
        QTRY_VERIFY(child());
        QVERIFY(browser.windowTitle().startsWith("Original"));
        QVERIFY(child()->close());
        for (auto answer : {QMessageBox::Cancel, QMessageBox::Discard}) {
            QVERIFY(!browser.close());
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box && !box->text().contains("custom"));
            box->button(answer)->click();
            QCOMPARE(browser.isVisible(), answer == QMessageBox::Cancel);
        }
    }

    void reorder()
    {
        if (!(tilefinch_features() & TILEFINCH_FEATURE_DRAG_AND_DROP)) QSKIP("SDK has no drag events");
        QTemporaryFile fixture;
        QVERIFY(fixture.open());
        fixture.write(R"HTML(<meta name=viewport content="width=device-width,initial-scale=1">
          <title>Dashboard</title><body style="margin:0"><div draggable="true" id="A"
          style="height:100px;background:red">A</div><div style="height:100px;background:lime">B</div>
          <script>
          document.getElementById('A').ondragstart = e => {
              const rect = e.currentTarget.getBoundingClientRect();
              const item = {id:e.currentTarget.id, rect, offset:e.clientY-rect.top};
              e.dataTransfer.setData('widget',JSON.stringify(item));
          };
          document.body.ondragover = e => e.preventDefault();
          document.body.ondrop = e => {
              e.preventDefault();
              const item = JSON.parse(e.dataTransfer.getData('widget'));
              if (e.clientY-item.offset >= item.rect.height) {
                  document.body.appendChild(document.getElementById(item.id));
                  document.title = item.id+' moved';
              }
          };
          </script>)HTML");
        fixture.close();
        Browser browser;
        QVERIFY(browser.start({}, fixture.fileName()));
        browser.show();
        auto *page = browser.centralWidget();
        QTRY_COMPARE(page->grab().toImage().pixelColor(40, 40), QColor(Qt::red));
        QTest::mousePress(page, Qt::LeftButton, {}, QPoint(40, 40));
        QTest::mouseMove(page, QPoint(40, 140));
        QTest::mouseRelease(page, Qt::LeftButton, {}, QPoint(40, 140));
        QTRY_VERIFY(browser.windowTitle().startsWith("A moved"));
        QTRY_COMPARE(page->grab().toImage().pixelColor(40, 40), QColor(Qt::green));
    }

    void files()
    {
        if (!(tilefinch_features() & TILEFINCH_FEATURE_LOCAL_PAYLOADS)) QSKIP("SDK has no local payloads");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QTemporaryFile fixture;
        QVERIFY(fixture.open());
        fixture.write(R"HTML(<title>Files</title><body style="margin:0">
          <button style="width:120px;height:60px;background:red" onclick="document.title='Picking';pick.click()">Choose</button>
          <input hidden id="pick" type="file" onchange="document.title=this.files[0].name">
          <button style="width:120px;height:60px" onclick="save.click()">Export</button>
          <a hidden id="save" download="track.gpx" href="data:application/octet-stream;base64,YQBi"></a>)HTML");
        fixture.close();
        Browser browser;
        QVERIFY(browser.start({}, fixture.fileName()));
        browser.show();
        QTRY_VERIFY(browser.windowTitle().startsWith("Files"));
        QTRY_COMPARE(browser.centralWidget()->grab().toImage().pixelColor(12, 12), QColor(Qt::red));
        auto dialog = [&] { return browser.findChild<QFileDialog *>(); };
        QTest::mouseClick(browser.centralWidget(), Qt::LeftButton, {}, QPoint(45, 24));
        QTRY_VERIFY(browser.windowTitle().startsWith("Picking"));
        QTRY_VERIFY(dialog());
        dialog()->selectFile(fixture.fileName());
        static_cast<QDialog *>(dialog())->accept();
        QTRY_VERIFY(!dialog());
        QTRY_VERIFY(browser.windowTitle().startsWith(QFileInfo(fixture).fileName()));
        QTest::mouseClick(browser.centralWidget(), Qt::LeftButton, {}, QPoint(170, 24));
        QTRY_VERIFY(dialog());
        QFile saved(directory.filePath("track.gpx"));
        dialog()->setDirectory(directory.path());
        dialog()->selectFile("track.gpx");
        QTRY_COMPARE(dialog()->selectedFiles().value(0), saved.fileName());
        static_cast<QDialog *>(dialog())->accept();
        QTRY_VERIFY(!dialog());
        QVERIFY(saved.open(QFile::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("a\0b", 3));
    }

    void persistence()
    {
        if (!(tilefinch_features() & TILEFINCH_FEATURE_BUILTIN_HTTP)) QSKIP("SDK has no HTTP");
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *client = server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [client] {
                if (!client->peek(8192).contains("\r\n\r\n")) return;
                client->readAll();
                client->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n"
                              "<title>Loading</title><script>document.title=localStorage.getItem('key')||'Fresh';"
                              "localStorage.setItem('key','Saved')</script>");
                client->disconnectFromHost();
            });
        });
        const auto url = QString("http://127.0.0.1:%1/").arg(server.serverPort());
        for (auto title : {"Fresh", "Saved"}) {
            Browser browser;
            QVERIFY(browser.start(url, {}, 32, profile.path()));
            browser.show();
            QTRY_VERIFY(browser.windowTitle().startsWith(title));
        }
    }

#ifdef TILEFINCH_QT_AUDIO
    void audio()
    {
        if (!(tilefinch_features() & TILEFINCH_FEATURE_LOCAL_PAYLOADS)) QSKIP("SDK has no blob audio");
        if (!qEnvironmentVariableIsSet("TILEFINCH_TEST_QT_AUDIO"))
            QSKIP("Needs an audio output or test sink");
        QTemporaryFile fixture;
        QVERIFY(fixture.open());
        fixture.write(R"HTML(<title>Starting</title><script>
            const a=new Audio(), w=new Uint8Array(844), d=new DataView(w.buffer);
            w.fill(128,44);
            for (const [i,s] of [[0,'RIFF'],[8,'WAVEfmt '],[36,'data']])
              w.set(new TextEncoder().encode(s),i);
            for (const [i,v] of [[4,836],[16,16],[20,65537],[24,8000],[28,8000],[32,524289],[40,800]])
              d.setUint32(i,v,true);
            let played=0;
            a.onended=()=>{if (++played===2) document.title='Done'; else {document.title='Again';a.play()}};
            a.onerror=()=>document.title='Failed';
            a.src=URL.createObjectURL(new Blob([w],{type:'audio/wav'}));
            a.play().then(()=>document.title='Started',()=>document.title='Failed');
        </script>)HTML");
        fixture.close();
        Browser browser;
        QVERIFY(browser.start({}, fixture.fileName()));
        browser.show();
        QTRY_VERIFY(browser.windowTitle().startsWith("Done") || browser.windowTitle().startsWith("Failed"));
        QVERIFY(browser.windowTitle().startsWith("Done"));
    }
#endif

    void budgets()
    {
        QCOMPARE(Browser::DefaultMemoryMiB, 384u);
        Browser browser;
        QVERIFY(!browser.start({}, {}, 15));
        QVERIFY(!browser.start({}, {}, 513));
        QVERIFY(browser.start({}, {}, 32));
    }

    void pageInput()
    {
        QTemporaryFile fixture;
        QVERIFY(fixture.open());
        fixture.write(R"HTML(<!doctype html><title>Test</title>
          <meta name=viewport content="width=device-width, initial-scale=1">
          <style>body{margin:0}
          button{display:block;width:100%;height:180px;background:red}
          @media (max-width: 700px){button{background:#00ffff}}
          @media (min-width: 1100px){button{background:yellow}}
          input{display:block;width:200px;height:50px}</style>
          <button onclick="this.style.background='lime';document.title='Clicked'">Click</button>
          <input><div style="height:1600px;background:blue">Scroll target</div>)HTML");
        fixture.close();
        Browser browser;
        QVERIFY(browser.start({}, fixture.fileName()));
        browser.show();
        auto *page = browser.centralWidget();
        auto pixel = [page] {
            const auto frame = page->grab();
            return frame.toImage().pixelColor(QPoint(80, 80) * frame.devicePixelRatio());
        };
        QTRY_COMPARE(pixel(), QColor(Qt::red));
        browser.resize(1280, 720);
        QTRY_COMPARE(pixel(), QColor(Qt::yellow));
        browser.resize(612, 446);
        QTRY_COMPARE(pixel(), QColor(Qt::cyan));
        QTest::mouseClick(page, Qt::LeftButton, {}, QPoint(80, 80));
        QTRY_VERIFY(browser.windowTitle().startsWith("Clicked"));
        QTRY_COMPARE(pixel(), QColor(Qt::green));
        QTest::keyClick(page, Qt::Key_End);
        QTRY_COMPARE(pixel(), QColor(Qt::blue));
        QTest::keyClick(page, Qt::Key_Home);
        QTRY_COMPARE(pixel(), QColor(Qt::green));

        QTest::mouseClick(page, Qt::LeftButton, {}, QPoint(60, 205));
        QTest::keyClicks(page, "draft");
        QTest::keyClick(page, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(page, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QString("draft"));
        auto *home = browser.findChild<QAction *>("Home");
        home->trigger();
        QTRY_VERIFY(browser.findChild<QMessageBox *>());
        browser.findChild<QMessageBox *>()->reject();
        QTRY_VERIFY(!browser.findChild<QMessageBox *>());
        QCOMPARE(pixel(), QColor(Qt::green));
        home->trigger();
        QTRY_VERIFY(browser.findChild<QMessageBox *>());
        browser.findChild<QMessageBox *>()->button(QMessageBox::Discard)->click();
        QTRY_VERIFY(browser.windowTitle().startsWith("Tilefinch Home"));
    }

    void navigation()
    {
        if (!(tilefinch_features() & TILEFINCH_FEATURE_BUILTIN_HTTP)) QSKIP("SDK has no HTTP");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *client = server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [client, &requests] {
                if (!client->peek(8192).contains("\r\n\r\n")) return;
                const auto request = client->readAll();
                ++requests;
                if (request.startsWith("GET /slow ")) return;
                client->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n"
                              "<title>Network</title><a href='/slow'>Wait</a>");
                client->disconnectFromHost();
            });
        });
        Browser browser;
        QVERIFY(browser.start());
        browser.show();
        QTRY_VERIFY(browser.windowTitle().startsWith("Tilefinch Home"));
        auto *address = browser.findChild<QLineEdit *>();
        auto *page = browser.centralWidget();
        QVERIFY(address->text().isEmpty());
        QVERIFY(!browser.findChild<QAction *>("Back")->isEnabled());
        browser.findChild<QAction *>("Home")->trigger();
        QTest::keyClick(page, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(address->hasFocus());
        QTest::keyClicks(address, "ftp://example.test/");
        QTest::keyClick(address, Qt::Key_Return);
        QCOMPARE(browser.statusBar()->currentMessage(), QString("Invalid address"));
        QTest::keyClick(address, Qt::Key_Escape);
        QVERIFY(address->text().isEmpty());
        QVERIFY(!browser.findChild<QAction *>("Back")->isEnabled());
        QTest::keyClick(page, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(address->hasFocus());
        const auto url = QString("http://127.0.0.1:%1/").arg(server.serverPort());
        QTest::keyClicks(address, url);
        QTest::keyClick(address, Qt::Key_Return);
        QTRY_VERIFY(browser.windowTitle().startsWith("Network"));
        QCOMPARE(address->text(), url);
        browser.findChild<QAction *>("Back")->trigger();
        QTRY_VERIFY(browser.windowTitle().startsWith("Tilefinch Home"));
        browser.findChild<QAction *>("Forward")->trigger();
        QTRY_VERIFY(browser.windowTitle().startsWith("Network"));
        const auto before = requests;
        QTest::keyClick(page, Qt::Key_Tab);
        QTest::keyClick(page, Qt::Key_Return);
        QTRY_VERIFY(requests > before);
        auto *reload = browser.findChild<QAction *>("Reload");
        QTRY_COMPARE(reload->text(), QString("Stop"));
        reload->trigger();
        QTRY_COMPARE(browser.statusBar()->currentMessage(), QString("Cancelled"));
        QCOMPARE(address->text(), url);
        QVERIFY(browser.windowTitle().startsWith("Network"));
    }
};

QTEST_MAIN(Smoke)
#include "test.moc"
