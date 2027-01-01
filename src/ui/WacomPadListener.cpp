#include "ui/WacomPadListener.h"

#include <QDir>
#include <QFile>
#include <QSocketNotifier>
#include <QTimer>

#include <algorithm>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <cerrno>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/joystick.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace finily {

namespace {
int s_buttonCount = 0;
}

int WacomPadListener::buttonCount() { return s_buttonCount; }

QVector<int> padButtonNumbers(const QVector<int>& codes) {
    constexpr int kDigitizerFirst = 0x140, kDigitizerLast = 0x14f; // BTN_DIGI…: lápiz y dedos
    QVector<int> own;
    for (const int code : codes)
        if (code < kDigitizerFirst || code > kDigitizerLast)
            own.append(code);
    std::sort(own.begin(), own.end());
    QVector<int> numbers;
    for (const int code : codes)
        numbers.append(int(own.indexOf(code)));
    return numbers;
}

WacomPadListener::WacomPadListener(QObject* parent)
    : QObject(parent) {}

WacomPadListener::~WacomPadListener() {
    if (m_reconnectTimer)
        m_reconnectTimer->stop();
    disconnectDevice();
}

void WacomPadListener::start() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (!m_reconnectTimer) {
        m_reconnectTimer = new QTimer(this);
        m_reconnectTimer->setInterval(3000);
        connect(m_reconnectTimer, &QTimer::timeout, this, &WacomPadListener::tryConnect);
    }
    tryConnect();
#endif
}

void WacomPadListener::disconnectDevice() {
    if (m_notifier) {
        m_notifier->setEnabled(false);
        m_notifier->deleteLater();
        m_notifier = nullptr;
    }
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
        s_buttonCount = 0;
    }
#endif
}

void WacomPadListener::tryConnect() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (m_fd >= 0) {
        m_reconnectTimer->stop();
        return;
    }

    // Auto-detecta el dispositivo /dev/input/js* de "Wacom ... Pad" (plug-and-play sin root).
    QDir sysInput("/sys/class/input");
    const QStringList entries = sysInput.entryList({"js*"}, QDir::Dirs | QDir::NoDotAndDotDot);
    QString padDevicePath;
    for (const QString& entry : entries) {
        QFile nameFile(QString("/sys/class/input/%1/device/name").arg(entry));
        if (nameFile.open(QIODevice::ReadOnly)) {
            const QString name = QString::fromUtf8(nameFile.readAll()).trimmed();
            if (name.contains("Wacom", Qt::CaseInsensitive) && name.contains("Pad", Qt::CaseInsensitive)) {
                padDevicePath = QString("/dev/input/%1").arg(entry);
                break;
            }
        }
    }
    if (padDevicePath.isEmpty()) {
        if (!m_reconnectTimer->isActive())
            m_reconnectTimer->start();
        return;
    }

    m_fd = ::open(padDevicePath.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (m_fd < 0) {
        if (!m_reconnectTimer->isActive())
            m_reconnectTimer->start();
        return;
    }

    __u8 total = 0;
    __u16 codes[KEY_MAX - BTN_MISC + 1] = {};
    m_numbers.clear();
    if (::ioctl(m_fd, JSIOCGBUTTONS, &total) >= 0 && ::ioctl(m_fd, JSIOCGBTNMAP, codes) >= 0)
        m_numbers = padButtonNumbers(QVector<int>(codes, codes + total));
    s_buttonCount = int(std::count_if(m_numbers.cbegin(), m_numbers.cend(), [](int n) { return n >= 0; }));

    if (m_notifier) {
        m_notifier->setEnabled(false);
        m_notifier->deleteLater();
        m_notifier = nullptr;
    }
    m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &WacomPadListener::onReadable);
    m_reconnectTimer->stop();
#endif
}

void WacomPadListener::onReadable() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (m_fd < 0)
        return;

    struct js_event ev {};
    while (true) {
        const ssize_t n = ::read(m_fd, &ev, sizeof(ev));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
        }
        if (n <= 0) {
            // Pad desconectado: cerrar y reintentar periódicamente.
            disconnectDevice();
            if (m_reconnectTimer && !m_reconnectTimer->isActive())
                m_reconnectTimer->start();
            return;
        }
        if (n != static_cast<ssize_t>(sizeof(ev)))
            break;
        // Ignorar eventos sintéticos iniciales (JS_EVENT_INIT)
        if ((ev.type & JS_EVENT_INIT) != 0)
            continue;
        const int button = m_numbers.value(ev.number, m_numbers.isEmpty() ? ev.number : -1);
        if (ev.type != JS_EVENT_BUTTON || button < 0)
            continue;
        if (ev.value)
            emit buttonPressed(button);
        else
            emit buttonReleased(button);
    }
#endif
}

} // namespace finily
