#include "ui/MainWindow.h"
#include "ui/PenLiftFilter.h"
#include "ui/welcome/WelcomeStartup.h"
#include "ui/editor/EditorChrome.h"

#include "core/FontCatalog.h"

#include <QApplication>
#include <QPalette>
#include <QScreen>
#include <QFontDatabase>
#ifdef FINILY_DEV_SNAPSHOTS
#include <QFile>
#include <QKeySequence>
#include <QMouseEvent>
#include <QTimer>
#include <QWindow>
#endif
#include <QCoreApplication>
#include <QFileInfo>
#include <QEvent>
#include <QElapsedTimer>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QStringList>

namespace {

// Los temas de escritorio de Qt (qt6engine, qt6ct, KDE) reemplazan la fuente de la
// aplicación al arrancar o al cambiar de tema. Finily conserva la suya.
class AppFontKeeper : public QObject {
public:
    explicit AppFontKeeper(const QFont& font) : m_font(font) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::ApplicationFontChange && watched == qApp
            && QApplication::font().families() != m_font.families())
            QMetaObject::invokeMethod(this, [this] { QApplication::setFont(m_font); }, Qt::QueuedConnection);
        return QObject::eventFilter(watched, event);
    }

private:
    QFont m_font;
};

} // namespace

#ifdef FINILY_DEV_SNAPSHOTS
namespace finily {
void runBench(MainWindow& window, const QString& doc, const QString& out);
void runSaveCheck(MainWindow& window, const QString& doc, const QString& out);
void runSplitCheck(MainWindow& window, const QString& docA, const QString& out);
}
#endif

#ifdef __GLIBC__
#include <malloc.h>
#endif

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QSocketNotifier>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>

// «Iniciar clase» y «Terminar clase» avisan con SIGUSR1 y SIGUSR2: así no hay que buscar el botón.
static int classPipe[2] = {-1, -1};

static void listenForClass(finily::MainWindow& window) {
    if (pipe2(classPipe, O_CLOEXEC | O_NONBLOCK) != 0)
        return;
    auto* notifier = new QSocketNotifier(classPipe[0], QSocketNotifier::Read, &window);
    QObject::connect(notifier, &QSocketNotifier::activated, &window, [&window] {
        char order = 0;
        while (read(classPipe[0], &order, 1) == 1)
            window.setClassMode(order == '1');
    });
    struct sigaction action = {};
    action.sa_flags = SA_RESTART;
    action.sa_handler = [](int signal) {
        const char order = signal == SIGUSR1 ? '1' : '0';
        [[maybe_unused]] const auto sent = write(classPipe[1], &order, 1);
    };
    sigaction(SIGUSR1, &action, nullptr);
    sigaction(SIGUSR2, &action, nullptr);
}
#endif

