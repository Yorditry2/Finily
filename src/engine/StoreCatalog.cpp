#include "engine/StoreCatalog.h"

#include "engine/ElementsLibrary.h"
#include "engine/UserTemplates.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <numeric>

namespace finily {
namespace {

constexpr qint64 kMaxPackBytes = 50LL * 1024LL * 1024LL; // 50 MB
constexpr qint64 kMaxCatalogBytes = 2LL * 1024LL * 1024LL; // 2 MB
constexpr qint64 kRefreshCooldownSecs = 300; // 5 min
constexpr int kCatalogTimeoutMs = 15000;
constexpr int kPackTimeoutMs = 30000; // sin que llegue nada; lento pero avanzando no se corta

constexpr QLatin1String kIncluded("incluido-");
constexpr qsizetype kMaxThumbBytes = 64 * 1024;

// El nombre de cada tipo en el catálogo, en el orden de StorePackKind.
constexpr std::array kKindNames{"template", "drawings", "covers", "palettes", "pointers"};

std::optional<StorePackKind> kindFromName(const QString& name) {
    for (size_t i = 0; i < kKindNames.size(); ++i)
        if (name == QLatin1String(kKindNames[i]))
            return StorePackKind(i);
    return std::nullopt;
}

QString openedPath(const QString& packId) {
    return StoreCatalog::storeDir() + QStringLiteral("/vistos/") + packId + QStringLiteral(".json");
}

bool isLowerHexSha256(const QString& value) {
    if (value.size() != 64)
        return false;
    for (QChar ch : value) {
        const ushort u = ch.unicode();
        if (!((u >= '0' && u <= '9') || (u >= 'a' && u <= 'f')))
            return false;
    }
    return true;
}

QNetworkRequest makeStoreRequest(const QUrl& url, int timeoutMs) {
    QNetworkRequest req(url);
    const QString ver = QCoreApplication::applicationVersion().isEmpty()
        ? QStringLiteral("0.7.0")
        : QCoreApplication::applicationVersion();
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Finily/%1").arg(ver));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(timeoutMs);
    return req;
}

QString installedIndexPath() {
    return StoreCatalog::storeDir() + QStringLiteral("/installed.json");
}

QString catalogCachePath() {
    return StoreCatalog::storeDir() + QStringLiteral("/catalog-v2.json");
}

bool saveInstalledPacks(const QVector<InstalledStorePack>& list) {
    const QString dir = StoreCatalog::storeDir();
    if (!QDir().mkpath(dir))
        return false;
    QJsonArray arr;
    for (const InstalledStorePack& p : list) {
        QJsonObject o;
        o[QStringLiteral("id")] = p.id;
        o[QStringLiteral("kind")] = QString::fromLatin1(kKindNames[size_t(p.kind)]);
        o[QStringLiteral("courseId")] = p.courseId;
        o[QStringLiteral("fileName")] = p.fileName;
        o[QStringLiteral("templateId")] = p.templateId;
        o[QStringLiteral("sha256")] = p.sha256;
        arr.append(o);
    }
    QJsonObject root;
    root[QStringLiteral("version")] = 1;
    root[QStringLiteral("installed")] = arr;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QSaveFile f(installedIndexPath());
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (f.write(bytes) != bytes.size()) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

QString sanitizeTemplateFileName(const QString& name) {
    QString clean;
    clean.reserve(name.size());
    for (QChar ch : name) {
        if (ch == u'/' || ch == u'\\' || ch == u'~' || ch == u':' || ch == u'*'
            || ch == u'?' || ch == u'"' || ch == u'<' || ch == u'>' || ch == u'|' || ch.unicode() < 0x20) {
            continue;
        }
        clean.append(ch);
    }
    clean = clean.trimmed();
    if (clean.isEmpty())
        clean = QStringLiteral("Plantilla");
    return clean.left(60);
}

QString computeSha256(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&f))
        return {};
    return QString::fromLatin1(hash.result().toHex()).toLower();
}

} // namespace

