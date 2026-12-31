#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <cstdint>

class QCryptographicHash;
class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace finily {

enum class OcrModelPack {
    Math,
    Handwriting,
    TextLatin
};

struct OcrModelFileSpec {
    QString assetName;
    QString localFileName;
    qint64 sizeBytes = 0;
    QString sha256;
    QString directUrl; // Vacío = descarga desde baseReleaseUrl()/assetName
};

// Descarga bajo demanda de modelos ONNX desde el release oficial `ocr-models-v1`
// con verificación SHA-256 por archivo, escritura atómica (.part -> final) y
// streaming directo a disco sin picos de RAM.
class OcrModelDownloader final : public QObject {
    Q_OBJECT

public:
    static OcrModelDownloader& instance();

    static QString baseReleaseUrl();
    static bool isTrustedModelUrl(const QUrl& url);
    static QString targetDirForPack(OcrModelPack pack);
    static QVector<OcrModelFileSpec> filesForPack(OcrModelPack pack);

    bool isDownloading() const;
    bool isDownloading(OcrModelPack pack) const;
    bool ensureModelDownloaded(OcrModelPack pack);
    void cancelAll();

signals:
    void downloadStarted(finily::OcrModelPack pack);
    void downloadProgress(finily::OcrModelPack pack, int percent, qint64 receivedBytes, qint64 totalBytes);
    void downloadFinished(finily::OcrModelPack pack);
    void downloadFailed(finily::OcrModelPack pack, const QString& error);

private:
    explicit OcrModelDownloader(QObject* parent = nullptr);
    ~OcrModelDownloader() override;

    OcrModelDownloader(const OcrModelDownloader&) = delete;
    OcrModelDownloader& operator=(const OcrModelDownloader&) = delete;

    void startNextPack();
    void startNextFile();
    void cleanupActiveFile(bool removePart);
    void finishActivePackSuccess();
    void failActivePack(const QString& error);

    QNetworkAccessManager* m_nam = nullptr;
    QVector<OcrModelPack> m_queue;
    bool m_active = false;
    OcrModelPack m_activePack = OcrModelPack::Math;
    QString m_activeDir;
    QVector<OcrModelFileSpec> m_activeFiles;
    int m_fileIndex = 0;
    qint64 m_packTotalBytes = 0;
    qint64 m_packCompletedBytes = 0;
    int m_lastEmittedPercent = -1;
    QElapsedTimer m_progressThrottle;

    QPointer<QNetworkReply> m_reply;
    QFile* m_partFile = nullptr;
    QCryptographicHash* m_hasher = nullptr;
    QString m_partPath;
    QString m_finalPath;
    qint64 m_fileReceivedBytes = 0;
    bool m_writeFailed = false;
    QString m_writeError;
};

} // namespace finily