int main(int argc, char* argv[]) {
#ifdef __GLIBC__
    // Guardar, dibujar y las miniaturas usan varios hilos y cada uno abriría su propia reserva de memoria,
    // que luego apenas se devuelve (medido: 340 MB en vez de unos 190 con una pizarra grande).
    // Dos reservas bastan, y los bloques grandes (imágenes, archivos) van sueltos y vuelven al liberarse.
    mallopt(M_ARENA_MAX, 2);
    mallopt(M_MMAP_THRESHOLD, 1024 * 1024);
#endif
    // Qt 6 activa el escalado High-DPI por defecto; fijamos la política de redondeo.
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    // Wacom en Wayland/Hyprland: sin esto, los eventos de tableta que CanvasWidget
    // acepta (al propagar desde la barra) suprimen los clics sintéticos del lápiz.
    QCoreApplication::setAttribute(Qt::AA_SynthesizeMouseForUnhandledTabletEvents, true);
    // Latencia de tinta: procesar TODOS los puntos del lápiz (200+ Hz), sin compresión de Qt.
    QCoreApplication::setAttribute(Qt::AA_CompressTabletEvents, false);
    QCoreApplication::setAttribute(Qt::AA_CompressHighFrequencyEvents, false);

    QApplication app(argc, argv);
    // Registra una sola vez las 10 fuentes OFL embebidas (incluida Inter) antes
    // de construir cualquier widget o de resolver fuentes para el texto rico.
    finily::registerBundledFonts();
    QApplication::setApplicationName("Finily");
    QApplication::setApplicationDisplayName("Finily");
    QApplication::setOrganizationName("Finily");
    QApplication::setOrganizationDomain("finily.app");
    QGuiApplication::setDesktopFileName(QStringLiteral("finily"));
    QApplication::setApplicationVersion(QStringLiteral(FINILY_VERSION));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/resources/icons/app/finily-app.svg")));

    // Inter va embebida (resources/fonts, licencia OFL) para que se vea igual
    // en Linux y Windows; si no cargara, se usa la del sistema.
    QString interFamily = QStringLiteral("Inter");
    const int interId = QFontDatabase::addApplicationFont(QStringLiteral(":/resources/fonts/InterVariable.ttf"));
    if (interId >= 0 && !QFontDatabase::applicationFontFamilies(interId).isEmpty())
        interFamily = QFontDatabase::applicationFontFamilies(interId).constFirst();
    QFont uiFont = QApplication::font();
#ifdef Q_OS_WIN
    uiFont.setFamilies({interFamily, QStringLiteral("Segoe UI"), uiFont.family()});
#else
    uiFont.setFamilies({interFamily, QStringLiteral("SF Pro Text"),
                        QStringLiteral("Noto Sans"), QStringLiteral("sans-serif")});
    uiFont.setHintingPreference(QFont::PreferNoHinting);
#endif
    QApplication::setFont(uiFont);
    finily::AppTooltips tooltips;
    app.installEventFilter(&tooltips);
    AppFontKeeper fontKeeper(uiFont);
    app.installEventFilter(&fontKeeper);
    finily::PenLiftFilter penLift;
    app.installEventFilter(&penLift);

    const QString path = QApplication::arguments().value(1);
    const bool openingFile = !path.isEmpty() && QFileInfo::exists(path);
    bool firstLaunch = false;
#ifdef FINILY_DEV_SNAPSHOTS
    if (qEnvironmentVariableIsEmpty("FINILY_SNAPSHOT") && qEnvironmentVariableIsEmpty("FINILY_BENCH")
        && qEnvironmentVariableIsEmpty("FINILY_SAVE_CHECK") && qEnvironmentVariableIsEmpty("FINILY_SPLIT_CHECK"))
#endif
        firstLaunch = finily::welcome::consumeFirstLaunch();

    finily::MainWindow window;
#ifdef Q_OS_ANDROID
    window.showFullScreen(); // sin las barras del sistema encima de la hoja
#else
    window.openOnScreen();
#endif
    if (openingFile)
        window.openInitialFile(path);
    else if (firstLaunch)
        window.showWelcome();
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    listenForClass(window);
#endif

#ifdef FINILY_DEV_SNAPSHOTS
    // Solo desarrollo: FINILY_SNAPSHOT=archivo.png guarda una captura de la
    // ventana (sirve también con QT_QPA_PLATFORM=offscreen) y sale.
    const QString benchOut = qEnvironmentVariable("FINILY_BENCH");
    if (!benchOut.isEmpty()) {
        window.resize(1600, 1000);
        QTimer::singleShot(600, &window, [&window, benchOut] {
            finily::runBench(window, QApplication::arguments().value(1), benchOut);
            QApplication::quit();
        });
    }
    const QString saveCheckOut = qEnvironmentVariable("FINILY_SAVE_CHECK");
    if (!saveCheckOut.isEmpty()) {
        window.resize(1600, 1000);
        QTimer::singleShot(600, &window, [&window, saveCheckOut] {
            finily::runSaveCheck(window, QApplication::arguments().value(1), saveCheckOut);
            QCoreApplication::exit(0); // sin closeEvent, a diferencia de quit()
        });
    }
    const QString splitCheckOut = qEnvironmentVariable("FINILY_SPLIT_CHECK");
    if (!splitCheckOut.isEmpty()) {
        window.resize(1600, 1000);
        QTimer::singleShot(600, &window, [&window, splitCheckOut] {
            finily::runSplitCheck(window, QApplication::arguments().value(1), splitCheckOut);
            QCoreApplication::exit(0);
        });
    }
    const QString snapshotPath = qEnvironmentVariable("FINILY_SNAPSHOT");
    if (!snapshotPath.isEmpty()) {
        const QStringList snapSize = qEnvironmentVariable("FINILY_SNAPSHOT_SIZE").split(QLatin1Char('x'));
        window.resize(snapSize.value(0).toInt() > 0 ? snapSize.value(0).toInt() : 1280,
                      snapSize.value(1).toInt() > 0 ? snapSize.value(1).toInt() : 800);
        // FINILY_SNAPSHOT_SEQ=carpeta;inicio;fin;x,y,ancho,alto graba lo que hay de verdad en pantalla, también
        // lo que se quedó sin repintar (grab() lo volvería a pintar todo).
        const QStringList seq = qEnvironmentVariable("FINILY_SNAPSHOT_SEQ").split(QLatin1Char(';'));
        if (seq.size() == 4) {
            const QStringList c = seq.at(3).split(QLatin1Char(','));
            const QRect crop(c.at(0).toInt(), c.at(1).toInt(), c.at(2).toInt(), c.at(3).toInt());
            auto* clock = new QElapsedTimer; clock->start();
            auto* rec = new QTimer(&window);
            QObject::connect(rec, &QTimer::timeout, &window, [&window, seq, crop, clock, rec] {
                const qint64 ms = clock->elapsed();
                static QVector<std::pair<qint64, QPixmap>> shots;
                if (ms > seq.at(2).toInt()) {
                    rec->stop();
                    for (const auto& s : std::as_const(shots))
                        s.second.save(QStringLiteral("%1/%2.png").arg(seq.at(0)).arg(s.first, 6, 10, QLatin1Char('0')));
                    QApplication::quit();
                    return;
                }
                if (ms >= seq.at(1).toInt())
                    shots.append({ms, window.screen()->grabWindow(window.winId(), crop.x(), crop.y(), crop.width(), crop.height())});
            });
            rec->start(8);
        }
        // FINILY_SNAPSHOT_SPLIT=archivo abre ese documento al lado (vista dividida).
        const QString splitDoc = qEnvironmentVariable("FINILY_SNAPSHOT_SPLIT");
        int lastMs = splitDoc.isEmpty() ? 0 : 1700;
        if (!splitDoc.isEmpty())
            QTimer::singleShot(700, &window, [&window, splitDoc] { window.snapshotSplit(splitDoc); });
        // FINILY_SNAPSHOT_CLICKS="ms:x,y;ms:x,y>x2,y2" pulsa o arrastra por esos puntos; con «!» al final no suelta el botón;
        // con «D», doble clic; con «d», botón derecho; con «h», solo pasa por encima; «ms:kEsc» pulsa esa tecla.
        for (const QString& step : qEnvironmentVariable("FINILY_SNAPSHOT_CLICKS").split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            const int ms = step.section(QLatin1Char(':'), 0, 0).toInt();
            lastMs = qMax(lastMs, ms);
            if (const QString key = step.section(QLatin1Char(':'), 1); key.startsWith(QLatin1Char('k'))) {
                QTimer::singleShot(ms, Qt::PreciseTimer, &window, [&window, key] {
                    const QKeyCombination c = QKeySequence(key.mid(1))[0];
                    const QString text = c.keyboardModifiers() == Qt::NoModifier && key.size() == 2 ? key.mid(1) : QString();
                    for (const QEvent::Type ty : {QEvent::KeyPress, QEvent::KeyRelease}) {
                        QKeyEvent e(ty, c.key(), c.keyboardModifiers(), text);
                        QApplication::sendEvent(window.windowHandle(), &e);
                    }
                });
                continue;
            }
            const bool hold = step.endsWith(QLatin1Char('!'));
            const bool hover = step.endsWith(QLatin1Char('h'));
            const bool twice = step.endsWith(QLatin1Char('D'));
            const Qt::MouseButton button = step.endsWith(QLatin1Char('d')) ? Qt::RightButton : Qt::LeftButton;
            QVector<QPointF> pts;
            for (QString s : step.section(QLatin1Char(':'), 1).remove(QLatin1Char('!')).remove(QLatin1Char('d')).remove(QLatin1Char('D')).remove(QLatin1Char('h')).split(QLatin1Char('>')))
                pts.append(QPointF(s.section(QLatin1Char(','), 0, 0).toDouble(), s.section(QLatin1Char(','), 1).toDouble()));
            QTimer::singleShot(ms, Qt::PreciseTimer, &window, [&window, pts, hold, hover, twice, button] {
                // Por la ventana, como el ratón de verdad: Qt decide a quién le toca cada evento.
                const auto send = [&](QEvent::Type ty, const QPointF& at, Qt::MouseButtons bs) {
                    QMouseEvent e(ty, at, window.mapToGlobal(at), ty == QEvent::MouseMove ? Qt::NoButton : button, bs, Qt::NoModifier);
                    QApplication::sendEvent(window.windowHandle(), &e);
                };
                send(QEvent::MouseMove, pts.first(), Qt::NoButton);
                if (hover)
                    return;
                send(QEvent::MouseButtonPress, pts.first(), button);
                for (int k = 1; k < pts.size(); ++k)
                    for (int i = 1; i <= 12; ++i)
                        send(QEvent::MouseMove, pts[k - 1] + (pts[k] - pts[k - 1]) * i / 12.0, button);
                if (!hold)
                    send(QEvent::MouseButtonRelease, pts.last(), Qt::NoButton);
                if (twice) {
                    send(QEvent::MouseButtonDblClick, pts.last(), button);
                    send(QEvent::MouseButtonRelease, pts.last(), Qt::NoButton);
                }
            });
        }
        QTimer::singleShot(qMax(qMax(1200, lastMs ? lastMs + 900 : 0), seq.size() == 4 ? seq.at(2).toInt() + 20000 : 0), &window, [&window, snapshotPath] {
            const QString ram = qEnvironmentVariable("FINILY_SNAPSHOT_RAM"); // memoria propia, en KB
            QFile in(QStringLiteral("/proc/self/smaps_rollup")), out(ram);
            if (!ram.isEmpty() && in.open(QIODevice::ReadOnly) && out.open(QIODevice::WriteOnly))
                for (const QByteArray& l : in.readAll().split('\n'))
                    if (l.startsWith("Private_Dirty:") || l.startsWith("Rss:"))
                        out.write(l + '\n');
            // FINILY_SNAPSHOT_REAL=archivo guarda antes lo que había de verdad: si difiere de grab(), algo quedó sin repintar.
            if (const QString real = qEnvironmentVariable("FINILY_SNAPSHOT_REAL"); !real.isEmpty())
                window.screen()->grabWindow(window.winId()).save(real);
            window.grab().save(snapshotPath);
            QApplication::quit();
        });
    }
#endif

    return QApplication::exec();
}
