#include "engine/OcrModelDownloader.h"

#include "engine/MathOcrEngine.h"
#include "engine/TextOcrEngine.h"
#include "engine/UpdateManager.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace finily {
namespace {

constexpr int kTransferTimeoutMs = 60000;

QNetworkRequest makeModelRequest(const QUrl& url) {
    QNetworkRequest req(url);
    const QString ver = QCoreApplication::applicationVersion().isEmpty()
        ? QStringLiteral("0.4.1")
        : QCoreApplication::applicationVersion();
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Finily/%1").arg(ver));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kTransferTimeoutMs);
    return req;
}

bool fileMatchesSpec(const QString& filePath, const OcrModelFileSpec& spec) {
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile() || fi.size() != spec.sizeBytes)
        return false;
    return computeFileSha256(filePath) == spec.sha256;
}

} // namespace

OcrModelDownloader& OcrModelDownloader::instance() {
    static OcrModelDownloader downloader;
    return downloader;
}

OcrModelDownloader::OcrModelDownloader(QObject* parent)
    : QObject(parent),
      m_nam(new QNetworkAccessManager(this)) {}

OcrModelDownloader::~OcrModelDownloader() {
    cancelAll();
}

QString OcrModelDownloader::baseReleaseUrl() {
    return QStringLiteral("https://github.com/Yorditry2/Finily/releases/download/ocr-models-v1");
}

bool OcrModelDownloader::isTrustedModelUrl(const QUrl& url) {
    if (isTrustedUpdateUrl(url))
        return true;
    if (!url.isValid() || url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0)
        return false;
    if (!url.userInfo().isEmpty())
        return false;
    if (url.port() != -1 && url.port() != 443)
        return false;
    const QString host = url.host().toLower();
    if (host.isEmpty())
        return false;
    if (host == QLatin1String("huggingface.co")) {
        const QString rawPath = url.path();
        const QString normalizedPath = url.adjusted(QUrl::NormalizePathSegments).path();
        const auto allowedPrefix = [](const QString& p) {
            for (const char* repo : {"monkt/paddleocr-onnx/", "Ji-Ha/TexTeller3-ONNX-dynamic/",
                                     "PaddlePaddle/PP-OCRv6_small_rec_onnx/"}) {
                const QLatin1String name(repo);
                if (p.startsWith(QLatin1Char('/') + name, Qt::CaseInsensitive)
                    || p.startsWith(QLatin1String("/api/resolve-cache/models/") + name, Qt::CaseInsensitive)) {
                    return true;
                }
            }
            return false;
        };
        return allowedPrefix(rawPath) && allowedPrefix(normalizedPath);
    }
    return host == QLatin1String("cdn-lfs.huggingface.co")
           || host == QLatin1String("cdn-lfs-us-1.huggingface.co")
           || host == QLatin1String("cdn-lfs.hf.co")
           || host == QLatin1String("cas-bridge.xethub.hf.co")
           || host == QLatin1String("transfer.xethub.hf.co")
           || host.endsWith(QLatin1String(".xethub.hf.co"))
           || host.endsWith(QLatin1String(".hf.co"));
}

QString OcrModelDownloader::targetDirForPack(OcrModelPack pack) {
    if (pack == OcrModelPack::Math)
        return MathOcrEngine::defaultModelDir();
    if (pack == OcrModelPack::TextLatin)
        return TextOcrEngine::defaultModelDir();

    const QString envOverride = qEnvironmentVariable("FINILY_HANDWRITING_MODEL_DIR").trimmed();
    if (!envOverride.isEmpty())
        return envOverride;

    QString genericData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (genericData.isEmpty())
        genericData = QDir::homePath() + QStringLiteral("/.local/share");
    return genericData + QStringLiteral("/Finily/models/trocr-spanish-handwritten");
}

