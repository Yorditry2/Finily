#include "OnnxRuntimeLoader.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QStandardPaths>

#include <utility>

namespace finily {
namespace {

constexpr uint32_t kMinOrtApiVersion = 14;

void appendLibraryCandidatesFromDir(const QString& dirPath, QStringList& out) {
    if (dirPath.isEmpty())
        return;
    const QDir dir(dirPath);
    if (!dir.exists())
        return;

#ifdef Q_OS_WIN
    const QStringList exactNames = {QStringLiteral("onnxruntime.dll"),
                                    QStringLiteral("libonnxruntime.dll")};
    const QStringList globFilters = {QStringLiteral("onnxruntime*.dll"),
                                     QStringLiteral("libonnxruntime*.dll")};
#elif defined(Q_OS_MACOS)
    const QStringList exactNames = {QStringLiteral("libonnxruntime.dylib")};
    const QStringList globFilters = {QStringLiteral("libonnxruntime*.dylib")};
#else
    const QStringList exactNames = {QStringLiteral("libonnxruntime.so"),
                                    QStringLiteral("libonnxruntime.so.1")};
    const QStringList globFilters = {QStringLiteral("libonnxruntime.so*")};
#endif

    for (const QString& name : exactNames) {
        const QString full = dir.filePath(name);
        if (QFileInfo::exists(full) && !out.contains(full))
            out.append(full);
    }
    const QStringList matches = dir.entryList(globFilters,
                                              QDir::Files | QDir::NoDotAndDotDot,
                                              QDir::Name | QDir::Reversed);
    for (const QString& m : matches) {
        const QString full = dir.filePath(m);
        if (!out.contains(full))
            out.append(full);
    }
}

uint32_t parseMinorApiHint(const char* versionStr) {
    if (!versionStr)
        return 0;
    const QString s = QString::fromLatin1(versionStr);
    const QStringList parts = s.split(u'.');
    if (parts.size() >= 2) {
        bool ok = false;
        const uint32_t minor = parts[1].toUInt(&ok);
        if (ok)
            return minor;
    }
    return 0;
}

uint32_t parseMinorApiHintFromFileName(const QString& filePath) {
    static const QRegularExpression re(QStringLiteral(R"(libonnxruntime\.so\.1\.(\d+))"));
    const QRegularExpressionMatch match = re.match(filePath);
    if (!match.hasMatch())
        return 0;
    bool ok = false;
    const uint32_t minor = match.captured(1).toUInt(&ok);
    return ok ? minor : 0;
}

} // namespace

bool ortCheck(const OrtApi* api, OrtStatus* status, QString* errorOut) {
    if (!status)
        return true;
    if (errorOut && api && api->GetErrorMessage) {
        const char* msg = api->GetErrorMessage(status);
        *errorOut = msg ? QString::fromUtf8(msg)
                        : QStringLiteral("Error desconocido de ONNX Runtime.");
    }
    if (api && api->ReleaseStatus)
        api->ReleaseStatus(status);
    return false;
}

QStringList buildOrtLibraryCandidates() {
    QStringList candidates;

#ifdef Q_OS_ANDROID
    // En Android 10+ (W^X / targetSdk 35), libonnxruntime.so va empaquetada en nativeLibraryDir.
    candidates << QStringLiteral("libonnxruntime.so")
               << QStringLiteral("onnxruntime");
#endif

    // 1) Variable de entorno explícita FINILY_ONNXRUNTIME_LIB
    const QString envPath = qEnvironmentVariable("FINILY_ONNXRUNTIME_LIB").trimmed();
    if (!envPath.isEmpty()) {
        const QFileInfo fi(envPath);
        if (fi.isDir())
            appendLibraryCandidatesFromDir(envPath, candidates);
        else
            candidates.append(envPath);
    }

    // 2) Junto al ejecutable (y ../lib en bundles portables Linux)
    if (QCoreApplication::instance()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        appendLibraryCandidatesFromDir(appDir, candidates);
#ifndef Q_OS_WIN
        appendLibraryCandidatesFromDir(QDir(appDir).filePath(QStringLiteral("../lib")), candidates);
#endif
    }

    // 3) Ubicaciones de datos de usuario (GenericDataLocation/Finily/runtime y AppDataLocation)
    const QString genericData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!genericData.isEmpty())
        appendLibraryCandidatesFromDir(genericData + QStringLiteral("/Finily/runtime"), candidates);

    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!appData.isEmpty()) {
        appendLibraryCandidatesFromDir(appData + QStringLiteral("/runtime"), candidates);
        appendLibraryCandidatesFromDir(appData, candidates);
    }

