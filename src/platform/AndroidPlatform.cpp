#include "platform/AndroidPlatform.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QJniObject>
#include <QPointingDevice>
#include <QWindow>
#include <QtMath>
#include <qpa/qwindowsysteminterface.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace finily::android {
namespace {

// Los mismos valores que FinilyActivity.
enum PenPhase { PenHover, PenDown, PenMove, PenUp, PenCancel, PenAway };
constexpr int kLowerButton = 1;
constexpr int kUpperButton = 2;

std::atomic<bool> g_ready{false};
std::atomic<int> g_imeBottomPx{0};
QWindow* g_window = nullptr;
QPointingDevice* g_pen = nullptr;
QPointingDevice* g_eraser = nullptr;
std::function<void(const Recovery&)> g_recovery;
std::function<void(const QString&)> g_photoReady;
std::function<void(int)> g_imeChanged;
std::function<void(const QString&)> g_fileArrived;

QPointingDevice* makeDevice(const QString& name, qint64 id, QPointingDevice::PointerType type) {
    using Cap = QInputDevice::Capability;
    auto* device = new QPointingDevice(name, id, QInputDevice::DeviceType::Stylus, type,
                                       Cap::Position | Cap::Pressure | Cap::Hover | Cap::XTilt | Cap::YTilt, 1, 3,
                                       QString(), QPointingDeviceUniqueId::fromNumericId(id), qApp);
    QWindowSystemInterface::registerInputDevice(device);
    return device;
}

} // namespace

void installPen(QWindow* window) {
    g_window = window;
    g_pen = makeDevice(QStringLiteral("Finily pen"), 0xF1, QPointingDevice::PointerType::Pen);
    g_eraser = makeDevice(QStringLiteral("Finily eraser"), 0xF2, QPointingDevice::PointerType::Eraser);
    g_ready = true;
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, [] {
        g_ready = false;
        g_imeBottomPx = 0;
        g_imeChanged = {};
        g_fileArrived = {};
    });
}

QString publicDirectory(const char* type) {
    const QJniObject dir = QJniObject::callStaticObjectMethod(
        "android/os/Environment", "getExternalStoragePublicDirectory", "(Ljava/lang/String;)Ljava/io/File;",
        QJniObject::fromString(QString::fromLatin1(type)).object<jstring>());
    return dir.isValid() ? dir.callObjectMethod("getAbsolutePath", "()Ljava/lang/String;").toString() : QString();
}

void moveToBack() {
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([] {
        QJniObject activity = QNativeInterface::QAndroidApplication::context();
        if (activity.isValid())
            activity.callMethod<jboolean>("moveTaskToBack", "(Z)Z", true);
    });
}

bool installPackage(const QString& path) {
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    return activity.isValid()
        && activity.callMethod<jboolean>("installPackage", "(Ljava/lang/String;)Z",
                                         QJniObject::fromString(path).object<jstring>());
}

void recoverLibrary(const QString& library, std::function<void(const Recovery&)> progress) {
    g_recovery = std::move(progress);
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([library] {
        QJniObject activity = QNativeInterface::QAndroidApplication::context();
        if (activity.isValid())
            activity.callMethod<void>("recoverLibrary", "(Ljava/lang/String;)V",
                                      QJniObject::fromString(library).object<jstring>());
    });
}

void takePhoto(std::function<void(const QString& path)> onReady) {
    g_photoReady = std::move(onReady);
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([] {
        QJniObject activity = QNativeInterface::QAndroidApplication::context();
        const bool ok = activity.isValid() && activity.callMethod<jboolean>("takePhoto", "()Z");
        if (!ok && g_ready) {
            QMetaObject::invokeMethod(qApp, [] {
                if (auto cb = std::exchange(g_photoReady, {}))
                    cb(QString());
            }, Qt::QueuedConnection);
        }
    });
}