QVector<OcrModelFileSpec> OcrModelDownloader::filesForPack(OcrModelPack pack) {
    if (pack == OcrModelPack::Math) {
#ifndef Q_OS_ANDROID
        // Versión fijada: si el archivo publicado cambiara, la huella no coincidiría.
        const QString base = QStringLiteral(
            "https://huggingface.co/Ji-Ha/TexTeller3-ONNX-dynamic/resolve/1004f7549431b3974bcdf399cdd22e3e6d93ea78/");
        return {
            {QStringLiteral("texteller-3-int8__config.json"), QStringLiteral("config.json"), 1504,
             QStringLiteral("e21568999b342471b80a410ff45ba6cc8cad0e9cc2266255e8e495ddbefdb6d5"),
             base + QStringLiteral("config.json")},
            {QStringLiteral("texteller-3-int8__generation_config.json"), QStringLiteral("generation_config.json"), 162,
             QStringLiteral("dd9324b35802c9539dd96936d11284f632c55b2375bf8b560e2d25672e202afe"),
             base + QStringLiteral("generation_config.json")},
            {QStringLiteral("texteller-3-int8__preprocessor_config.json"), QStringLiteral("preprocessor_config.json"), 307,
             QStringLiteral("a5ccd1a27b691d7158e93b46c93f0e14085037cd65008cc6ce08f6c47b69b835"),
             base + QStringLiteral("preprocessor_config.json")},
            {QStringLiteral("texteller-3-int8__tokenizer.json"), QStringLiteral("tokenizer.json"), 1370259,
             QStringLiteral("ec4ca954798a092faf6fefcfa47fb5f85d76cdf6ab170b624ae1a683d53dae14"),
             base + QStringLiteral("tokenizer.json")},
            {QStringLiteral("texteller-3-int8__encoder_model.onnx"), QStringLiteral("encoder_model.onnx"), 88254758,
             QStringLiteral("f6757c000c4cda7f6286a999193446b6618735e97cf2b46b8e0d62e51cfc71a8"),
             base + QStringLiteral("onnx/encoder_model_int8.onnx")},
            {QStringLiteral("texteller-3-int8__decoder_model.onnx"), QStringLiteral("decoder_model.onnx"), 229322140,
             QStringLiteral("2590040b23aa50e76af8ad6c211edd34c1ed47439e31fd7b4ff935051b2efcac"),
             base + QStringLiteral("onnx/decoder_model_merged_int8.onnx")},
        };
#else
        return {
            {QStringLiteral("pix2text-mfr-1.5__config.json"),
             QStringLiteral("config.json"),
             1573,
             QStringLiteral("fe4076f08f6ca75940f6af9268d51928b834979a69bc2145dacee62633a5d53d"),
             {}},
            {QStringLiteral("pix2text-mfr-1.5__generation_config.json"),
             QStringLiteral("generation_config.json"),
             211,
             QStringLiteral("7363c031c6142d35a276815b0e285cc289dfb9f51d0b7c63de8f3ed65cc8d8ad"),
             {}},
            {QStringLiteral("pix2text-mfr-1.5__preprocessor_config.json"),
             QStringLiteral("preprocessor_config.json"),
             450,
             QStringLiteral("36a945a7cc645688b9ef64dabae16979cf5f7c1c448569cc306694edc0598b9b"),
             {}},
            {QStringLiteral("pix2text-mfr-1.5__tokenizer.json"),
             QStringLiteral("tokenizer.json"),
             113168,
             QStringLiteral("4ffbeb2143e6a38324bb6111b7a8109530d38a076a8439aa5777535f0a32758a"),
             {}},
            {QStringLiteral("pix2text-mfr-1.5__decoder_model.onnx"),
             QStringLiteral("decoder_model.onnx"),
             32026253,
             QStringLiteral("917deb98e91a0453c5f234f58a0f32f9fb037de8527c7eb4ed394daf9e692f2a"),
             {}},
            {QStringLiteral("pix2text-mfr-1.5__encoder_model.onnx"),
             QStringLiteral("encoder_model.onnx"),
             87510770,
             QStringLiteral("080a3f660f08bc9ebcacdd96e34be6b6400f8c7e62d7cd0dd8251badc37f610b"),
             {}},
        };
#endif
    }

    if (pack == OcrModelPack::TextLatin) {
#ifndef Q_OS_ANDROID
        // Versión fijada, igual que en las fórmulas. El .yml trae el diccionario de letras.
        const QString base = QStringLiteral(
            "https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/resolve/b8f84f0b80c529de40b4fbb3544b84fa7233a513/");
        return {
            {QStringLiteral("ppocrv6-small__rec.onnx"), QStringLiteral("rec.onnx"), 21159378,
             QStringLiteral("5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634"),
             base + QStringLiteral("inference.onnx")},
            {QStringLiteral("ppocrv6-small__dict.yml"), QStringLiteral("dict.txt"), 150579,
             QStringLiteral("ab078671bb49f06228eadccd34f1bb501e157f7a047095ffb943ba81512c77d1"),
             base + QStringLiteral("inference.yml")},
        };
#else
        return {
            {QStringLiteral("latin-ppocrv5__rec.onnx"),
             QStringLiteral("rec.onnx"),
             7862832,
             QStringLiteral("614ffc2d6d3902d360fad7f1b0dd455ee45e877069d14c4e51a99dc4ef144409"),
             QStringLiteral("https://huggingface.co/monkt/paddleocr-onnx/resolve/main/languages/latin/rec.onnx")},
            {QStringLiteral("latin-ppocrv5__dict.txt"),
             QStringLiteral("dict.txt"),
             1634,
             QStringLiteral("3c0a8a79b612653c25f765271714f71281e4e955962c153e272b7b8c1d2b13ff"),
             QStringLiteral("https://huggingface.co/monkt/paddleocr-onnx/resolve/main/languages/latin/dict.txt")},
        };
#endif
    }

    return {
        {QStringLiteral("trocr-spanish-handwritten__config.json"),
         QStringLiteral("config.json"),
         2425,
         QStringLiteral("b13a536e2f7e8cb5a9c3157e97cbfa26107196e5bdfc47feebda869d4c8e3fd5"),
         {}},
        {QStringLiteral("trocr-spanish-handwritten__generation_config.json"),
         QStringLiteral("generation_config.json"),
         185,
         QStringLiteral("7f43fb1fac5d0fd6cd1fd07705bb79a9bf22dcd407ea6eb1f435d149f3a33639"),
         {}},
        {QStringLiteral("trocr-spanish-handwritten__preprocessor_config.json"),
         QStringLiteral("preprocessor_config.json"),
         431,
         QStringLiteral("f08dec04ab7e3e4e9df1621e2afa02501122891441ba41e406bda472558f9962"),
         {}},
        {QStringLiteral("trocr-spanish-handwritten__processor_config.json"),
         QStringLiteral("processor_config.json"),
         431,
         QStringLiteral("f08dec04ab7e3e4e9df1621e2afa02501122891441ba41e406bda472558f9962"),
         {}},
        {QStringLiteral("trocr-spanish-handwritten__tokenizer_config.json"),
         QStringLiteral("tokenizer_config.json"),
         427,
         QStringLiteral("badcc9c1b7e1cb706aa3c3a48304846e2152d9542e709d0dab7f3ba8d9d20505"),
         {}},
        {QStringLiteral("trocr-spanish-handwritten__tokenizer.json"),
         QStringLiteral("tokenizer.json"),
         3558642,
         QStringLiteral("2bb1a22cfbe25b8e5a232b7fc4d7fc5073923b45724a5f813b00811bb6620f66"),
         {}},
        {QStringLiteral("trocr-spanish-handwritten__encoder_model.onnx"),
         QStringLiteral("encoder_model.onnx"),
         172441033,
         QStringLiteral("c4a610c91480b2d312ee3e18f5f634fb22d79276cfc5f4e4848fc5338714c2c4"),
         {}},
        {QStringLiteral("trocr-spanish-handwritten__decoder_model.onnx"),
         QStringLiteral("decoder_model.onnx"),
         300361519,
         QStringLiteral("7dda70fd3de5318263390969474b637473416cdcb6092d33bdefa3f23a1e403a"),
         {}},
    };
}

