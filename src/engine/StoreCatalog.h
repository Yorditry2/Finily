#pragma once

#include "engine/ElementsLibrary.h"
#include "engine/StoreContent.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVector>

#include <optional>

class QCryptographicHash;
class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace finily {

enum class StorePackKind {
    Template = 0,
    Drawings = 1,
    Covers = 2,
    Palettes = 3,
    Pointers = 4,
};

struct StorePackInfo {
    QString id;
    StorePackKind kind = StorePackKind::Template;
    QString category;
    QString courseId;
    QString name;
    QString subtitle;
    int itemCount = 0;
    QString preview;
    QByteArray thumb; // su muestra para la tarjeta, una imagen pequeña
    QString asset;
    QString url;
    qint64 sizeBytes = 0;
    QString sha256;
};

struct InstalledStorePack {
    QString id;
    StorePackKind kind = StorePackKind::Template;
    QString courseId;
    QString fileName;
    int templateId = 0;
    QString sha256;
};

// Funciones puras de validación (propias de la Tienda; no modifican UpdateManager::isTrustedUpdateUrl).
bool isTrustedStoreUrl(const QUrl& url);
bool isSafeStoreAssetName(const QString& asset);
bool isSafeStorePackId(const QString& id);
std::optional<QVector<StorePackInfo>> parseStoreCatalogJson(const QByteArray& bytes);
QString formatStoreSize(qint64 bytes);

// Catálogo remoto ligero de la Tienda conectado a GitHub Releases (tienda-v2) con verificación HTTPS + SHA-256.
class StoreCatalog final : public QObject {
    Q_OBJECT

public:
    static StoreCatalog& instance();

    static QString defaultCatalogUrl();
    static QString storeDir();
    static QString drawingsDir();

    // Instala en disco un paquete ya verificado por SHA-256 y tamaño (útil también en pruebas sin red).
    static bool installVerifiedPackFile(const StorePackInfo& pack, const QString& filePath, QString* errorOut = nullptr);
    static bool removeInstalledPack(const QString& packId, QString* errorOut = nullptr);
    static QVector<InstalledStorePack> loadInstalledPacks();
    static const QVector<StorePackInfo>& includedPacks(); // vienen con Finily: se recuperan sin internet

    void reloadFromDisk();
    void refreshCatalog(bool force = false);
    bool downloadPack(const QString& packId);
    // Lo que trae un paquete de Elementos. `openPack` lo consigue (avisa con packOpened o packError); aún no lo agrega.
    void openPack(const QString& packId);
    const QVector<elements::Offered>* contents(const QString& packId) const; // nulo: todavía no se sabe
    bool addPieces(const QString& packId, const QVector<int>& pieces);
    void setNetwork(QNetworkAccessManager* network); // para las pruebas; nulo: la de siempre
    bool removePack(const QString& packId);

    const QVector<StorePackInfo>& packs() const { return m_packs; }
    std::optional<StorePackInfo> findPack(const QString& packId) const;
    bool isLoading() const { return m_loading; }
    QString lastError() const { return m_lastError; }
    bool isInstalled(const QString& packId) const;
    bool isDownloading(const QString& packId) const; // pedido por quien lo usa, no solo abierto para verlo
    int downloadProgress(const QString& packId) const;

signals:
    void catalogLoadingChanged();
    void catalogUpdated();
    void catalogError(const QString& message);
    void packDownloadProgress(const QString& packId, int percent);
    void packOpened(const QString& packId);
    void packInstalled(const QString& packId);
    void packRemoved(const QString& packId);
    void packError(const QString& packId, const QString& message); // lo pedido no se pudo descargar
    void packNotOpened(const QString& packId);                     // solo se quería ver

private:
    explicit StoreCatalog(QObject* parent = nullptr);
    ~StoreCatalog() override;

    StoreCatalog(const StoreCatalog&) = delete;
    StoreCatalog& operator=(const StoreCatalog&) = delete;

    struct ActiveDownload {
        StorePackInfo pack;
        QPointer<QNetworkReply> reply;
        QFile* partFile = nullptr;
        QCryptographicHash* hasher = nullptr;
        QString partPath;
        qint64 receivedBytes = 0;
        int lastPercent = -1;
        bool wanted = false; // agregarlo entero en cuanto llegue
        bool failed = false;
        QString failReason;
    };

    bool startDownload(const StorePackInfo& pack, bool wanted);
    void cleanupDownload(const QString& packId, bool removePart);

    QNetworkAccessManager* m_nam = nullptr;
    QPointer<QNetworkReply> m_catalogReply;
    bool m_loading = false;
    qint64 m_lastFetchSecs = 0;
    QString m_lastError;
    QVector<StorePackInfo> m_packs;
    QHash<QString, InstalledStorePack> m_installed;
    QHash<QString, ActiveDownload*> m_downloads;
    mutable QHash<QString, QVector<elements::Offered>> m_contents;
};

} // namespace finily