bool isTrustedStoreUrl(const QUrl& url) {
    if (!url.isValid() || url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0)
        return false;
    if (!url.userInfo().isEmpty())
        return false;
    if (url.port() != -1 && url.port() != 443)
        return false;
    const QString host = url.host().toLower();
    if (host.isEmpty())
        return false;
    if (host == QLatin1String("github.com")) {
        const QString rawPath = url.path();
        const QString normalizedPath = url.adjusted(QUrl::NormalizePathSegments).path();
        return rawPath.startsWith(QLatin1String("/Yorditry2/Finily/releases/"), Qt::CaseInsensitive)
               && normalizedPath.startsWith(QLatin1String("/Yorditry2/Finily/releases/"), Qt::CaseInsensitive);
    }
    return host == QLatin1String("objects.githubusercontent.com")
           || host == QLatin1String("release-assets.githubusercontent.com")
           || host == QLatin1String("github-releases.githubusercontent.com");
}

bool isSafeStoreAssetName(const QString& asset) {
    if (asset.isEmpty() || asset != asset.trimmed())
        return false;
    if (asset == QLatin1String(".") || asset == QLatin1String(".."))
        return false;
    for (QChar ch : asset) {
        const ushort u = ch.unicode();
        if (u < 0x20 || ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char(':'))
            return false;
    }
    return QFileInfo(asset).fileName() == asset;
}

bool isSafeStorePackId(const QString& id) {
    if (id.isEmpty() || id.size() > 64 || id.contains(QLatin1String("..")))
        return false;
    const QChar first = id.at(0);
    if (!((first >= u'a' && first <= u'z') || (first >= u'0' && first <= u'9')))
        return false;
    for (QChar ch : id) {
        const bool ok = (ch >= u'a' && ch <= u'z') || (ch >= u'0' && ch <= u'9')
                        || ch == u'-' || ch == u'_';
        if (!ok)
            return false;
    }
    return true;
}

std::optional<QVector<StorePackInfo>> parseStoreCatalogJson(const QByteArray& bytes) {
    if (bytes.isEmpty() || bytes.size() > kMaxCatalogBytes)
        return std::nullopt;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return std::nullopt;

    const QJsonObject root = doc.object();
    if (root.value(QLatin1String("version")).toInt() != 1)
        return std::nullopt;
    const QJsonValue packsVal = root.value(QLatin1String("packs"));
    if (!packsVal.isArray())
        return std::nullopt;

    const QJsonArray arr = packsVal.toArray();
    QVector<StorePackInfo> out;
    out.reserve(arr.size());
    QStringList seenIds;

    for (const QJsonValue& item : arr) {
        if (!item.isObject())
            return std::nullopt;
        const QJsonObject o = item.toObject();
        const QString id = o.value(QLatin1String("id")).toString().trimmed();
        if (!isSafeStorePackId(id) || seenIds.contains(id))
            return std::nullopt;
        const auto kind = kindFromName(o.value(QLatin1String("kind")).toString().trimmed());
        if (!kind)
            continue; // de una versión más nueva: lo demás se sigue viendo

        const QString category = o.value(QLatin1String("category")).toString().trimmed();
        const QString name = o.value(QLatin1String("name")).toString().trimmed();
        const QString asset = o.value(QLatin1String("asset")).toString().trimmed();
        const QString url = o.value(QLatin1String("url")).toString().trimmed();
        const QString sha = o.value(QLatin1String("sha256")).toString().trimmed();
        const qint64 sizeBytes = qint64(o.value(QLatin1String("sizeBytes")).toDouble(-1));

        if (category.isEmpty() || name.isEmpty())
            return std::nullopt;
        if (!isSafeStoreAssetName(asset))
            return std::nullopt;
        if (!isTrustedStoreUrl(QUrl(url)))
            return std::nullopt;
        if (sizeBytes <= 0 || sizeBytes > kMaxPackBytes)
            return std::nullopt;
        if (!isLowerHexSha256(sha))
            return std::nullopt;

        StorePackInfo info;
        info.id = id;
        info.kind = *kind;
        info.category = category;
        info.courseId = o.value(QLatin1String("courseId")).toString().trimmed();
        info.name = name;
        info.subtitle = o.value(QLatin1String("subtitle")).toString().trimmed();
        info.itemCount = std::max(0, o.value(QLatin1String("itemCount")).toInt(0));
        info.preview = o.value(QLatin1String("preview")).toString().trimmed();
        info.thumb = QByteArray::fromBase64(o.value(QLatin1String("thumb")).toString().toLatin1());
        if (info.thumb.size() > kMaxThumbBytes)
            info.thumb.clear();
        info.asset = asset;
        info.url = url;
        info.sizeBytes = sizeBytes;
        info.sha256 = sha;

        seenIds.append(id);
        out.append(std::move(info));
    }
    return out;
}

