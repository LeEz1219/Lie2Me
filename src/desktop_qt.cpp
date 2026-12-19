#include "desktop_app.hpp"
#include <QApplication>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFuture>
#include <QIcon>
#include <QPromise>
#include <QThreadPool>
#include <QTimer>
#include <QWebChannel>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineView>

namespace sl {
void DesktopApp::showFolder(const fs::path &path) {
    auto url = QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath());
    QMetaObject::invokeMethod(qApp, [url] { QDesktopServices::openUrl(url); }, Qt::QueuedConnection);
}

namespace {
// The private profile can only load the installed UI and inline preview images.
class LocalAssets final : public QWebEngineUrlRequestInterceptor {
    const QString directory;

  public:
    explicit LocalAssets(const QUrl &index) : directory(QFileInfo(index.toLocalFile()).canonicalPath()) {}
    void interceptRequest(QWebEngineUrlRequestInfo &info) override {
        auto url = info.requestUrl();
        if (url.scheme() == "data" && info.resourceType() == QWebEngineUrlRequestInfo::ResourceTypeImage)
            return;
        info.block(!url.isLocalFile() || !url.host().isEmpty() ||
                   QFileInfo(url.toLocalFile()).canonicalPath() != directory);
    }
};

class LocalPage final : public QWebEnginePage {
    const QUrl index;
    bool acceptNavigationRequest(const QUrl &url, NavigationType, bool mainFrame) override {
        return mainFrame && url == index;
    }

  public:
    LocalPage(QWebEngineProfile *profile, const QUrl &url) : QWebEnginePage(profile), index(url) {}
};

// Qt WebChannel resolves a returned future on the main thread. Keep native
// dialogs there, and serialize the same application actions as the GTK host.
class Bridge final : public QObject {
    Q_OBJECT
    DesktopApp app;
    QWidget *window;
    std::atomic<int> pending{0};
    QThreadPool worker;

  public:
    bool smokeOK = false;
    Bridge(QWidget *parent, const fs::path &root, const fs::path &home, const fs::path &initial,
           Options opts, bool smoke)
        : app(root, home, initial, std::move(opts), smoke), window(parent) {
        worker.setMaxThreadCount(1);
    }
    ~Bridge() override {
        worker.clear();
        worker.waitForDone();
    }

    Q_INVOKABLE QFuture<QVariantMap> postMessage(const QString &request) {
        auto reply = std::make_shared<QPromise<QVariantMap>>();
        reply->start();
        auto future = reply->future();
        if (app.smoke && (request == "pass" || request == "fail")) {
            smokeOK = request == "pass";
            reply->addResult(QVariantMap{});
            reply->finish();
            QApplication::quit();
            return future;
        }
        try {
            auto bytes = request.toUtf8();
            if (bytes.size() > 16384 || pending >= 32)
                throw runtime_error("Invalid request.");
            auto message = Json::parse(bytes.begin(), bytes.end());
            auto key = getstr(message, "key");
            auto args = message.at("args");
            fs::path selected;
            if (key == "file" && !app.smoke) {
                auto name = QFileDialog::getOpenFileName(window, "Choose local audio or video");
                if (!name.isEmpty())
                    selected = QFileInfo(name).filesystemFilePath();
            }
            ++pending;
            worker.start([this, reply, key, args = std::move(args), selected] {
                QVariantMap result;
                try {
                    result["value"] = QString::fromStdString(dump(app.action(key, args, selected)));
                } catch (const std::exception &e) {
                    result["error"] = QString::fromUtf8(e.what());
                }
                --pending;
                reply->addResult(std::move(result));
                reply->finish();
            });
        } catch (const std::exception &e) {
            reply->addResult(QVariantMap{{"error", QString::fromUtf8(e.what())}});
            reply->finish();
        }
        return future;
    }
};

// Install the existing promise-based WebKit bridge before deferred UI scripts.
// The Qt client ships as an embedded resource and needs no network connection.
QWebEngineScript clientScript() {
    QFile client(":/qtwebchannel/qwebchannel.js");
    if (!client.open(QIODevice::ReadOnly))
        throw runtime_error("The desktop bridge is missing. Please reinstall Lie2Me.");
    QWebEngineScript script;
    script.setWorldId(QWebEngineScript::MainWorld);
    script.setInjectionPoint(QWebEngineScript::DocumentCreation);
    script.setSourceCode(QString::fromUtf8(client.readAll()) + QStringLiteral(R"js(
;(() => {
 const ready = new Promise(resolve => {
  new QWebChannel(qt.webChannelTransport, channel => resolve(channel.objects.lie2me))
 })
 const lie2me = {async postMessage(request) {
  const bridge = await ready
  const reply = await bridge.postMessage(request)
  if (reply.error) throw new Error(reply.error)
  return reply.value
 }}
 window.webkit = {messageHandlers: {lie2me}}
})()
)js"));
    return script;
}
} // namespace

int desktop(const fs::path &root, const fs::path &home, const fs::path &initial, Options opts, bool smoke) {
    if (!initial.empty() && !fs::is_regular_file(initial))
        throw runtime_error("Choose a local recording.");
    QApplication::setApplicationName(appName);
    const auto index = QUrl::fromLocalFile(QFileInfo(fs::canonical(root / "ui/index.html")).filePath());
    LocalAssets assets(index);
    QWebEngineProfile profile;
    profile.setUrlRequestInterceptor(&assets);
    QWebEngineView window;
    Bridge bridge(&window, root, home, initial, std::move(opts), smoke);
    QWebChannel channel;
    channel.registerObject("lie2me", &bridge);
    LocalPage page(&profile, index);
    page.setWebChannel(&channel);
    page.scripts().insert(clientScript());
    page.settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
    page.settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
    QObject::connect(&page, &QWebEnginePage::renderProcessTerminated, [] { QApplication::exit(1); });
    window.setPage(&page);
    window.setAcceptDrops(false);
    window.setContextMenuPolicy(Qt::NoContextMenu);
    window.setWindowTitle(appName);
    window.setWindowIcon(QIcon(QFileInfo(root / "ui/lie2me.svg").filePath()));
    window.setMinimumSize(840, 580);
    window.resize(1280, 800);
    if (smoke) {
        window.setAttribute(Qt::WA_DontShowOnScreen);
        QTimer::singleShot(150000, &window, [] { QApplication::exit(1); });
    }
    window.load(index);
    window.show();
    int result = QApplication::exec();
    if (!smoke)
        return result;
    std::cerr << (bridge.smokeOK ? "Native desktop smoke passed." : "Desktop smoke failed.") << "\n";
    return bridge.smokeOK ? 0 : 1;
}
} // namespace sl
#include "desktop_qt.moc"
