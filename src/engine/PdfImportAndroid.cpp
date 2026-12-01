#include "PdfImport.h"

#include "core/Utils.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QImage>
#include <QJniEnvironment>
#include <QJniObject>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

class JniLocalRef {
public:
    JniLocalRef(JNIEnv* env, jobject object) : m_env(env), m_object(object) {}
    ~JniLocalRef() {
        if (m_object)
            m_env->DeleteLocalRef(m_object);
    }
    JniLocalRef(const JniLocalRef&) = delete;
    JniLocalRef& operator=(const JniLocalRef&) = delete;
    jobject get() const { return m_object; }

private:
    JNIEnv* m_env;
    jobject m_object;
};

void clearJniException(JNIEnv* env) {
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
}

} // namespace

QVector<ImageItem> importPdfPages(const QString& path, double startY) {
    QVector<ImageItem> pages;
    if (!isFinite(startY) || path.isEmpty())
        return pages;

    QJniEnvironment jni;
    if (!jni.isValid())
        return pages;
    JNIEnv* env = jni.jniEnv();
    jclass bridgeClass = jni.findClass("app/finily/PdfBridge");
    if (!bridgeClass) {
        clearJniException(env);
        return pages;
    }
    const jmethodID renderMethod = env->GetStaticMethodID(
        bridgeClass, "render",
        "(Landroid/content/Context;Ljava/lang/String;DJ)[Lapp/finily/PdfBridge$Page;");
    if (!renderMethod) {
        clearJniException(env);
        return pages;
    }

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    const QJniObject source = QJniObject::fromString(path);
    constexpr jlong PixelBudget = 96LL * 1024LL * 1024LL;
    auto* rendered = static_cast<jobjectArray>(env->CallStaticObjectMethod(
        bridgeClass, renderMethod, context.object<jobject>(), source.object<jstring>(),
        jdouble(1000.0), PixelBudget));
    if (!rendered || env->ExceptionCheck()) {
        clearJniException(env);
        return pages;
    }
    JniLocalRef renderedRef(env, rendered);

    jclass pageClass = jni.findClass("app/finily/PdfBridge$Page");
    if (!pageClass) {
        clearJniException(env);
        return pages;
    }
    const jfieldID widthField = env->GetFieldID(pageClass, "widthPoints", "D");
    const jfieldID heightField = env->GetFieldID(pageClass, "heightPoints", "D");
    const jfieldID pngField = env->GetFieldID(pageClass, "png", "[B");
    if (!widthField || !heightField || !pngField) {
        clearJniException(env);
        return pages;
    }

    const jsize count = env->GetArrayLength(rendered);
    pages.reserve(count);
    for (jsize index = 0; index < count; ++index) {
        JniLocalRef pageRef(env, env->GetObjectArrayElement(rendered, index));
        if (!pageRef.get())
            continue;
        const double width = env->GetDoubleField(pageRef.get(), widthField);
        const double height = env->GetDoubleField(pageRef.get(), heightField);
        if (!isFinite(width) || !isFinite(height) || width <= 0.0 || height <= 0.0)
            continue;

        JniLocalRef pngRef(env, env->GetObjectField(pageRef.get(), pngField));
        if (!pngRef.get())
            continue;
        auto* pngArray = static_cast<jbyteArray>(pngRef.get());
        const jsize pngSize = env->GetArrayLength(pngArray);
        jbyte* pngBytes = env->GetByteArrayElements(pngArray, nullptr);
        if (!pngBytes)
            continue;
        QImage decoded = QImage::fromData(reinterpret_cast<const uchar*>(pngBytes), int(pngSize), "PNG");
        env->ReleaseByteArrayElements(pngArray, pngBytes, JNI_ABORT);
        if (decoded.isNull())
            continue;
        if (decoded.format() != QImage::Format_ARGB32_Premultiplied)
            decoded.convertTo(QImage::Format_ARGB32_Premultiplied);

        const double worldScale = 1000.0 / width;
        ImageItem page;
        page.id = freshId();
        page.rect = QRectF(-width * worldScale / 2.0, -height * worldScale / 2.0,
                           width * worldScale, height * worldScale);
        page.image = std::move(decoded);
        page.isPdfPage = true;
        page.pdfPageIndex = int(index);
        page.pdfSourcePath = path.startsWith(QLatin1String("content://"))
                                 ? path : QFileInfo(path).absoluteFilePath();
        pages.append(page);
    }
    return pages;
}

} // namespace finily
