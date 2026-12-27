#include "ui/welcome/WelcomeArt.h"
#include "ui/welcome/WelcomeButton.h"
#include "ui/welcome/WelcomeDrawing.h"

#include <QApplication>
#include <QByteArray>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QIcon>
#include <QIODevice>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSaveFile>
#include <QScreen>
#include <QString>
#include <QSvgRenderer>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

#include <algorithm>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>

namespace {

using finily::welcome::Button;

class InstallerWindow final : public QWidget {
public:
    InstallerWindow(const QDir& directory, HANDLE setup)
        : QWidget(nullptr, Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::Window),
          m_directory(directory), m_setup(setup),
          m_install(Button::Kind::Primary, tr("Instalar"), this) {
        setWindowTitle(QStringLiteral("Finily"));
        QPixmap icon(64, 64);
        icon.fill(Qt::transparent);
        {
            QPainter painter(&icon);
            m_logo.render(&painter);
        }
        setWindowIcon(QIcon(icon));
        setAttribute(Qt::WA_TranslucentBackground);
        setFixedSize(760, 460);
        if (const QScreen* display = screen())
            move(display->availableGeometry().center() - rect().center());
        const QSize button = m_install.sizeHint();
        m_install.setGeometry((width() - button.width())/2, height() - 40 - button.height(),
                              button.width(), button.height());
        connect(&m_install, &Button::clicked, this, [this] {
            if (!record("start", "1"))
                return;
            m_copying = true;
            m_install.setEnabled(false);
            m_transition.setStartValue(0.0);
            m_transition.setEndValue(1.0);
            m_transition.start();
        });
        m_transition.setDuration(350);
        m_motion.setDuration(180);
        for (auto* animation : {&m_transition, &m_motion})
            connect(animation, &QVariantAnimation::valueChanged, this, [this] { update(); });
        m_poll.setInterval(50);
        connect(&m_poll, &QTimer::timeout, this, [this] { poll(); });
        m_poll.start();
    }

    bool ready() const { return record("ready", QByteArray::number(GetCurrentProcessId())); }

protected:
    void closeEvent(QCloseEvent* event) override {
        if (m_copying) {
            event->ignore();
            return;
        }
        record("cancel", "1");
        event->accept();
    }

    void paintEvent(QPaintEvent*) override {
        using namespace finily::welcome;
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
        QPainterPath window;
        window.addRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5), 28, 28);
        const double transition = m_transition.currentValue().toDouble();
        p.fillPath(window, Qt::white);
        p.save();
        p.setClipPath(window);
        const QScreen* display = screen();
        paintInstallerInk(p, size(), display ? display->geometry().size() : QSize(1440, 900),
                          m_motion.currentValue().toDouble());
        p.restore();
        p.strokePath(window, QPen(QColor("#E4E7ED"), 1));
        m_install.setAppearance(1 - unit(transition * 350/300), false);
        p.setOpacity(1 - transition);
        m_logo.render(&p, QRectF((width() - 72)/2.0, 44, 72, 72));
        p.setFont(finily::welcome::font(30, QFont::DemiBold, -.6));
        p.setPen(QColor("#1D1D1F"));
        p.drawText(QRectF(0, 124, width(), 43.5), Qt::AlignCenter, QStringLiteral("Finily"));
        p.setFont(finily::welcome::font(17));
        p.setPen(QColor("#6B6B70"));
        p.drawText(QRectF(0, 167.5, width(), 24.65), Qt::AlignCenter,
                   tr("Tu pizarra para escribir, enseñar y explicar"));
        p.setOpacity(unit(transition * 350/300));
        p.drawText(QRectF(0, height() - 120 - 24.65, width(), 24.65), Qt::AlignCenter,
                   m_done ? tr("Listo") : tr("Copiando Finily"));
    }

private:
    bool record(const char* name, const QByteArray& value) const {
        QSaveFile file(m_directory.filePath(QString::fromLatin1(name)));
        return file.open(QIODevice::WriteOnly) && file.write(value) == value.size() && file.commit();
    }

    bool exists(const char* name) const {
        return QFileInfo::exists(m_directory.filePath(QString::fromLatin1(name)));
    }

    void advance(double value) {
        if (value <= m_motion.endValue().toDouble())
            return;
        const double current = m_motion.currentValue().toDouble();
        m_motion.stop();
        m_motion.setStartValue(current);
        m_motion.setEndValue(value);
        m_motion.start();
    }

    void poll() {
        if (WaitForSingleObject(m_setup, 0) != WAIT_TIMEOUT || exists("stop")) {
            QCoreApplication::exit(0);
            return;
        }
        if (!m_copying || m_done)
            return;
        if (exists("done")) {
            m_done = true;
            advance(1);
            update();
            QTimer::singleShot(350, this, [] { QCoreApplication::exit(0); });
            return;
        }
        if (!m_progress) {
            QFile file(m_directory.filePath(QStringLiteral("progress")));
            if (file.open(QIODevice::ReadOnly)) {
                const auto handle = reinterpret_cast<HWND>(quintptr(file.readAll().trimmed().toULongLong()));
                DWORD pid = 0;
                GetWindowThreadProcessId(handle, &pid);
                if (pid == GetProcessId(m_setup))
                    m_progress = handle;
            }
        }
        // The NSIS control reports work completed by its installation section.
        // Reserve the endpoint for the success marker, after registration.
        DWORD_PTR current = 0, maximum = 0;
        if (m_progress &&
            SendMessageTimeoutW(m_progress, PBM_GETPOS, 0, 0, SMTO_ABORTIFHUNG, 20, &current) &&
            SendMessageTimeoutW(m_progress, PBM_GETRANGE, FALSE, 0, SMTO_ABORTIFHUNG, 20, &maximum) &&
            maximum > 0)
            advance(std::min(.97, double(current)/double(maximum)));
    }

    QDir m_directory;
    HANDLE m_setup;
    Button m_install;
    QSvgRenderer m_logo{QStringLiteral(":/setup/finily-logo-b1.svg")};
    QTimer m_poll;
    QVariantAnimation m_transition;
    QVariantAnimation m_motion;
    HWND m_progress = nullptr;
    bool m_copying = false;
    bool m_done = false;
};

} // namespace

int main(int argc, char* argv[]) {
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    const DWORD pid = app.arguments().value(1).toUInt();
    const HANDLE setup = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!setup)
        return 1;
    QFontDatabase::addApplicationFont(QStringLiteral(":/setup/InterVariable.ttf"));
    const QDir directory(app.applicationDirPath());
    InstallerWindow window(directory, setup);
    int result = 1;
    if (window.ready() && !QFileInfo::exists(directory.filePath(QStringLiteral("stop")))) {
        window.show();
        result = app.exec();
    }
    CloseHandle(setup);
    return result;
}
