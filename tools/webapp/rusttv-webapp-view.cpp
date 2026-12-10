// SPDX-License-Identifier: MIT
// rusttv-webapp-view.cpp -- Borderless 10-foot Qt6 WebEngine TV kiosk runner
// for RustTV / HY320F mainline Linux.
//
// Features:
//   - Fullscreen borderless Wayland window with black boot surface
//   - Isolated per-app persistent profile (~/.local/share/rusttv/webapps/<id>)
//   - Custom User-Agent (e.g. SmartTV UA for YouTube TV leanback UI)
//   - Optional injected D-pad spatial navigation JS for non-TV web sites
//   - Built-in .flatpakref 1-click installer hook (for flathub.org web app)
//   - TV remote Back / Escape handling

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QWebEngineDownloadRequest>
#include <QWebEngineFullScreenRequest>
#include <QWebEngineHistory>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineView>

static const char *kSpatialNavJs = R"JS(
(function() {
  if (window.__rusttvSpatialNav) return;
  window.__rusttvSpatialNav = true;

  const style = document.createElement('style');
  style.textContent = `
    .rusttv-focus {
      outline: 4px solid #38bdf8 !important;
      outline-offset: 3px !important;
      box-shadow: 0 0 18px rgba(56, 189, 248, 0.75) !important;
      border-radius: 6px !important;
      transition: outline-color 0.08s ease !important;
    }
  `;
  (document.head || document.documentElement).appendChild(style);

  const SEL = 'a[href], button:not([disabled]), input:not([disabled]):not([type="hidden"]), ' +
              'select:not([disabled]), textarea:not([disabled]), [role="button"], ' +
              '[role="link"], [role="menuitem"], [tabindex]:not([tabindex="-1"])';

  let current = null;

  function visibleFocusables() {
    const out = [];
    for (const el of document.querySelectorAll(SEL)) {
      const r = el.getBoundingClientRect();
      if (r.width < 4 || r.height < 4) continue;
      const cs = getComputedStyle(el);
      if (cs.visibility === 'hidden' || cs.display === 'none' || cs.opacity === '0') continue;
      out.push({ el, r, cx: r.left + r.width / 2, cy: r.top + r.height / 2 });
    }
    return out;
  }

  function setFocus(el) {
    if (current && current !== el) current.classList.remove('rusttv-focus');
    current = el;
    if (!current) return;
    current.classList.add('rusttv-focus');
    try { current.focus({ preventScroll: true }); } catch (_) {}
    current.scrollIntoView({ behavior: 'smooth', block: 'center', inline: 'center' });
  }

  function move(dir) {
    const items = visibleFocusables();
    if (!items.length) return;
    if (!current || !document.contains(current)) {
      const inView = items.find(i => i.r.top >= 0 && i.r.left >= 0) || items[0];
      setFocus(inView.el);
      return;
    }
    const cr = current.getBoundingClientRect();
    const cx = cr.left + cr.width / 2;
    const cy = cr.top + cr.height / 2;
    let best = null, bestScore = Infinity;

    for (const it of items) {
      if (it.el === current) continue;
      const dx = it.cx - cx;
      const dy = it.cy - cy;
      let primary = 0, ortho = 0;
      if (dir === 'ArrowRight')      { if (dx <= 4) continue;  primary = dx;  ortho = Math.abs(dy); }
      else if (dir === 'ArrowLeft')  { if (dx >= -4) continue; primary = -dx; ortho = Math.abs(dy); }
      else if (dir === 'ArrowDown')  { if (dy <= 4) continue;  primary = dy;  ortho = Math.abs(dx); }
      else if (dir === 'ArrowUp')    { if (dy >= -4) continue; primary = -dy; ortho = Math.abs(dx); }
      const score = primary + ortho * 2.5;
      if (score < bestScore) { bestScore = score; best = it.el; }
    }
    if (best) {
      setFocus(best);
    } else if (dir === 'ArrowDown') {
      window.scrollBy({ top: window.innerHeight * 0.45, behavior: 'smooth' });
    } else if (dir === 'ArrowUp') {
      window.scrollBy({ top: -window.innerHeight * 0.45, behavior: 'smooth' });
    }
  }

  document.addEventListener('keydown', function(e) {
    const ae = document.activeElement;
    const inText = ae && (ae.tagName === 'INPUT' || ae.tagName === 'TEXTAREA' || ae.isContentEditable);
    if (inText && (e.key === 'ArrowLeft' || e.key === 'ArrowRight')) return;
    if (['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'].includes(e.key)) {
      e.preventDefault();
      e.stopPropagation();
      move(e.key);
    } else if (e.key === 'Enter' && current && !inText) {
      e.preventDefault();
      current.click();
    }
  }, true);
})();
)JS";