QString formatStoreSize(qint64 bytes) {
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(std::max<qint64>(0, bytes));
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(std::max<qint64>(1, (bytes + 512) / 1024));
    return QStringLiteral("%1 MB").arg(QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1));
}

QString StoreCatalog::defaultCatalogUrl() {
    return QStringLiteral("https://github.com/Yorditry2/Finily/releases/download/tienda-v2/catalog.json");
}

QString StoreCatalog::storeDir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/store");
}

QString StoreCatalog::drawingsDir() {
    return storeDir() + QStringLiteral("/dibujos");
}

QVector<InstalledStorePack> StoreCatalog::loadInstalledPacks() {
    QVector<InstalledStorePack> out;
    QFile f(installedIndexPath());
    if (!f.exists() || !f.open(QIODevice::ReadOnly))
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return out;
    const QJsonArray arr = doc.object().value(QLatin1String("installed")).toArray();
    out.reserve(arr.size());
    for (const QJsonValue& val : arr) {
        const QJsonObject o = val.toObject();
        const QString id = o.value(QLatin1String("id")).toString().trimmed();
        if (!isSafeStorePackId(id))
            continue;
        InstalledStorePack p;
        p.id = id;
        const auto kind = kindFromName(o.value(QLatin1String("kind")).toString());
        if (!kind)
            continue;
        p.kind = *kind;
        p.courseId = o.value(QLatin1String("courseId")).toString().trimmed();
        p.fileName = o.value(QLatin1String("fileName")).toString().trimmed();
        p.templateId = o.value(QLatin1String("templateId")).toInt(0);
        p.sha256 = o.value(QLatin1String("sha256")).toString().trimmed().toLower();
        out.append(std::move(p));
    }
    return out;
}

bool StoreCatalog::installVerifiedPackFile(const StorePackInfo& pack, const QString& filePath, QString* errorOut) {
    if (!isSafeStorePackId(pack.id) || !isSafeStoreAssetName(pack.asset) || !isLowerHexSha256(pack.sha256)) {
        if (errorOut) *errorOut = QStringLiteral("Metadatos de paquete inválidos.");
        return false;
    }
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile() || fi.size() != pack.sizeBytes) {
        if (errorOut) *errorOut = QStringLiteral("Tamaño del paquete inesperado.");
        return false;
    }
    if (computeSha256(filePath) != pack.sha256) {
        if (errorOut) *errorOut = QStringLiteral("Verificación SHA-256 fallida.");
        return false;
    }

    if (pack.kind == StorePackKind::Drawings) { // pasa a ser una carpeta más de Elementos
        QFile in(filePath);
        if (!in.open(QIODevice::ReadOnly) || !elements::add(elements::offeredDrawings(in.readAll(), elements::folderNameFor(pack.courseId, pack.name)))) {
            if (errorOut) *errorOut = QStringLiteral("El paquete de dibujos no es válido.");
            return false;
        }
        return true;
    }

    QVector<InstalledStorePack> installed = loadInstalledPacks();
    installed.removeIf([&](const InstalledStorePack& e) { return e.id == pack.id; });

    InstalledStorePack entry;
    entry.id = pack.id;
    entry.kind = pack.kind;
    entry.courseId = pack.courseId;
    entry.sha256 = pack.sha256;

    if (pack.kind != StorePackKind::Template) {
        QFile in(filePath);
        if (!in.open(QIODevice::ReadOnly) || !installStoreContent(pack.kind, pack.id, in.readAll())) {
            if (errorOut) *errorOut = QStringLiteral("El paquete no es válido.");
            return false;
        }
        installed.append(entry);
        if (!saveInstalledPacks(installed)) {
            removeStoreContent(pack.kind, pack.id);
            if (errorOut) *errorOut = QStringLiteral("No se pudo actualizar el índice de la Tienda.");
            return false;
        }
        return true;
    }

    QTemporaryDir tempDir;
    if (!tempDir.isValid()) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo crear carpeta temporal.");
        return false;
    }
    const QString ext = QFileInfo(pack.asset).suffix().toLower();
    const QString safeExt = ext.isEmpty() ? QStringLiteral("svg") : ext;
    const QString namedPath = tempDir.filePath(sanitizeTemplateFileName(pack.name) + QLatin1Char('.') + safeExt);
    if (!QFile::copy(filePath, namedPath)) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo preparar la plantilla.");
        return false;
    }
    const auto added = addUserTemplate(namedPath);
    if (!added) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo importar la plantilla.");
        return false;
    }
    entry.templateId = int(*added);
    installed.append(entry);
    if (!saveInstalledPacks(installed)) {
        removeUserTemplate(*added);
        if (errorOut) *errorOut = QStringLiteral("No se pudo actualizar el índice de la Tienda.");
        return false;
    }
    return true;
}

