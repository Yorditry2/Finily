#include "core/Types.h"
#include "engine/ImageVectorizer.h"
#include "engine/UpdateManager.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLinearGradient>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QPainter>
#include <QPolygonF>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest/QtTest>

#include <cmath>
#include <numbers>

using namespace finily;

class TestUpdates : public QObject {
    Q_OBJECT

private slots:
    void updateManifestParsesAndRejectsUntrustedUrls() {
        const QByteArray validJson = QByteArrayLiteral(
            "{\"version\":\"0.2.1\","
            "\"tag\":\"v0.2.1\","
            "\"published_at\":\"2026-11-24T20:00:00Z\","
            "\"release_url\":\"https://github.com/Yorditry2/Finily/releases/tag/v0.2.1\","
            "\"windows\":{"
            "\"asset\":\"Finily-Setup-x64.exe\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/v0.2.1/"
            "Finily-Setup-x64.exe\","
            "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\""
            "},"
            "\"linux\":{"
            "\"tarball\":{\"asset\":\"Finily-Linux-x64.tar.gz\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/v0.2.1/Finily-Linux-x64.tar.gz\","
            "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}"
            "}}");
        const auto parsed = parseUpdateManifest(validJson);
        QVERIFY(parsed.has_value());
        QVERIFY(parsed->valid);
        QCOMPARE(parsed->version, QStringLiteral("0.2.1"));
        QCOMPARE(parsed->installerAsset, QStringLiteral("Finily-Setup-x64.exe"));
        QCOMPARE(parsed->installerSha256.size(), 64);

        const QByteArray httpRelease = QByteArrayLiteral(
            "{\"version\":\"0.2.1\","
            "\"release_url\":\"http://github.com/Yorditry2/Finily/releases/tag/v0.2.1\"}");
        QVERIFY(!parseUpdateManifest(httpRelease).has_value());

        const QByteArray evilHost = QByteArrayLiteral(
            "{\"version\":\"0.2.1\","
            "\"release_url\":\"https://github.com/Yorditry2/Finily/releases/tag/v0.2.1\","
            "\"windows\":{"
            "\"asset\":\"Finily-Setup-x64.exe\","
            "\"url\":\"https://evil.example.com/Finily-Setup-x64.exe\","
            "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\""
            "}}");
        QVERIFY(!parseUpdateManifest(evilHost).has_value());

        const QByteArray badAssetPath = QByteArrayLiteral(
            "{\"version\":\"0.2.1\","
            "\"release_url\":\"https://github.com/Yorditry2/Finily/releases/tag/v0.2.1\","
            "\"windows\":{"
            "\"asset\":\"../Finily-Setup-x64.exe\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/v0.2.1/"
            "Finily-Setup-x64.exe\","
            "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\""
            "}}");
        QVERIFY(!parseUpdateManifest(badAssetPath).has_value());

        const QByteArray badSha = QByteArrayLiteral(
            "{\"version\":\"0.2.1\","
            "\"release_url\":\"https://github.com/Yorditry2/Finily/releases/tag/v0.2.1\","
            "\"windows\":{"
            "\"asset\":\"Finily-Setup-x64.exe\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/v0.2.1/"
            "Finily-Setup-x64.exe\","
            "\"sha256\":\"not-a-valid-sha256\""
            "}}");
        QVERIFY(!parseUpdateManifest(badSha).has_value());
    }

