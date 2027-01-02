#include "engine/ElementsLibrary.h"
#include "engine/GeometryEngine.h"
#include "engine/LassoEngine.h"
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

        // Lo que aún no conoce esta versión se salta, sin perder el resto.
        const auto newer = parseStoreCatalogJson(R"({"version":1,"packs":[{"id":"algo","kind":"futuro"}]})");
        QVERIFY(newer.has_value() && newer->isEmpty());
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

        // Un paquete de dibujos (Biología) pasa a ser una carpeta de Elementos.
        QDir(appData + QStringLiteral("/elementos")).removeRecursively();
        const auto bioIt = std::find_if(parsed->cbegin(), parsed->cend(),
                                        [](const StorePackInfo& p) { return p.id == QLatin1String("dibujos-biologia"); });
        QVERIFY(bioIt != parsed->cend());
        const QString bioFile = sourceRoot + QStringLiteral("/tienda/dibujos/") + bioIt->asset;
        QString err;
        QVERIFY2(StoreCatalog::installVerifiedPackFile(*bioIt, bioFile, &err), qPrintable(err));

        QVERIFY(elements::hasFolder(QStringLiteral("Biología")));
        const auto biology = elements::find(QStringLiteral("biologia"));
        QVERIFY(biology.items.size() >= 3);
        QVERIFY(StoreCatalog::loadInstalledPacks().isEmpty()); // no queda atado a la Tienda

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

    // Los dibujos que se descargan quedan por temas, enteros, y al agrandarlos crece todo.
    void drawingPacksBecomeFolders() {
        const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QDir(data + QStringLiteral("/elementos")).removeRecursively();
        const QString root = QString::fromUtf8(FINILY_SOURCE_DIR) + QStringLiteral("/tienda/");
        QFile catalog(root + QStringLiteral("catalog.json"));
        QVERIFY(catalog.open(QIODevice::ReadOnly));
        const auto packs = parseStoreCatalogJson(catalog.readAll());
        QVERIFY(packs.has_value());
        int installed = 0;
        for (const StorePackInfo& pack : *packs)
            if (pack.kind == StorePackKind::Drawings) {
                QVERIFY(StoreCatalog::installVerifiedPackFile(pack, root + QStringLiteral("dibujos/") + pack.asset));
                const QString folder = elements::root() + QLatin1Char('/') + elements::folderNameFor(pack.courseId, pack.name);
                QCOMPARE(elements::find(QFileInfo(folder).fileName()).items.size(), pack.itemCount);
                QVERIFY(!elements::cover(folder).isEmpty());
                // Otra vez no duplica nada.
                QVERIFY(StoreCatalog::installVerifiedPackFile(pack, root + QStringLiteral("dibujos/") + pack.asset));
                QCOMPARE(elements::find(QFileInfo(folder).fileName()).items.size(), pack.itemCount);
                ++installed;
            }
        QCOMPARE(installed, 3);
        QVERIFY(elements::list(elements::root() + QStringLiteral("/Geometría")).folders.size() >= 4);

        bool anyAngle = false;
        for (const QString& path : elements::find(QStringLiteral("geometria")).items) {
            auto page = elements::loadDrawing(path);
            QVERIFY2(page && !page->shapes.isEmpty() && !page->texts.isEmpty(), qPrintable(path));
            QVERIFY(!elements::renderDrawing(*page, 160, true).isNull());
            const auto armOf = [](const QVector<ShapeItem>& shapes) {
                for (const auto& sh : shapes)
                    if (sh.kind == ShapeKind::AngleMarker && sh.vertices.size() == 3)
                        return QLineF(sh.vertices[0], sh.vertices[1]).length();
                return 0.0;
            };
            const double before = armOf(page->shapes);
            if (before <= 0.0)
                continue;
            anyAngle = true;
            QVector<Stroke> strokes;
            QSet<QString> ids;
            for (const auto& sh : page->shapes)
                ids.insert(sh.id);
            const QVector<ShapeItem> original = page->shapes;
            scaleSelection(strokes, page->shapes, {}, ids, QPointF(0, 0), 3.0, 3.0, nullptr, nullptr);
            updateShapeLinks(page->shapes, original, ids);
            QVERIFY2(armOf(page->shapes) > before * 2.0, qPrintable(path)); // el arco crece con la figura
        }
        QVERIFY(anyAngle);
    }

    // Jardín y Papelería vienen puestas; si se quitan, la Tienda las devuelve sin internet.
    void includedPacksComeBack() {
        const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QDir(data + QStringLiteral("/elementos")).removeRecursively();
        auto& store = StoreCatalog::instance();
        QCOMPARE(StoreCatalog::includedPacks().size(), 2);
        for (const StorePackInfo& pack : StoreCatalog::includedPacks()) {
            const QString folder = elements::root() + QLatin1Char('/') + pack.name;
            QVERIFY(store.isInstalled(pack.id));
            QCOMPARE(elements::list(folder).items.size(), pack.itemCount);
            QVERIFY(pack.itemCount >= 12);
            QCOMPARE(elements::remove({folder}).size(), 1);
            QVERIFY(!store.isInstalled(pack.id));
            QVERIFY(store.downloadPack(pack.id));
            QVERIFY(store.isInstalled(pack.id));
            QCOMPARE(elements::list(folder).items.size(), pack.itemCount);
        }
    }
};

QTEST_MAIN(TestStoreCatalog)
#include "test_store_catalog.moc"