void setFileArrivedCallback(std::function<void(const QString& uri)> onArrived) {
    g_fileArrived = std::move(onArrived);
}

void setImeInsetCallback(std::function<void(int bottomPx)> onChanged) {
    g_imeChanged = std::move(onChanged);
}

int imeBottomInsetPx() {
    return g_imeBottomPx.load();
}

} // namespace finily::android

using namespace finily::android;

extern "C" JNIEXPORT jboolean JNICALL Java_app_finily_FinilyActivity_penReady(JNIEnv*, jclass) {
    return g_ready;
}

extern "C" JNIEXPORT void JNICALL Java_app_finily_FinilyActivity_recovery(JNIEnv*, jclass, jint phase, jint notebooks,
                                                                          jint failed) {
    if (!g_ready)
        return;
    QMetaObject::invokeMethod(qApp, [r = Recovery{Recovery::Phase(phase), notebooks, failed}] {
        if (g_recovery)
            g_recovery(r);
    }, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL Java_app_finily_FinilyActivity_photoTaken(JNIEnv*, jclass, jstring jpath) {
    if (!g_ready)
        return;
    const QString path = jpath ? QJniObject(jpath).toString() : QString();
    QMetaObject::invokeMethod(qApp, [path] {
        if (auto cb = std::exchange(g_photoReady, {}))
            cb(path);
    }, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL Java_app_finily_FinilyActivity_fileArrived(JNIEnv*, jclass, jstring juri) {
    if (!g_ready || !juri)
        return;
    QMetaObject::invokeMethod(qApp, [uri = QJniObject(juri).toString()] {
        if (g_fileArrived)
            g_fileArrived(uri);
    }, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL Java_app_finily_FinilyActivity_imeInsetChanged(JNIEnv*, jclass, jint bottomPx) {
    const int px = std::max(0, int(bottomPx));
    g_imeBottomPx.store(px);
    if (!g_ready)
        return;
    QMetaObject::invokeMethod(qApp, [px] {
        if (g_imeChanged)
            g_imeChanged(px);
    }, Qt::QueuedConnection);
}

// Corre en el hilo de Android: la cola de eventos de Qt admite otros hilos y conserva el orden.
extern "C" JNIEXPORT void JNICALL Java_app_finily_FinilyActivity_penEvent(
    JNIEnv*, jclass, jint phase, jboolean eraser, jint buttonState, jlong time,
    jfloat x, jfloat y, jfloat pressure, jfloat tilt, jfloat orientation) {
    if (!g_ready)
        return;
    const QPointingDevice* device = eraser ? g_eraser : g_pen;
    if (phase == PenAway) {
        QWindowSystemInterface::handleTabletEnterLeaveProximityEvent(g_window, ulong(time), device, false);
        return;
    }
    const bool contact = phase == PenDown || phase == PenMove;
    Qt::MouseButtons buttons = contact ? Qt::LeftButton : Qt::NoButton;
    if (phase != PenUp && phase != PenCancel) {
        if (buttonState & kLowerButton)
            buttons |= Qt::MiddleButton;
        if (buttonState & kUpperButton)
            buttons |= Qt::RightButton;
    }
    // Android: ángulo desde la vertical y hacia dónde apunta. Qt: inclinación en cada eje, en grados.
    const double lean = std::tan(std::clamp<double>(tilt, 0.0, 1.5));
    const double xTilt = qRadiansToDegrees(std::atan(std::sin(orientation) * lean));
    const double yTilt = qRadiansToDegrees(std::atan(-std::cos(orientation) * lean));
    const QPointF pos(x, y);
    // Con la ventana explícita: sin ella Qt descarta el lápiz cuando pasa por encima sin tocar.
    QWindowSystemInterface::handleTabletEvent(g_window, ulong(time), device, pos, pos, buttons,
                                              contact ? std::clamp<double>(pressure, 0.0, 1.0) : 0.0,
                                              xTilt, yTilt, 0.0, 0.0, 0);
}