    void updateManifestParsesFlatpakAndRejectsUntrustedUrls() {
        const QByteArray validFlatpakJson = QByteArrayLiteral(
            "{\"version\":\"0.3.2\","
            "\"tag\":\"v0.3.2\","
            "\"published_at\":\"2026-11-29T20:00:00Z\","
            "\"release_url\":\"https://github.com/Yorditry2/Finily/releases/tag/v0.3.2\","
            "\"windows\":{"
            "\"asset\":\"Finily-Setup-x64.exe\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/v0.3.2/"
            "Finily-Setup-x64.exe\","
            "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\""
            "},"
            "\"linux\":{"
            "\"flatpak\":{"
            "\"app_id\":\"io.github.yorditry2.Finily\","
            "\"asset\":\"Finily-x86_64.flatpak\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/v0.3.2/"
            "Finily-x86_64.flatpak\","
            "\"sha256\":\"fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210\""
            "}}}");
        const auto parsed = parseUpdateManifest(validFlatpakJson);
        QVERIFY(parsed.has_value());
        QVERIFY(parsed->valid);
        QCOMPARE(parsed->flatpakAppId, QStringLiteral("io.github.yorditry2.Finily"));
        QCOMPARE(parsed->flatpakAsset, QStringLiteral("Finily-x86_64.flatpak"));
        QCOMPARE(parsed->flatpakSha256.size(), 64);

        const QByteArray untrustedFlatpak = QByteArrayLiteral(
            "{\"version\":\"0.3.2\","
            "\"release_url\":\"https://github.com/Yorditry2/Finily/releases/tag/v0.3.2\","
            "\"linux\":{"
            "\"flatpak\":{"
            "\"app_id\":\"io.github.yorditry2.Finily\","
            "\"asset\":\"Finily-x86_64.flatpak\","
            "\"url\":\"https://evil.example.com/Finily-x86_64.flatpak\","
            "\"sha256\":\"fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210\""
            "}}}");
        QVERIFY(!parseUpdateManifest(untrustedFlatpak).has_value());

        QJsonObject root = QJsonDocument::fromJson(validFlatpakJson).object();
        const QJsonObject flatpak = root.value(QStringLiteral("linux")).toObject()
                                       .value(QStringLiteral("flatpak")).toObject();
        root.remove(QStringLiteral("linux"));
        root.insert(QStringLiteral("flatpak"), flatpak);
        const auto rootParsed = parseUpdateManifest(QJsonDocument(root).toJson());
        QVERIFY(rootParsed.has_value());
        QCOMPARE(rootParsed->flatpakUrl, parsed->flatpakUrl);

        root.remove(QStringLiteral("flatpak"));
        const auto withoutFlatpak = parseUpdateManifest(QJsonDocument(root).toJson());
        QVERIFY(withoutFlatpak.has_value());
        QVERIFY(withoutFlatpak->flatpakAsset.isEmpty());
        root.insert(QStringLiteral("linux"), QJsonObject{
            {QStringLiteral("tarball"), QJsonObject{}}});
        QVERIFY(parseUpdateManifest(QJsonDocument(root).toJson()).has_value());
        root.insert(QStringLiteral("linux"), QJsonValue(QJsonValue::Null));
        QVERIFY(parseUpdateManifest(QJsonDocument(root).toJson()).has_value());

        root.insert(QStringLiteral("linux"), QJsonObject{
            {QStringLiteral("flatpak"), QJsonValue(QJsonValue::Null)}});
        QVERIFY(!parseUpdateManifest(QJsonDocument(root).toJson()).has_value());
        root.remove(QStringLiteral("linux"));
        root.insert(QStringLiteral("flatpak"), false);
        QVERIFY(!parseUpdateManifest(QJsonDocument(root).toJson()).has_value());
    }

    void updateDownloadIsBlockedOutsideWindows() {
#ifndef Q_OS_WIN
        QStandardPaths::setTestModeEnabled(true);
        UpdateManager manager;
        // A failing baseline must never contact GitHub during this test.
        auto* network = manager.findChild<QNetworkAccessManager*>();
        QVERIFY(network);
        network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy,
                                       QStringLiteral("127.0.0.1"), 9));
        QSignalSpy failed(&manager, &UpdateManager::downloadFailed);
        QSignalSpy progress(&manager, &UpdateManager::downloadProgress);
        QSignalSpy finished(&manager, &UpdateManager::installerReady);
        const QString cache = UpdateManager::updatesCacheDir();
        const bool cacheExisted = QFileInfo::exists(cache);
        const QStringList cacheEntries = QDir(cache).entryList(QDir::Files | QDir::Hidden);
        UpdateInfo info;
        info.valid = true;
        info.installerAsset = QStringLiteral("Finily-Setup-x64.exe");
        info.installerUrl = QStringLiteral(
            "https://github.com/Yorditry2/Finily/releases/download/v0.4.3/Finily-Setup-x64.exe");
        info.installerSha256 = QString(64, QLatin1Char('0'));
        manager.downloadUpdate(info);
        QCOMPARE(failed.count(), 1);
        QVERIFY(!failed.first().first().toString().isEmpty());
        QCOMPARE(progress.count(), 0);
        QCOMPARE(finished.count(), 0);
        QVERIFY(!manager.isDownloading());
        QCOMPARE(QFileInfo::exists(cache), cacheExisted);
        QCOMPARE(QDir(cache).entryList(QDir::Files | QDir::Hidden), cacheEntries);