#ifndef Q_OS_WIN
    const QString homeRuntime = QDir::homePath() + QStringLiteral("/.local/share/Finily/runtime");
    appendLibraryCandidatesFromDir(homeRuntime, candidates);
#endif

    // 4) Rutas estándar del sistema
#ifdef Q_OS_WIN
    candidates << QStringLiteral("onnxruntime");
#elif defined(Q_OS_MACOS)
    candidates << QStringLiteral("onnxruntime")
               << QStringLiteral("/opt/homebrew/lib/libonnxruntime.dylib")
               << QStringLiteral("/usr/local/lib/libonnxruntime.dylib");
#else
    appendLibraryCandidatesFromDir(QStringLiteral("/usr/lib/finily"), candidates);
    candidates << QStringLiteral("onnxruntime")
               << QStringLiteral("libonnxruntime.so.1")
               << QStringLiteral("/usr/lib/libonnxruntime.so")
               << QStringLiteral("/usr/lib/libonnxruntime.so.1")
               << QStringLiteral("/usr/lib64/libonnxruntime.so")
               << QStringLiteral("/usr/lib/x86_64-linux-gnu/libonnxruntime.so")
               << QStringLiteral("/usr/lib/aarch64-linux-gnu/libonnxruntime.so")
               << QStringLiteral("/usr/local/lib/libonnxruntime.so")
               << QStringLiteral("/usr/local/lib/libonnxruntime.so.1");

    // 5) Fallback Linux: python*/site-packages/onnxruntime/capi/libonnxruntime.so*
    const QDir localLib(QDir::homePath() + QStringLiteral("/.local/lib"));
    if (localLib.exists()) {
        const QStringList pyDirs = localLib.entryList({QStringLiteral("python*")},
                                                      QDir::Dirs | QDir::NoDotAndDotDot,
                                                      QDir::Name | QDir::Reversed);
        for (const QString& pyDir : pyDirs) {
            appendLibraryCandidatesFromDir(
                localLib.filePath(pyDir + QStringLiteral("/site-packages/onnxruntime/capi")),
                candidates);
        }
    }
    const QDir usrLib(QStringLiteral("/usr/lib"));
    if (usrLib.exists()) {
        const QStringList pyDirs = usrLib.entryList({QStringLiteral("python*")},
                                                    QDir::Dirs | QDir::NoDotAndDotDot,
                                                    QDir::Name | QDir::Reversed);
        for (const QString& pyDir : pyDirs) {
            appendLibraryCandidatesFromDir(
                usrLib.filePath(pyDir + QStringLiteral("/site-packages/onnxruntime/capi")),
                candidates);
        }
    }
#endif

    candidates.removeDuplicates();
    return candidates;
}

struct OnnxRuntimeLoader::Impl {
    // El orden de declaración es crítico: `ortLib` DEBE ser el primer miembro para
    // destruirse al final, después de `cpuMemoryInfo` y `env`.
    QLibrary ortLib;
    mutable QMutex mutex;
    const OrtApi* api = nullptr;
    QString runtimeError;
    QString loadedPath;

    OrtHandle<OrtEnv> env;
    OrtHandle<OrtMemoryInfo> cpuMemoryInfo;

    ~Impl() {
        cpuMemoryInfo.reset();
        env.reset();
        api = nullptr;
        if (ortLib.isLoaded())
            ortLib.unload();
    }