bool OcrModelDownloader::isDownloading() const {
    return m_active;
}

bool OcrModelDownloader::isDownloading(OcrModelPack pack) const {
    if (m_active && m_activePack == pack)
        return true;
    return m_queue.contains(pack);
}

bool OcrModelDownloader::ensureModelDownloaded(OcrModelPack pack) {
    if (isDownloading(pack))
        return true;
    m_queue.append(pack);
    if (!m_active)
        startNextPack();
    return true;
}

void OcrModelDownloader::cancelAll() {
    m_queue.clear();
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    cleanupActiveFile(true);
    m_active = false;
    m_activeFiles.clear();
    m_fileIndex = 0;
}

void OcrModelDownloader::cleanupActiveFile(bool removePart) {
    if (m_partFile) {
        if (m_partFile->isOpen())
            m_partFile->close();
        delete m_partFile;
        m_partFile = nullptr;
    }
    delete m_hasher;
    m_hasher = nullptr;
    if (removePart && !m_partPath.isEmpty())
        QFile::remove(m_partPath);
    m_partPath.clear();
    m_finalPath.clear();
    m_fileReceivedBytes = 0;
    m_writeFailed = false;
    m_writeError.clear();
}

void OcrModelDownloader::startNextPack() {
    if (m_queue.isEmpty()) {
        m_active = false;
        return;
    }

    m_active = true;
    m_activePack = m_queue.takeFirst();
    m_activeDir = targetDirForPack(m_activePack);
    m_activeFiles = filesForPack(m_activePack);
    m_fileIndex = 0;
    m_packTotalBytes = 0;
    m_packCompletedBytes = 0;
    m_lastEmittedPercent = -1;
    m_progressThrottle.invalidate();

    for (const OcrModelFileSpec& f : m_activeFiles)
        m_packTotalBytes += f.sizeBytes;

    QDir dir(m_activeDir);
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        failActivePack(QStringLiteral("No se pudo crear la carpeta de modelos: %1").arg(m_activeDir));
        return;
    }

    emit downloadStarted(m_activePack);
    startNextFile();
}