bool StoreCatalog::removeInstalledPack(const QString& packId, QString* errorOut) {
    if (!isSafeStorePackId(packId)) {
        if (errorOut) *errorOut = QStringLiteral("Identificador inválido.");
        return false;
    }
    QVector<InstalledStorePack> installed = loadInstalledPacks();
    const auto it = std::find_if(installed.cbegin(), installed.cend(),
                                 [&](const InstalledStorePack& e) { return e.id == packId; });
    if (it == installed.cend())
        return false;
    const InstalledStorePack removed = *it;
    installed.erase(it);
    if (!saveInstalledPacks(installed)) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo actualizar el índice de la Tienda.");
        return false;
    }
    if (removed.templateId >= kUserTemplateBase) {
        removeUserTemplate(BackgroundTemplate(removed.templateId));
    }
    removeStoreContent(removed.kind, removed.id);
    return true;
}

StoreCatalog& StoreCatalog::instance() {
    static StoreCatalog catalog;
    return catalog;
}

StoreCatalog::StoreCatalog(QObject* parent)
    : QObject(parent),
      m_nam(new QNetworkAccessManager(this)) {
    reloadFromDisk();
}

StoreCatalog::~StoreCatalog() {
    if (m_catalogReply) {
        m_catalogReply->disconnect(this);
        m_catalogReply->abort();
        m_catalogReply->deleteLater();
        m_catalogReply = nullptr;
    }
    const QStringList activeIds = m_downloads.keys();
    for (const QString& id : activeIds)
        cleanupDownload(id, true);
}

void StoreCatalog::reloadFromDisk() {
    m_installed.clear();
    for (const InstalledStorePack& p : loadInstalledPacks())
        m_installed.insert(p.id, p);

    QFile cache(catalogCachePath());
    if (cache.exists() && cache.open(QIODevice::ReadOnly)) {
        if (const auto parsed = parseStoreCatalogJson(cache.readAll()))
            m_packs = *parsed;
    } else {
        m_packs.clear();
    }
}

const QVector<StorePackInfo>& StoreCatalog::includedPacks() {
    static const QVector<StorePackInfo> packs = [] {
        QVector<StorePackInfo> out;
        for (const elements::Included& pack : elements::included()) {
            StorePackInfo info;
            info.id = QStringLiteral("incluido-") + pack.id;
            info.kind = StorePackKind::Drawings;
            info.category = QStringLiteral("Pegatinas");
            info.name = pack.name;
            info.itemCount = int(pack.files.size());
            info.preview = QFileInfo(pack.files.value(0)).path(); // sus propias láminas
            for (const QString& file : pack.files)
                info.sizeBytes += QFileInfo(file).size();
            out.append(info);
        }
        return out;
    }();
    return packs;
}

std::optional<StorePackInfo> StoreCatalog::findPack(const QString& packId) const {
    for (const QVector<StorePackInfo>* list : {&includedPacks(), &m_packs})
        for (const StorePackInfo& p : *list)
            if (p.id == packId)
                return p;
    return std::nullopt;
}

bool StoreCatalog::isInstalled(const QString& packId) const {
    // Un paquete de Elementos está mientras siga su carpeta: se quita desde allí.
    if (const auto pack = findPack(packId); pack && pack->kind == StorePackKind::Drawings) {
        if (!elements::hasFolder(elements::folderNameFor(pack->courseId, pack->name)))
            return false;
        const auto* pieces = contents(packId); // sin haberlo visto, basta con la carpeta
        return !pieces || std::all_of(pieces->cbegin(), pieces->cend(), elements::has);
    }
    return m_installed.contains(packId);
}

bool StoreCatalog::isDownloading(const QString& packId) const {
    const ActiveDownload* dl = m_downloads.value(packId);
    return dl && dl->wanted;
}