#endif
    }

    void updateVersionComparisonHandlesSemver() {
        QVERIFY(isNewerVersion(QStringLiteral("0.2.1"), QStringLiteral("0.2.0")));
        QVERIFY(isNewerVersion(QStringLiteral("0.10.0"), QStringLiteral("0.2.0")));
        QVERIFY(isNewerVersion(QStringLiteral("v0.3.0"), QStringLiteral("0.2.0")));
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0"), QStringLiteral("0.2.0-preview.1")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0"), QStringLiteral("0.2.0")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.1.9"), QStringLiteral("0.2.0")));
    }

    void updateSha256ComputesExpectedHash() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("payload.bin"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("finily-test"), 11);
        file.close();

        const QString expected = QString::fromLatin1(
            QCryptographicHash::hash("finily-test", QCryptographicHash::Sha256).toHex());
        QCOMPARE(computeFileSha256(filePath), expected);
    }

    void imageVectorizerExtractsTriangleAndAltitudeIgnoringText() {
        QImage img(420, 320, QImage::Format_ARGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::black, 3.0));
            // Triángulo + altura interna
            const QPointF a(70, 260), b(210, 60), c(350, 260), h(210, 260);
            p.drawPolygon(QPolygonF{a, b, c});
            p.drawLine(b, h);
            // Texto pequeño alrededor que debe ignorarse
            QFont f(QStringLiteral("Sans Serif"), 12);
            p.setFont(f);
            p.drawText(QPointF(48, 272), QStringLiteral("A"));
            p.drawText(QPointF(206, 46), QStringLiteral("B"));
            p.drawText(QPointF(358, 272), QStringLiteral("C"));
            p.drawText(QPointF(16, 26), QStringLiteral("Hallar x"));
        }

        const QRectF target(0, 0, 420, 320);
        const VectorizeResult res = vectorizeGeometryFromImage(img, target);
        QVERIFY(!res.shapes.isEmpty());
        QVERIFY(res.elapsedMs < 500);
        bool hasTriangleOrLines = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Triangle || s.kind == ShapeKind::Line)
                hasTriangleOrLines = true;
        }
        QVERIFY(hasTriangleOrLines);
        // No debe explotar en decenas de segmentos de texto
        QVERIFY(res.shapes.size() <= 8);
    }

    void imageVectorizerExtractsCircleFromDarkImage() {
        QImage img(320, 320, QImage::Format_ARGB32);
        img.fill(QColor(QStringLiteral("#16181d")));
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::white, 3.0));
            p.drawEllipse(QPointF(160, 160), 90, 90);
        }

        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 320, 320));
        QCOMPARE(res.shapes.size(), 1);
        QCOMPARE(res.shapes[0].kind, ShapeKind::Circle);
        const QPointF center = res.shapes[0].vertices[0];
        const double radius = std::hypot(res.shapes[0].vertices[1].x() - center.x(),
                                         res.shapes[0].vertices[1].y() - center.y());
        QVERIFY(std::abs(center.x() - 160.0) < 3.0);
        QVERIFY(std::abs(center.y() - 160.0) < 3.0);
        QVERIFY(std::abs(radius - 90.0) < 3.5);
    }

    void imageVectorizerHandlesShadowedPhotoAndGapOnEdge() {
        QImage img(420, 300, QImage::Format_ARGB32);
        {
            QPainter p(&img);
            // Fondo con sombra diagonal fuerte como foto de libro en papel
            QLinearGradient grad(0, 0, 420, 300);
            grad.setColorAt(0.0, QColor(215, 210, 205));
            grad.setColorAt(1.0, QColor(115, 110, 108));
            p.fillRect(img.rect(), grad);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(25, 25, 25), 3.0));
            const QPointF A(45, 170), B(290, 50), C(360, 165), P(210, 255);
            p.drawPolygon(QPolygonF{A, B, C, P});
            // Diagonal AC con un pequeño corte de 12 px en medio (simula marca/punto)
            p.drawLine(A, QPointF(170, 168));
            p.drawLine(QPointF(182, 168), C);
            p.drawLine(B, P);
            // Arquito pequeño de ángulo en el vértice B
            p.drawArc(QRectF(B.x() - 28, B.y() - 28, 56, 56), 210 * 16, 65 * 16);
        }

        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 420, 300));
        QVERIFY(!res.shapes.isEmpty());
        QVERIFY(res.elapsedMs < 500);
        // Ningún segmento recto debe haberse clasificado falsamente como Arc
        for (const ShapeItem& s : res.shapes)
            QVERIFY(s.kind != ShapeKind::Arc);
        QVERIFY(res.shapes.size() >= 3 && res.shapes.size() <= 10);
    }

    void imageVectorizerKeepsStraightVerticalSegmentAndConnectsPC() {
        QImage img(400, 320, QImage::Format_ARGB32);
        img.fill(QColor(185, 180, 175));
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(20, 20, 20), 3.0));
            const QPointF B(175, 55), Q(175, 265), A(95, 265), P(175, 160), C(315, 160);
            p.drawLine(A, B);
            p.drawLine(A, Q);
            p.drawLine(B, Q);
            p.drawLine(B, C);
            p.drawLine(P, C);
            // Cuadraditos de 90° en P y Q
            p.drawRect(QRectF(P.x(), P.y() - 14, 14, 14));
            p.drawRect(QRectF(Q.x() - 14, Q.y() - 14, 14, 14));
        }

        VectorizeOptions opts;
        opts.detectRightAngles = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 400, 320), opts);
        QVERIFY(!res.shapes.isEmpty());
        int rightAngleCount = 0;
        for (const ShapeItem& s : res.shapes) {
            QVERIFY(s.kind != ShapeKind::Arc);
            if (s.kind == ShapeKind::RightAngle)
                ++rightAngleCount;
        }
        QVERIFY(rightAngleCount >= 1);
    }

    void imageVectorizerAutoDeskewsTiltedPhoto() {
        QImage img(400, 300, QImage::Format_ARGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.translate(200, 150);
            p.rotate(4.0); // Foto tomada 4° chueca
            p.setPen(QPen(Qt::black, 3.0));
            p.drawPolygon(QPolygonF{QPointF(-110, 70), QPointF(-110, -70), QPointF(110, 70)});
        }

        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 400, 300));
        QVERIFY(!res.shapes.isEmpty());
        // Comprobar que la base horizontal quedó enderezada (< 1.2° de inclinación)
        bool foundLevelBase = false;
        for (const ShapeItem& s : res.shapes) {
            for (qsizetype i = 0; i < s.vertices.size(); ++i) {
                const QPointF a = s.vertices[i];
                const QPointF b = s.vertices[(i + 1) % s.vertices.size()];
                if (std::hypot(b.x() - a.x(), b.y() - a.y()) > 120.0
                    && std::abs(b.x() - a.x()) > 100.0) {
                    const double deg =
                        std::abs(std::atan2(b.y() - a.y(), b.x() - a.x())) * 180.0 / std::numbers::pi;
                    if (deg < 1.2 || std::abs(deg - 180.0) < 1.2)
                        foundLevelBase = true;
                }
            }
        }
        QVERIFY(foundLevelBase);
    }

    void imageVectorizerSmallTriangleDoesNotBecomeCircle() {
        QImage img(240, 240, QImage::Format_ARGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::black, 3.0));
            p.drawPolygon(QPolygonF{QPointF(120, 48), QPointF(58, 178), QPointF(182, 178)});
        }
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 240, 240));
        QVERIFY(!res.shapes.isEmpty());
        for (const ShapeItem& s : res.shapes) {
            QVERIFY(s.kind != ShapeKind::Circle);
            QVERIFY(s.kind != ShapeKind::Arc);
        }
        bool hasTriangle = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Triangle)
                hasTriangle = true;
        }
        QVERIFY(hasTriangle);
    }

    void imageVectorizerDetectsDashedAltitudeAndAttachesToTriangle() {
        QImage img(420, 320, QImage::Format_ARGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::black, 3.0));
            const QPointF a(70, 260), b(210, 60), c(350, 260);
            p.drawPolygon(QPolygonF{a, b, c});

            // Altura punteada/discontinua vertical desde B hasta la base AC
            for (int y = 76; y <= 246; y += 18)
                p.drawLine(QPointF(210, y), QPointF(210, y + 9));
        }

        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 420, 320));
        QVERIFY(res.shapes.size() >= 2);
        bool hasTriangle = false;
        bool hasDashedAttached = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Triangle)
                hasTriangle = true;
            if (s.kind == ShapeKind::Line && s.linePattern == LinePattern::Dashed) {
                QVERIFY(!s.attachments.isEmpty());
                hasDashedAttached = true;
            }
        }
        QVERIFY(hasTriangle);
        QVERIFY(hasDashedAttached);
    }

    void imageVectorizerMergesOverlappingCollinearSegments() {
        QImage img(400, 300, QImage::Format_ARGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            // Dos trazos casi paralelos montados formando una sola arista gruesa/doble + un triángulo limpio
            p.setPen(QPen(Qt::black, 2.5));
            p.drawLine(QPointF(70, 240), QPointF(330, 240));
            p.drawLine(QPointF(90, 243), QPointF(315, 243));
            p.drawLine(QPointF(70, 240), QPointF(200, 60));
            p.drawLine(QPointF(330, 240), QPointF(200, 60));
        }

        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 400, 300));
        QVERIFY(!res.shapes.isEmpty());
        // No debe producir telaraña de múltiples líneas montadas
        QVERIFY(res.shapes.size() <= 2);
    }

    void imageVectorizerIgnoresProseTextAndShadedExcavationWall() {
        QImage img(400, 360, QImage::Format_ARGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(28, 28, 28)));
            p.setFont(QFont(QStringLiteral("Sans"), 9));
            p.drawText(QRect(20, 14, 360, 16), Qt::AlignLeft,
                       QStringLiteral("15. En la figura se muestra una excavacion para un"));
            p.drawText(QRect(36, 31, 344, 16), Qt::AlignLeft,
                       QStringLiteral("estudio de suelo, un maestro de obra sugiere que"));
            p.drawText(QRect(36, 48, 344, 16), Qt::AlignLeft,
                       QStringLiteral("en la excavacion el tramo AC debe coincidir con la"));
            p.drawText(QRect(36, 65, 344, 16), Qt::AlignLeft,
                       QStringLiteral("longitud BD. Calcule el angulo entre BD y AB."));

            // Muro grueso sombreado/achurado tocando los vértices exteriores A, B y C
            const QPointF A(88, 118), B(205, 274), C(314, 118), D(148, 118);
            p.setPen(QPen(QColor(45, 45, 45), 22.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(QPolygonF{QPointF(74, 118), QPointF(68, 278), QPointF(205, 290), QPointF(332, 274), QPointF(328, 118)});

            // Limpiar interior del hueco para que el triángulo principal se apoye en el borde interno
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawPolygon(QPolygonF{A, B, C});

            // Triángulo limpio + ceviana BD + letritas cerca de vértices
            p.setPen(QPen(Qt::black, 2.8));
            p.setBrush(Qt::NoBrush);
            p.drawPolygon(QPolygonF{A, B, C});
            p.drawLine(B, D);
            p.drawText(QPointF(84, 112), QStringLiteral("A"));
            p.drawText(QPointF(142, 112), QStringLiteral("D"));
            p.drawText(QPointF(308, 112), QStringLiteral("C"));
            p.drawText(QPointF(192, 286), QStringLiteral("B"));
            p.drawText(QPointF(108, 134), QStringLiteral("3x"));
            p.drawText(QPointF(274, 134), QStringLiteral("4x"));

            // Opciones abajo
            p.drawText(QPointF(50, 326), QStringLiteral("A) 20°      B) 18°      C) 16°"));
            p.drawText(QPointF(50, 344), QStringLiteral("D) 15°      E) 24°"));
        }

        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 400, 360));
        QVERIFY(!res.shapes.isEmpty());
        QVERIFY(res.shapes.size() <= 4);
        bool hasTriangle = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Triangle)
                hasTriangle = true;
            QVERIFY(s.linePattern == LinePattern::Solid);
            for (const QPointF& v : s.vertices) {
                QVERIFY2(v.y() >= 85.0 && v.y() <= 300.0,
                         qPrintable(QString("Stray vertex outside geometry zone at y=%1").arg(v.y())));
            }
        }
        QVERIFY(hasTriangle);
    }

    void imageVectorizerPreservesBoldVerticesAndMidpointDots() {
        QImage img(548, 373, QImage::Format_ARGB32);
        img.fill(QColor(218, 214, 210));
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(35, 35, 35)));
            p.setFont(QFont(QStringLiteral("Sans"), 10, QFont::DemiBold));
            p.drawText(QRect(42, 46, 460, 20), Qt::AlignLeft,
                       QStringLiteral("1. En la figura mostrada, si AB = BC; BP = 4 y PQ ="));
            p.drawText(QRect(58, 66, 300, 20), Qt::AlignLeft,
                       QStringLiteral("3, calcular PC."));
            // Subrayados de texto superior
            p.setPen(QPen(QColor(45, 45, 45), 1.4));
            p.drawLine(QPointF(212, 66), QPointF(232, 66));
            p.drawLine(QPointF(252, 66), QPointF(272, 66));

            const QPointF A(131, 312), Q(223, 312), B(223, 156), P(223, 241), C(364, 241);
            p.setPen(QPen(QColor(20, 20, 20), 2.8));
            p.drawLine(A, B);
            p.drawLine(A, Q);
            p.drawLine(B, Q);
            p.drawLine(B, C);
            p.drawLine(P, C);

            // Cuadraditos de 90° en P y Q
            p.drawRect(QRectF(P.x(), P.y() - 14, 14, 14));
            p.drawRect(QRectF(Q.x() - 14, Q.y() - 14, 14, 14));

            // Bolitas de lápiz sobre puntos medios de AB y BC
            p.setBrush(QColor(25, 25, 25));
            p.drawEllipse((A + B) * 0.5, 4.5, 4.5);
            p.drawEllipse((B + C) * 0.5, 4.5, 4.5);

            // Anotación numérica junto a BP y PC + letras en negrita pegadas a los vértices
            p.setBrush(Qt::NoBrush);
            p.setFont(QFont(QStringLiteral("Sans"), 13, QFont::Black));
            p.drawText(QPointF(215, 148), QStringLiteral("B"));
            p.drawText(QPointF(228, 260), QStringLiteral("P"));
            p.drawText(QPointF(217, 336), QStringLiteral("Q"));
            p.drawText(QPointF(110, 326), QStringLiteral("A"));
            p.drawText(QPointF(372, 248), QStringLiteral("C"));
            p.setFont(QFont(QStringLiteral("Sans"), 11, QFont::Normal));
            p.drawText(QPointF(229, 200), QStringLiteral("4"));
            p.drawText(QPointF(229, 286), QStringLiteral("3"));
            p.drawText(QPointF(285, 264), QStringLiteral("7"));
        }

        const VectorizeResult resDef = vectorizeGeometryFromImage(img, QRectF(0, 0, 548, 373));
        QVERIFY(!resDef.shapes.isEmpty());
        QVERIFY(resDef.shapes.size() <= 5);
        bool hasTriangle = false;
        for (const ShapeItem& s : resDef.shapes) {
            QVERIFY(s.kind != ShapeKind::Arc);
            QVERIFY(s.kind != ShapeKind::Circle);
            if (s.kind == ShapeKind::Triangle)
                hasTriangle = true;
            for (const QPointF& v : s.vertices)
                QVERIFY2(v.y() >= 130.0, qPrintable(QString("Stray underline vertex at y=%1").arg(v.y())));
        }
        QVERIFY(hasTriangle);

        VectorizeOptions raOpts;
        raOpts.detectRightAngles = true;
        const VectorizeResult resRa = vectorizeGeometryFromImage(img, QRectF(0, 0, 548, 373), raOpts);
        int rightAngleCount = 0;
        for (const ShapeItem& s : resRa.shapes) {
            if (s.kind == ShapeKind::RightAngle)
                ++rightAngleCount;
        }
        QVERIFY(rightAngleCount >= 1);
    }

    void updateManagerTrustedUpdateUrlHardening() {
        // Trusted URLs: official repo paths on port 443 / default and GitHub release asset hosts.
        QVERIFY(isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://github.com/Yorditry2/Finily/releases/tag/v0.2.1"))));
        QVERIFY(isTrustedUpdateUrl(QUrl(QStringLiteral(
            "https://github.com:443/Yorditry2/Finily/releases/latest/download/update-manifest.json"))));
        QVERIFY(isTrustedUpdateUrl(QUrl(QStringLiteral(
            "https://objects.githubusercontent.com/github-production-release-asset/1/Finily.exe"))));
        QVERIFY(isTrustedUpdateUrl(QUrl(QStringLiteral(
            "https://release-assets.githubusercontent.com/github-production-release-asset/1/Finily.exe"))));
        QVERIFY(isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://github-releases.githubusercontent.com/1/Finily.exe"))));

        // Reject userinfo, non-443 ports, wrong repo paths, traversal, untrusted hosts, HTTP.
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://evil@github.com/Yorditry2/Finily/releases/tag/v0.2.1"))));
        QVERIFY(!isTrustedUpdateUrl(QUrl(QStringLiteral(
            "https://user:pass@objects.githubusercontent.com/release/Finily.exe"))));
        QVERIFY(!isTrustedUpdateUrl(QUrl(QStringLiteral(
            "https://github.com:8443/Yorditry2/Finily/releases/tag/v0.2.1"))));
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://objects.githubusercontent.com:8080/Finily.exe"))));
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://github.com/OtherOwner/Finily/releases/tag/v0.2.1"))));
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://github.com/Yorditry2/OtherRepo/releases/tag/v0.2.1"))));
        QVERIFY(!isTrustedUpdateUrl(QUrl(QStringLiteral(
            "https://github.com/Yorditry2/Finily/../../OtherOwner/Evil/releases/tag/v1"))));
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://github.com/Yorditry2/Finily"))));
        QVERIFY(!isTrustedUpdateUrl(QUrl(QStringLiteral(
            "https://raw.githubusercontent.com/Yorditry2/Finily/main/Finily.exe"))));
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://gist.githubusercontent.com/evil/123/raw/Finily.exe"))));
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("https://evil.github.com/Yorditry2/Finily/releases/tag/v0.2.1"))));
        QVERIFY(!isTrustedUpdateUrl(
            QUrl(QStringLiteral("http://github.com/Yorditry2/Finily/releases/tag/v0.2.1"))));
    }

    void updateManagerSafeInstallerAssetNameRejectsTraversal() {
        QVERIFY(isSafeInstallerAssetName(QStringLiteral("Finily-Setup-x64.exe")));
        QVERIFY(isSafeInstallerAssetName(QStringLiteral("Finily_0.2.1.msi")));

        QVERIFY(!isSafeInstallerAssetName(QString()));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("   ")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral(" Finily-Setup-x64.exe")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("Finily-Setup-x64.exe ")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral(".")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("..")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("../Finily-Setup-x64.exe")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("..\\Finily-Setup-x64.exe")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("sub/Finily-Setup-x64.exe")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("sub\\Finily-Setup-x64.exe")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("/tmp/Finily-Setup-x64.exe")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("C:Finily-Setup-x64.exe")));
        QVERIFY(!isSafeInstallerAssetName(QStringLiteral("Finily\nSetup.exe")));
    }

    void updateSemverPrereleaseAndBuildOrdering() {
        // Prerelease numeric vs numeric compares numerically, not lexicographically.
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0-alpha.10"), QStringLiteral("0.2.0-alpha.2")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0-alpha.2"), QStringLiteral("0.2.0-alpha.10")));

        // Numeric prerelease identifier has lower precedence than non-numeric.
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0-alpha.beta"), QStringLiteral("0.2.0-alpha.1")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0-alpha.1"), QStringLiteral("0.2.0-alpha.beta")));

        // Longer prerelease with matching prefix is higher, and normal release > prerelease.
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0-alpha.1"), QStringLiteral("0.2.0-alpha")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0-alpha"), QStringLiteral("0.2.0-alpha.1")));
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0-beta"), QStringLiteral("0.2.0-alpha.99")));
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0-rc.1"), QStringLiteral("0.2.0-beta.2")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0-rc.1"), QStringLiteral("0.2.0")));

        // Build metadata (+build) must be ignored in SemVer precedence comparisons.
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0+build.2"), QStringLiteral("0.2.0+build.1")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0+build.1"), QStringLiteral("0.2.0+build.2")));
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0+20261125"), QStringLiteral("0.2.0")));
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0+build.1"),
                               QStringLiteral("0.2.0-rc.1+build.99")));
        QVERIFY(isNewerVersion(QStringLiteral("0.2.0-beta+build.1"),
                               QStringLiteral("0.2.0-alpha+build.99")));
        QVERIFY(isNewerVersion(QStringLiteral("0.2.1-alpha+1"), QStringLiteral("0.2.0+999")));

        // Malformed empty prerelease is rejected.
        QVERIFY(!isNewerVersion(QStringLiteral("0.2.0-"), QStringLiteral("0.1.9")));
    }
};

QTEST_MAIN(TestUpdates)
#include "test_updates.moc"