    bool ensureLoadedLocked(QString* errorOut) {
        if (api)
            return true;

        const QStringList candidates = buildOrtLibraryCandidates();
        QString lastErr;

        for (const QString& candidate : candidates) {
            QLibrary lib(candidate);
            if (!lib.load()) {
                lastErr = lib.errorString();
                continue;
            }

            using OrtGetApiBaseFn = const OrtApiBase*(ORT_API_CALL*)();
            auto getApiBase = reinterpret_cast<OrtGetApiBaseFn>(lib.resolve("OrtGetApiBase"));
            if (!getApiBase) {
                lastErr = QStringLiteral("La librería %1 no exporta OrtGetApiBase.").arg(candidate);
                lib.unload();
                continue;
            }

            const OrtApiBase* apiBase = getApiBase();
            if (!apiBase || !apiBase->GetApi) {
                lastErr = QStringLiteral("OrtGetApiBase inválido en %1.").arg(candidate);
                lib.unload();
                continue;
            }

            const char* verStr = apiBase->GetVersionString ? apiBase->GetVersionString() : nullptr;
            uint32_t minorHint = parseMinorApiHint(verStr);
            if (minorHint == 0)
                minorHint = parseMinorApiHintFromFileName(lib.fileName());
            if (minorHint == 0)
                minorHint = parseMinorApiHintFromFileName(candidate);

            const OrtApi* resolvedApi = nullptr;
            if (minorHint >= kMinOrtApiVersion && minorHint <= ORT_API_VERSION)
                resolvedApi = apiBase->GetApi(minorHint);

            if (!resolvedApi) {
                for (uint32_t ver = ORT_API_VERSION; ver >= kMinOrtApiVersion; --ver) {
                    resolvedApi = apiBase->GetApi(ver);
                    if (resolvedApi)
                        break;
                }
            }

            if (!resolvedApi) {
                lastErr = QStringLiteral("ONNX Runtime en %1 (versión %2) no soporta API >= %3.")
                              .arg(candidate,
                                   verStr ? QString::fromLatin1(verStr) : QStringLiteral("?"),
                                   QString::number(kMinOrtApiVersion));
                lib.unload();
                continue;
            }

            OrtEnv* rawEnv = nullptr;
            QString statusErr;
            if (!ortCheck(resolvedApi,
                          resolvedApi->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "finily_ocr", &rawEnv),
                          &statusErr)
                || !rawEnv) {
                lastErr = statusErr;
                lib.unload();
                continue;
            }
            OrtHandle<OrtEnv> newEnv(resolvedApi->ReleaseEnv, rawEnv);

            OrtMemoryInfo* rawMemInfo = nullptr;
            if (!ortCheck(resolvedApi,
                          resolvedApi->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &rawMemInfo),
                          &statusErr)
                || !rawMemInfo) {
                lastErr = statusErr;
                newEnv.reset();
                lib.unload();
                continue;
            }
            OrtHandle<OrtMemoryInfo> newMemInfo(resolvedApi->ReleaseMemoryInfo, rawMemInfo);

            // Cargar `ortLib` antes de que `lib` salga de alcance mantiene el refcount activo.
            ortLib.setFileName(lib.fileName());
            if (!ortLib.load()) {
                lastErr = ortLib.errorString();
                newMemInfo.reset();
                newEnv.reset();
                continue;
            }

            api = resolvedApi;
            env = std::move(newEnv);
            cpuMemoryInfo = std::move(newMemInfo);
            loadedPath = ortLib.fileName();
            runtimeError.clear();
            return true;
        }

#ifdef Q_OS_WIN
        const QString defaultMissingMsg = QStringLiteral("No se encontró onnxruntime.dll en el sistema.");
#elif defined(Q_OS_MACOS)
        const QString defaultMissingMsg = QStringLiteral("No se encontró libonnxruntime.dylib en el sistema.");
#else
        const QString defaultMissingMsg = QStringLiteral("No se encontró libonnxruntime.so en el sistema.");
#endif
        runtimeError = lastErr.isEmpty()
                           ? defaultMissingMsg
                           : QStringLiteral("No se pudo cargar ONNX Runtime: %1").arg(lastErr);
        if (errorOut)
            *errorOut = runtimeError;
        return false;
    }
};

OnnxRuntimeLoader& OnnxRuntimeLoader::instance() {
    static OnnxRuntimeLoader loader;
    return loader;
}

OnnxRuntimeLoader::OnnxRuntimeLoader()
    : m_impl(std::make_unique<Impl>()) {}

OnnxRuntimeLoader::~OnnxRuntimeLoader() = default;

bool OnnxRuntimeLoader::ensureLoaded(QString* errorOut) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->ensureLoadedLocked(errorOut);
}

bool OnnxRuntimeLoader::isAvailable(QString* errorOut) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->ensureLoadedLocked(errorOut);
}

const OrtApi* OnnxRuntimeLoader::api() const {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->api;
}

OrtEnv* OnnxRuntimeLoader::env() const {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->env.get();
}

OrtMemoryInfo* OnnxRuntimeLoader::cpuMemoryInfo() const {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->cpuMemoryInfo.get();
}

} // namespace finily