class KioskPage : public QWebEnginePage {
public:
    KioskPage(QWebEngineProfile *profile, QObject *parent = nullptr)
        : QWebEnginePage(profile, parent) {}

protected:
    QWebEnginePage *createWindow(WebWindowType) override {
        // Keep popups / target=_blank inside the single fullscreen TV view.
        return this;
    }
};

class KioskView : public QWebEngineView {
public:
    KioskView(bool tvNativeBack, QWidget *parent = nullptr)
        : QWebEngineView(parent), tvNativeBack_(tvNativeBack) {
        setStyleSheet("background-color: #000000;");
        toast_ = new QLabel(this);
        toast_->setStyleSheet(
            "background-color: rgba(15, 23, 42, 230);"
            "color: #f8fafc;"
            "border: 2px solid #38bdf8;"
            "border-radius: 12px;"
            "padding: 14px 24px;"
            "font-size: 20px;"
            "font-weight: 600;");
        toast_->hide();
        toastTimer_ = new QTimer(this);
        toastTimer_->setSingleShot(true);
        connect(toastTimer_, &QTimer::timeout, toast_, &QWidget::hide);
    }

    void showToast(const QString &msg, int ms = 4500) {
        toast_->setText(msg);
        toast_->adjustSize();
        toast_->move((width() - toast_->width()) / 2, height() - toast_->height() - 48);
        toast_->raise();
        toast_->show();
        toastTimer_->start(ms);
    }

protected:
    void resizeEvent(QResizeEvent *e) override {
        QWebEngineView::resizeEvent(e);
        if (toast_->isVisible()) {
            toast_->move((width() - toast_->width()) / 2, height() - toast_->height() - 48);
        }
    }

    void keyPressEvent(QKeyEvent *e) override {
        if ((e->modifiers() & Qt::ControlModifier && e->key() == Qt::Key_Q) ||
            e->key() == Qt::Key_HomePage) {
            qApp->quit();
            return;
        }
        if (e->key() == Qt::Key_Back) {
            if (!tvNativeBack_) {
                if (history()->canGoBack()) {
                    back();
                } else {
                    qApp->quit();
                }
                return;
            }
            // For TV-native apps (e.g. YouTube TV), translate Back to Escape.
            QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QWebEngineView::keyPressEvent(&esc);
            return;
        }
        QWebEngineView::keyPressEvent(e);
    }

private:
    bool tvNativeBack_ = false;
    QLabel *toast_ = nullptr;
    QTimer *toastTimer_ = nullptr;
};