void OcrModelDownloader::startNextFile() {
    while (m_fileIndex < m_activeFiles.size()) {
        const OcrModelFileSpec& spec = m_activeFiles[m_fileIndex];
        const QString finalPath = QDir(m_activeDir).filePath(spec.localFileName);
        if (fileMatchesSpec(finalPath, spec)) {
            m_packCompletedBytes += spec.sizeBytes;
            ++m_fileIndex;
            continue;
        }
        break;
    }

    if (m_fileIndex >= m_activeFiles.size()) {
        finishActivePackSuccess();
        return;
    }

    const OcrModelFileSpec& spec = m_activeFiles[m_fileIndex];
    const QUrl url = spec.directUrl.isEmpty()
        ? QUrl(baseReleaseUrl() + QLatin1Char('/') + spec.assetName)
        : QUrl(spec.directUrl);
    if (!isTrustedModelUrl(url)) {
        failActivePack(QStringLiteral("URL de modelo no confiable."));
        return;
    }

    m_finalPath = QDir(m_activeDir).filePath(spec.localFileName);
    m_partPath = m_finalPath + QStringLiteral(".part");
    QFile::remove(m_partPath);

    m_partFile = new QFile(m_partPath);
    if (!m_partFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString err = m_partFile->errorString();
        cleanupActiveFile(true);
        failActivePack(QStringLiteral("No se pudo escribir %1: %2").arg(spec.localFileName, err));
        return;
    }
    m_hasher = new QCryptographicHash(QCryptographicHash::Sha256);
    m_fileReceivedBytes = 0;
    m_writeFailed = false;
    m_writeError.clear();
    const qint64 maxBytes = spec.sizeBytes;

    QNetworkReply* reply = m_nam->get(makeModelRequest(url));
    m_reply = reply;

    connect(reply, &QNetworkReply::redirected, this, [this, reply](const QUrl& targetUrl) {
        if (m_reply != reply)
            return;
        const QUrl resolved = reply->url().resolved(targetUrl);
        if (!isTrustedModelUrl(resolved)) {
            m_writeFailed = true;
            m_writeError = QStringLiteral("Redirección bloqueada por seguridad.");
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::readyRead, this, [this, reply, maxBytes]() {
        if (m_reply != reply || m_writeFailed || !m_partFile || !m_hasher)
            return;
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        if (maxBytes > 0 && m_fileReceivedBytes + chunk.size() > maxBytes) {
            m_writeFailed = true;
            m_writeError = QStringLiteral("El archivo descargado excede el tamaño esperado.");
            reply->abort();
            return;
        }
        if (m_partFile->write(chunk) != chunk.size()) {
            m_writeFailed = true;
            m_writeError = m_partFile->errorString();
            reply->abort();
            return;
        }
        m_hasher->addData(chunk);
        m_fileReceivedBytes += chunk.size();
    });

    connect(reply, &QNetworkReply::downloadProgress, this,
            [this, reply](qint64 received, qint64 /*total*/) {
                if (m_reply != reply || m_packTotalBytes <= 0)
                    return;
                const qint64 overallReceived = std::min(m_packTotalBytes, m_packCompletedBytes + received);
                const int pct = static_cast<int>((overallReceived * 100) / m_packTotalBytes);
                if (pct != m_lastEmittedPercent
                    && (!m_progressThrottle.isValid() || m_progressThrottle.elapsed() >= 250 || pct == 100)) {
                    m_lastEmittedPercent = pct;
                    m_progressThrottle.restart();
                    emit downloadProgress(m_activePack, pct, overallReceived, m_packTotalBytes);
                }
            });

    connect(reply, &QNetworkReply::finished, this, [this, reply, maxBytes]() {
        if (m_reply != reply) {
            reply->deleteLater();
            return;
        }
        m_reply = nullptr;
        if (m_fileIndex < 0 || m_fileIndex >= m_activeFiles.size()) {
            reply->deleteLater();
            cleanupActiveFile(true);
            return;
        }
        const OcrModelFileSpec spec = m_activeFiles[m_fileIndex];

        if (!m_writeFailed && m_partFile && m_hasher) {
            const QByteArray tail = reply->readAll();
            if (!tail.isEmpty()) {
                if (maxBytes > 0 && m_fileReceivedBytes + tail.size() > maxBytes) {
                    m_writeFailed = true;
                    m_writeError = QStringLiteral("El archivo descargado excede el tamaño esperado.");
                } else if (m_partFile->write(tail) != tail.size()) {
                    m_writeFailed = true;
                    m_writeError = m_partFile->errorString();
                } else {
                    m_hasher->addData(tail);
                    m_fileReceivedBytes += tail.size();
                }
            }
        }
        if (!m_writeFailed && m_partFile && !m_partFile->flush()) {
            m_writeFailed = true;
            m_writeError = m_partFile->errorString();
        }

        const QNetworkReply::NetworkError netErr = reply->error();
        const QString netErrStr = reply->errorString();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();

        if (m_writeFailed) {
            const QString err = m_writeError.isEmpty() ? QStringLiteral("Error al guardar archivo.") : m_writeError;
            cleanupActiveFile(true);
            failActivePack(err);
            return;
        }

        if (netErr != QNetworkReply::NoError || (httpStatus > 0 && httpStatus >= 400)) {
            cleanupActiveFile(true);
            failActivePack(QStringLiteral("Error de red descargando %1 (%2)")
                               .arg(spec.localFileName,
                                    httpStatus >= 400 ? QStringLiteral("HTTP %1").arg(httpStatus) : netErrStr));
            return;
        }

        const QString gotSha = m_hasher ? QString::fromLatin1(m_hasher->result().toHex()).toLower() : QString();
        if (m_partFile)
            m_partFile->close();
        const QString partPath = m_partPath;
        const QString finalPath = m_finalPath;
        cleanupActiveFile(false);

        if (gotSha != spec.sha256) {
            QFile::remove(partPath);
            failActivePack(QStringLiteral("Integridad SHA-256 inválida en %1.").arg(spec.localFileName));
            return;
        }

        if (QFile::exists(finalPath))
            QFile::remove(finalPath);
        if (!QFile::rename(partPath, finalPath)) {
            QFile::remove(partPath);
            failActivePack(QStringLiteral("No se pudo activar %1.").arg(spec.localFileName));
            return;
        }

        m_packCompletedBytes += spec.sizeBytes;
        ++m_fileIndex;
        startNextFile();
    });
}

void OcrModelDownloader::finishActivePackSuccess() {
    const OcrModelPack finishedPack = m_activePack;
    emit downloadProgress(finishedPack, 100, m_packTotalBytes, m_packTotalBytes);
    m_active = false;
    m_activeFiles.clear();
    m_fileIndex = 0;
    emit downloadFinished(finishedPack);
    startNextPack();
}

void OcrModelDownloader::failActivePack(const QString& error) {
    const OcrModelPack failedPack = m_activePack;
    m_active = false;
    m_activeFiles.clear();
    m_fileIndex = 0;
    emit downloadFailed(failedPack, error);
    startNextPack();
}

} // namespace finily
