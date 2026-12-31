#include "engine/FormulaCatalog.h"
#include "engine/OcrModelDownloader.h"
#include "engine/StickerLibrary.h"
#include "engine/StoreCatalog.h"
#include "engine/UserTemplates.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest/QtTest>

#include <algorithm>

using namespace finily;

namespace {

QString sha256OfFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&f);
    return QString::fromLatin1(hash.result().toHex()).toLower();
}

} // namespace

class TestStoreCatalog : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
    }

    void trustedStoreUrls() {
        // Casos válidos
        QVERIFY(isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://github.com/Yorditry2/Finily/releases/download/tienda-v1/catalog.json"))));
        QVERIFY(isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://github.com/Yorditry2/Finily/releases/download/tienda-v1/geometria.json"))));
        QVERIFY(isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://objects.githubusercontent.com/github-production-release-asset-123/abc"))));
        QVERIFY(isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://release-assets.githubusercontent.com/asset/1"))));
        QVERIFY(isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://github-releases.githubusercontent.com/asset/2"))));
        QVERIFY(isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://github.com:443/Yorditry2/Finily/releases/download/tienda-v1/a.svg"))));

        // Casos rechazados
        QVERIFY(!isTrustedStoreUrl(QUrl(QStringLiteral(
            "http://github.com/Yorditry2/Finily/releases/download/tienda-v1/catalog.json"))));
        QVERIFY(!isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://evil.example.com/Yorditry2/Finily/releases/download/tienda-v1/catalog.json"))));
        QVERIFY(!isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://github.com/otro/Finily/releases/download/tienda-v1/catalog.json"))));
        QVERIFY(!isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://github.com/Yorditry2/Finily/releases/../../otro/repo/x.json"))));
        QVERIFY(!isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://user:pass@github.com/Yorditry2/Finily/releases/download/tienda-v1/catalog.json"))));
        QVERIFY(!isTrustedStoreUrl(QUrl(QStringLiteral(
            "https://github.com:8443/Yorditry2/Finily/releases/download/tienda-v1/catalog.json"))));
    }

    void rejectsMalformedCatalogEntries() {
        const QByteArray badAssetJson = QByteArrayLiteral(
            "{\"version\":1,\"packs\":[{\"id\":\"bad-asset\",\"kind\":\"drawings\","
            "\"category\":\"Ciencias\",\"name\":\"Evil\",\"asset\":\"../evil.json\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/tienda-v1/evil.json\","
            "\"sizeBytes\":100,"
            "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}]}");
        QVERIFY(!parseStoreCatalogJson(badAssetJson).has_value());

        const QByteArray badShaJson = QByteArrayLiteral(
            "{\"version\":1,\"packs\":[{\"id\":\"bad-sha\",\"kind\":\"template\","
            "\"category\":\"Ciencias\",\"name\":\"Bad\",\"asset\":\"a.svg\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/tienda-v1/a.svg\","
            "\"sizeBytes\":100,\"sha256\":\"not-a-sha\"}]}");
        QVERIFY(!parseStoreCatalogJson(badShaJson).has_value());

        const QByteArray badUrlJson = QByteArrayLiteral(
            "{\"version\":1,\"packs\":[{\"id\":\"bad-url\",\"kind\":\"template\","
            "\"category\":\"Ciencias\",\"name\":\"Bad\",\"asset\":\"a.svg\","
            "\"url\":\"https://example.com/a.svg\","
            "\"sizeBytes\":100,"
            "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}]}");
        QVERIFY(!parseStoreCatalogJson(badUrlJson).has_value());
    }

    void repoCatalogMatchesActualFilesAndInstallsCleanly() {
        const QString sourceRoot = QString::fromUtf8(FINILY_SOURCE_DIR);
        const QString catalogPath = sourceRoot + QStringLiteral("/tienda/catalog.json");
        QFile catFile(catalogPath);
        QVERIFY2(catFile.open(QIODevice::ReadOnly), qPrintable(catalogPath));
        const auto parsed = parseStoreCatalogJson(catFile.readAll());
        QVERIFY(parsed.has_value());
        QVERIFY(parsed->size() >= 7);

        // Verificar que cada archivo en tienda/ coincide en tamaño y SHA-256 con catalog.json.
        for (const StorePackInfo& pack : *parsed) {
            const QString sub = pack.kind == StorePackKind::Drawings
                ? QStringLiteral("/tienda/dibujos/")
                : QStringLiteral("/tienda/plantillas/");
            const QString assetPath = sourceRoot + sub + pack.asset;
            const QFileInfo fi(assetPath);
            QVERIFY2(fi.exists() && fi.isFile(), qPrintable(assetPath));
            QCOMPARE(fi.size(), pack.sizeBytes);
            QCOMPARE(sha256OfFile(assetPath), pack.sha256);
        }

        // Limpiar estado de prueba previo.
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QDir(appData + QStringLiteral("/store")).removeRecursively();
        QDir(appData + QStringLiteral("/templates")).removeRecursively();
        invalidateStoreStickersCache();

        // Instalar y quitar un paquete de dibujos (Biología).
        const auto bioIt = std::find_if(parsed->cbegin(), parsed->cend(),
                                        [](const StorePackInfo& p) { return p.id == QLatin1String("dibujos-biologia"); });
        QVERIFY(bioIt != parsed->cend());
        const QString bioFile = sourceRoot + QStringLiteral("/tienda/dibujos/") + bioIt->asset;
        QString err;
        QVERIFY2(StoreCatalog::installVerifiedPackFile(*bioIt, bioFile, &err), qPrintable(err));

        const QVector<StickerTemplate> stickers = allStickerTemplates();
        const auto foundBio = std::find_if(stickers.cbegin(), stickers.cend(),
                                           [](const StickerTemplate& t) { return t.id == QLatin1String("bio_cell"); });
        QVERIFY(foundBio != stickers.cend());
        QVERIFY(!foundBio->isCustom);
        QCOMPARE(foundBio->courseId, QStringLiteral("biologia"));
        auto hasFormulaId = [](const QString& courseId, const QString& entryId) {
            for (const auto& [topic, list] : formulaTopicsForCourse(courseId))
                for (const FormulaEntry& e : list)
                    if (e.id == entryId)
                        return true;
            return false;
        };
        QVERIFY(hasFormulaId(QStringLiteral("biologia"), QStringLiteral("tpl:bio_cell")));

        QVERIFY2(StoreCatalog::removeInstalledPack(bioIt->id, &err), qPrintable(err));
        const QVector<StickerTemplate> afterRemove = allStickerTemplates();
        QVERIFY(std::none_of(afterRemove.cbegin(), afterRemove.cend(),
                             [](const StickerTemplate& t) { return t.id == QLatin1String("bio_cell"); }));
        QVERIFY(!hasFormulaId(QStringLiteral("biologia"), QStringLiteral("tpl:bio_cell")));

        // Instalar y quitar una plantilla SVG (Plano cartesiano).
        const auto tplIt = std::find_if(parsed->cbegin(), parsed->cend(),
                                        [](const StorePackInfo& p) { return p.id == QLatin1String("plantilla-plano-cartesiano"); });
        QVERIFY(tplIt != parsed->cend());
        const QString tplFile = sourceRoot + QStringLiteral("/tienda/plantillas/") + tplIt->asset;
        QVERIFY2(StoreCatalog::installVerifiedPackFile(*tplIt, tplFile, &err), qPrintable(err));

        const QVector<UserTemplate> userTpls = userTemplates();
        QVERIFY(std::any_of(userTpls.cbegin(), userTpls.cend(),
                            [](const UserTemplate& u) { return u.name == QLatin1String("Plano cartesiano"); }));

        QVERIFY2(StoreCatalog::removeInstalledPack(tplIt->id, &err), qPrintable(err));
        const QVector<UserTemplate> userTplsAfter = userTemplates();
        QVERIFY(std::none_of(userTplsAfter.cbegin(), userTplsAfter.cend(),
                             [](const UserTemplate& u) { return u.name == QLatin1String("Plano cartesiano"); }));

        // Rechazar archivo con SHA-256 alterado.
        QTemporaryDir badDir;
        QVERIFY(badDir.isValid());
        const QString badFile = badDir.filePath(bioIt->asset);
        QVERIFY(QFile::copy(bioFile, badFile));
        QFile tamper(badFile);
        QVERIFY(tamper.open(QIODevice::Append));
        tamper.write(" ");
        tamper.close();
        QVERIFY(!StoreCatalog::installVerifiedPackFile(*bioIt, badFile, &err));
    }

    void ocrDownloaderCancelWhenIdleIsSafe() {
        auto& dl = OcrModelDownloader::instance();
        QVERIFY(!dl.isDownloading());
        dl.cancelAll();
        dl.cancelAll();
        QVERIFY(!dl.isDownloading());
    }
};

QTEST_MAIN(TestStoreCatalog)
#include "test_store_catalog.moc"