int main(int argc, char *argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "wayland");
    // Keep Chromium memory footprint modest on 1 GB RAM devices.
    if (qEnvironmentVariableIsEmpty("QTWEBENGINE_CHROMIUM_FLAGS"))
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS",
                "--autoplay-policy=no-user-gesture-required "
                "--enable-gpu-rasterization "
                "--ignore-gpu-blocklist "
                "--disable-features=TranslateUI");

    QApplication app(argc, argv);
    app.setApplicationName("tvwebapp");

    QCommandLineParser parser;
    parser.addHelpOption();
    QCommandLineOption optId("id", "Web app profile ID", "id", "default");
    QCommandLineOption optTitle("title", "Window title", "title", "Web App");
    QCommandLineOption optUa("user-agent", "Custom HTTP User-Agent", "ua", "");
    QCommandLineOption optZoom("zoom", "Page zoom factor", "factor", "1.0");
    QCommandLineOption optSpatial("spatial-nav", "Inject D-pad spatial navigation JS");
    QCommandLineOption optTvBack("tv-back", "Forward Back key as Escape for 10-foot TV UIs");
    parser.addOption(optId);
    parser.addOption(optTitle);
    parser.addOption(optUa);
    parser.addOption(optZoom);
    parser.addOption(optSpatial);
    parser.addOption(optTvBack);
    parser.addPositionalArgument("url", "URL to open");
    parser.process(app);

    const QStringList args = parser.positionalArguments();
    if (args.isEmpty()) {
        qWarning("usage: rusttv-webapp-view [--id ID] [--title TITLE] [--user-agent UA] [--zoom 1.0] [--spatial-nav] [--tv-back] <url>");
        return 1;
    }

    const QString id = parser.value(optId);
    // Distinct Wayland app_id per web app (must NOT contain "rusttv" so the
    // launcher's toplevel tracker doesn't mistake it for the Home window).
    const QString desktopId = "tvwebapp-" + id;
    app.setApplicationName(desktopId);
    QGuiApplication::setDesktopFileName(desktopId);
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                            + "/rusttv/webapps/" + id;
    QDir().mkpath(dataDir);

    auto *profile = new QWebEngineProfile(id, &app);
    profile->setPersistentStoragePath(dataDir + "/storage");
    profile->setCachePath(dataDir + "/cache");
    profile->setPersistentCookiesPolicy(QWebEngineProfile::ForcePersistentCookies);
    profile->setHttpCacheMaximumSize(64 * 1024 * 1024);

    if (!parser.value(optUa).isEmpty())
        profile->setHttpUserAgent(parser.value(optUa));

    if (parser.isSet(optSpatial)) {
        QWebEngineScript script;
        script.setName("rusttv-spatial-nav");
        script.setSourceCode(QString::fromUtf8(kSpatialNavJs));
        script.setInjectionPoint(QWebEngineScript::DocumentReady);
        script.setWorldId(QWebEngineScript::MainWorld);
        script.setRunsOnSubFrames(false);
        profile->scripts()->insert(script);
    }

    auto *view = new KioskView(parser.isSet(optTvBack));
    auto *page = new KioskPage(profile, view);
    view->setPage(page);
    view->setWindowTitle(parser.value(optTitle));
    view->setZoomFactor(parser.value(optZoom).toDouble());

    auto *settings = page->settings();
    settings->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
    settings->setAttribute(QWebEngineSettings::PlaybackRequiresUserGesture, false);
    settings->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, true);
    settings->setAttribute(QWebEngineSettings::LocalStorageEnabled, true);
    settings->setAttribute(QWebEngineSettings::SpatialNavigationEnabled, false);

    QObject::connect(page, &QWebEnginePage::fullScreenRequested,
                     view, [](QWebEngineFullScreenRequest req) { req.accept(); });

    // Built-in 1-click .flatpakref installer (turns flathub.org into a zero-maintenance store!)
    QObject::connect(profile, &QWebEngineProfile::downloadRequested,
                     view, [view](QWebEngineDownloadRequest *dl) {
        const QString fname = dl->downloadFileName();
        if (!fname.endsWith(".flatpakref", Qt::CaseInsensitive)) {
            dl->cancel();
            return;
        }
        const QString dstDir = "/tmp";
        dl->setDownloadDirectory(dstDir);
        dl->setDownloadFileName(fname);
        dl->accept();
        const QString fullPath = dstDir + "/" + fname;
        const QString appLabel = QFileInfo(fname).completeBaseName();
        view->showToast("Downloading " + appLabel + "...", 5000);

        QObject::connect(dl, &QWebEngineDownloadRequest::isFinishedChanged,
                         view, [view, dl, fullPath, appLabel]() {
            if (!dl->isFinished()) return;
            view->showToast("Installing " + appLabel + " (Flatpak)...", 15000);
            auto *proc = new QProcess(view);
            QObject::connect(proc, &QProcess::finished,
                             view, [view, proc, appLabel, fullPath](int code, QProcess::ExitStatus) {
                QFile::remove(fullPath);
                if (code == 0)
                    view->showToast("Installed " + appLabel + "! Available on Home.", 6000);
                else
                    view->showToast("Failed to install " + appLabel + " (code " + QString::number(code) + ")", 6000);
                proc->deleteLater();
            });
            proc->start("flatpak", {"install", "--user", "-y", "--noninteractive", fullPath});
        });
    });

    view->load(QUrl::fromUserInput(args.first()));
    view->showFullScreen();
    return app.exec();
}