int StoreCatalog::downloadProgress(const QString& packId) const {
    const auto it = m_downloads.constFind(packId);
    return it == m_downloads.constEnd() ? -1 : std::max(0, (*it)->lastPercent);
}

void StoreCatalog::refreshCatalog(bool force) {
    if (m_loading)
        return;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (!force && m_lastFetchSecs > 0 && (now - m_lastFetchSecs) < kRefreshCooldownSecs)
        return;

    const QUrl url(defaultCatalogUrl());
    if (!isTrustedStoreUrl(url)) {
        m_lastError = QStringLiteral("URL de catálogo no confiable.");
        emit catalogError(m_lastError);
        return;
    }

    m_loading = true;
    m_lastError.clear();
    emit catalogLoadingChanged();

    QNetworkReply* reply = m_nam->get(makeStoreRequest(url, kCatalogTimeoutMs));
    m_catalogReply = reply;

    connect(reply, &QNetworkReply::redirected, this, [this, reply](const QUrl& targetUrl) {
        if (!isTrustedStoreUrl(reply->url().resolved(targetUrl))) {
            m_lastError = QStringLiteral("Redirección bloqueada por seguridad.");
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_catalogReply = nullptr;
        m_loading = false;
        const QNetworkReply::NetworkError netErr = reply->error();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (!m_lastError.isEmpty()) {
            emit catalogLoadingChanged();
            emit catalogError(m_lastError);
            return;
        }
        if (httpStatus == 404) { // aún no se ha publicado nada: está vacía, no es un fallo
            m_packs.clear();
            QFile::remove(catalogCachePath());
            m_lastFetchSecs = QDateTime::currentSecsSinceEpoch();
            emit catalogLoadingChanged();
            emit catalogUpdated();
            return;
        }
        if (netErr != QNetworkReply::NoError || (httpStatus > 0 && httpStatus >= 400)) {
            m_lastError = httpStatus >= 400
                ? QStringLiteral("No se pudo leer la Tienda (HTTP %1).").arg(httpStatus)
                : QStringLiteral("Sin conexión con la Tienda (%1).").arg(errStr);
            emit catalogLoadingChanged();
            emit catalogError(m_lastError);
            return;
        }

        const auto parsed = parseStoreCatalogJson(body);
        if (!parsed) {
            m_lastError = QStringLiteral("El catálogo de la Tienda tiene un formato inválido.");
            emit catalogLoadingChanged();
            emit catalogError(m_lastError);
            return;
        }

        m_packs = *parsed;
        m_lastFetchSecs = QDateTime::currentSecsSinceEpoch();
        if (QDir().mkpath(storeDir())) {
            QSaveFile cache(catalogCachePath());
            if (cache.open(QIODevice::WriteOnly)) {
                if (cache.write(body) == body.size())
                    cache.commit();
                else
                    cache.cancelWriting();
            }
        }
        emit catalogLoadingChanged();
        emit catalogUpdated();
    });
}

void StoreCatalog::cleanupDownload(const QString& packId, bool removePart) {
    ActiveDownload* dl = m_downloads.take(packId);
    if (!dl)
        return;
    if (dl->reply) {
        dl->reply->disconnect(this);
        dl->reply->abort();
        dl->reply->deleteLater();
        dl->reply = nullptr;
    }
    if (dl->partFile) {
        if (dl->partFile->isOpen())
            dl->partFile->close();
        delete dl->partFile;
        dl->partFile = nullptr;
    }
    delete dl->hasher;
    dl->hasher = nullptr;
    if (removePart && !dl->partPath.isEmpty())
        QFile::remove(dl->partPath);
    delete dl;
}

void StoreCatalog::setNetwork(QNetworkAccessManager* network) {
    m_nam = network ? network : new QNetworkAccessManager(this);
    m_contents.clear();
    m_lastFetchSecs = 0;
    reloadFromDisk();
}

const QVector<elements::Offered>* StoreCatalog::contents(const QString& packId) const {
    if (const auto it = m_contents.constFind(packId); it != m_contents.constEnd())
        return &*it;
    const auto pack = findPack(packId);
    if (!pack || pack->kind != StorePackKind::Drawings)
        return nullptr;
    QVector<elements::Offered> pieces;
    if (packId.startsWith(kIncluded)) {
        for (const elements::Included& own : elements::included())
            if (own.id == packId.mid(kIncluded.size()))
                pieces = elements::offeredImages(own);
    } else if (computeSha256(openedPath(packId)) == pack->sha256) { // se vio antes y sigue siendo el mismo
        QFile file(openedPath(packId));
        if (file.open(QIODevice::ReadOnly))
            pieces = elements::offeredDrawings(file.readAll(), elements::folderNameFor(pack->courseId, pack->name));
    }
    return pieces.isEmpty() ? nullptr : &*m_contents.insert(packId, pieces);
}

void StoreCatalog::openPack(const QString& packId) {
    if (contents(packId)) {
        emit packOpened(packId);
        return;
    }
    const auto pack = findPack(packId);
    if (pack && pack->kind == StorePackKind::Drawings && !m_downloads.contains(packId))
        startDownload(*pack, false);
}

bool StoreCatalog::addPieces(const QString& packId, const QVector<int>& pieces) {
    const auto* all = contents(packId);
    QVector<elements::Offered> chosen;
    for (int i : pieces)
        if (all && i >= 0 && i < all->size())
            chosen.append(all->at(i));
    if (!elements::add(chosen)) {
        emit packError(packId, QStringLiteral("No se pudo guardar."));
        return false;
    }
    emit packInstalled(packId);
    return true;
}

bool StoreCatalog::downloadPack(const QString& packId) {
    if (ActiveDownload* dl = m_downloads.value(packId)) { // ya venía en camino
        dl->wanted = true;
        emit packDownloadProgress(packId, std::max(0, dl->lastPercent));
        return true;
    }
    const auto found = findPack(packId);
    if (!found) {
        emit packError(packId, QStringLiteral("Paquete no encontrado en el catálogo."));
        return false;
    }
    if (const auto* pieces = contents(packId)) {
        QVector<int> all(pieces->size());
        std::iota(all.begin(), all.end(), 0);
        return addPieces(packId, all);
    }
    return startDownload(*found, true);
}

bool StoreCatalog::startDownload(const StorePackInfo& pack, bool wanted) {
    const StorePackInfo* found = &pack;
    const QString packId = pack.id;
    const QUrl url(found->url);
    if (!isTrustedStoreUrl(url) || !isSafeStorePackId(found->id) || !isSafeStoreAssetName(found->asset)) {
        emit packError(packId, QStringLiteral("URL de descarga no confiable."));
        return false;
    }
    if (!QDir().mkpath(storeDir())) {
        emit packError(packId, QStringLiteral("No se pudo crear la carpeta de la Tienda."));
        return false;
    }

    auto* dl = new ActiveDownload();
    dl->pack = *found;
    dl->wanted = wanted;
    dl->partPath = storeDir() + QLatin1Char('/') + found->id + QStringLiteral(".part");
    QFile::remove(dl->partPath);
    dl->partFile = new QFile(dl->partPath);
    if (!dl->partFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString err = dl->partFile->errorString();
        delete dl->partFile;
        QFile::remove(dl->partPath);
        delete dl;
        emit packError(packId, QStringLiteral("No se pudo guardar la descarga: %1").arg(err));
        return false;
    }
    dl->hasher = new QCryptographicHash(QCryptographicHash::Sha256);
    dl->lastPercent = 0;
    m_downloads.insert(packId, dl);
    emit packDownloadProgress(packId, 0);

    QNetworkReply* reply = m_nam->get(makeStoreRequest(url, kPackTimeoutMs));
    dl->reply = reply;

    connect(reply, &QNetworkReply::redirected, this, [this, packId, reply](const QUrl& targetUrl) {
        ActiveDownload* cur = m_downloads.value(packId, nullptr);
        if (!cur || cur->reply != reply)
            return;
        if (!isTrustedStoreUrl(reply->url().resolved(targetUrl))) {
            cur->failed = true;
            cur->failReason = QStringLiteral("Redirección bloqueada por seguridad.");
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::readyRead, this, [this, packId, reply]() {
        ActiveDownload* cur = m_downloads.value(packId, nullptr);
        if (!cur || cur->reply != reply || cur->failed || !cur->partFile || !cur->hasher)
            return;
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        if (cur->receivedBytes + chunk.size() > cur->pack.sizeBytes || cur->receivedBytes + chunk.size() > kMaxPackBytes) {
            cur->failed = true;
            cur->failReason = QStringLiteral("El paquete excede el tamaño esperado.");
            reply->abort();
            return;
        }
        if (cur->partFile->write(chunk) != chunk.size()) {
            cur->failed = true;
            cur->failReason = cur->partFile->errorString();
            reply->abort();
            return;
        }
        cur->hasher->addData(chunk);
        cur->receivedBytes += chunk.size();
        const int pct = std::clamp(int((cur->receivedBytes * 100) / std::max<qint64>(1, cur->pack.sizeBytes)), 0, 99);
        if (pct != cur->lastPercent) {
            cur->lastPercent = pct;
            emit packDownloadProgress(packId, pct);
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, packId, reply]() {
        ActiveDownload* cur = m_downloads.value(packId, nullptr);
        if (!cur || cur->reply != reply) {
            reply->deleteLater();
            return;
        }
        const StorePackInfo pack = cur->pack;
        if (!cur->failed && cur->partFile && cur->hasher) {
            const QByteArray tail = reply->readAll();
            if (!tail.isEmpty()) {
                if (cur->receivedBytes + tail.size() > pack.sizeBytes
                    || cur->receivedBytes + tail.size() > kMaxPackBytes) {
                    cur->failed = true;
                    cur->failReason = QStringLiteral("El paquete excede el tamaño esperado.");
                } else if (cur->partFile->write(tail) != tail.size()) {
                    cur->failed = true;
                    cur->failReason = cur->partFile->errorString();
                } else {
                    cur->hasher->addData(tail);
                    cur->receivedBytes += tail.size();
                }
            }
        }
        if (!cur->failed && cur->partFile && !cur->partFile->flush()) {
            cur->failed = true;
            cur->failReason = cur->partFile->errorString();
        }
        const QNetworkReply::NetworkError netErr = reply->error();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString netErrStr = reply->errorString();
        const bool failed = cur->failed;
        const QString failReason = cur->failReason;
        const QString partPath = cur->partPath;
        const bool wanted = cur->wanted;
        const QString gotSha = cur->hasher ? QString::fromLatin1(cur->hasher->result().toHex()).toLower() : QString();
        const qint64 gotBytes = cur->receivedBytes;
        cur->reply = nullptr;
        reply->deleteLater();
        cleanupDownload(packId, false);

        const auto fail = [&](const QString& message) {
            QFile::remove(partPath);
            if (wanted)
                emit packError(packId, message);
            else
                emit packNotOpened(packId);
        };
        if (failed) {
            fail(failReason);
            return;
        }
        if (netErr != QNetworkReply::NoError || (httpStatus > 0 && httpStatus >= 400)) {
            fail(httpStatus >= 400
                ? QStringLiteral("Error al descargar (HTTP %1).").arg(httpStatus)
                : QStringLiteral("Error de red: %1").arg(netErrStr));
            return;
        }
        if (gotBytes != pack.sizeBytes || gotSha != pack.sha256) {
            fail(QStringLiteral("Integridad SHA-256 inválida."));
            return;
        }
        if (pack.kind == StorePackKind::Drawings) { // se guarda para verlo también sin internet
            m_contents.remove(packId);
            QFile::remove(openedPath(packId));
            QDir().mkpath(QFileInfo(openedPath(packId)).path());
            if (!QFile::rename(partPath, openedPath(packId)) || !contents(packId)) {
                fail(QStringLiteral("El paquete de dibujos no es válido."));
                return;
            }
            emit packOpened(packId);
            if (wanted)
                downloadPack(packId);
            return;
        }
        QString installErr;
        const bool ok = installVerifiedPackFile(pack, partPath, &installErr);
        QFile::remove(partPath);
        if (!ok) {
            fail(installErr.isEmpty() ? QStringLiteral("No se pudo instalar el paquete.") : installErr);
            return;
        }
        m_installed.clear();
        for (const InstalledStorePack& p : loadInstalledPacks())
            m_installed.insert(p.id, p);
        emit packDownloadProgress(packId, 100);
        emit packInstalled(packId);
    });
    return true;
}

bool StoreCatalog::removePack(const QString& packId) {
    QString err;
    if (!removeInstalledPack(packId, &err)) {
        if (!err.isEmpty())
            emit packError(packId, err);
        return false;
    }
    m_installed.remove(packId);
    emit packRemoved(packId);
    return true;
}

} // namespace finily
