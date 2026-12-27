#include "core/Types.h"
#include "engine/UpdateManager.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPolygonF>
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
            "\"android\":{"
            "\"asset\":\"Finily.apk\","
            "\"url\":\"https://github.com/Yorditry2/Finily/releases/download/v0.2.1/Finily.apk\","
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

        const auto tablet = parseUpdateManifest(validJson, "android");
        QVERIFY(tablet.has_value());
        QCOMPARE(tablet->installerAsset, QStringLiteral("Finily.apk"));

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
