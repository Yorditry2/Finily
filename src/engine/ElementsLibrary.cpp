#include "engine/ElementsLibrary.h"

#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/GeometryEngine.h"
#include "engine/PageLayers.h"
#include "engine/StickerLibrary.h"
#include "engine/StoreCatalog.h"

#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>

namespace finily::elements {

namespace {

constexpr int kImageSide = 2048;  // de sobra para una hoja ampliada
constexpr int kVectorSide = 1024; // un SVG no tiene tamaño propio

const QStringList& imageFilters() {
    static const QStringList kFilters = {QStringLiteral("*.webp"), QStringLiteral("*.gif"), QStringLiteral("*.png"),
                                         QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.bmp"),
                                         QStringLiteral("*.svg")};
    return kFilters;
}

QString dataPath(const QString& name) {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QLatin1Char('/') + name;
}

QString rootPath() {
    return dataPath(QStringLiteral("elementos"));
}

QString removedPath() {
    return dataPath(QStringLiteral("elementos-quitados"));
}

bool inside(const QString& path) {
    return QDir::cleanPath(path).startsWith(rootPath() + QLatin1Char('/'));
}

bool isRootOrInside(const QString& path) {
    return QDir::cleanPath(path) == rootPath() || inside(path);
}

QString fold(const QString& text) {
    QString out;
    const QString split = text.toLower().normalized(QString::NormalizationForm_D);
    for (const QChar c : split)
        if (c.category() != QChar::Mark_NonSpacing)
            out.append(c);
    return out;
}

// Sin lo que no puede ir en el nombre de un archivo.
QString cleanName(const QString& text) {
    static const QRegularExpression kBad(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])"));
    static const QRegularExpression kDots(QStringLiteral(R"(^[. ]+|[. ]+$)"));
    QString name = text;
    return name.remove(kBad).simplified().left(40).remove(kDots);
}

QString freePath(const QString& folder, const QString& base, const QString& suffix = {}) {
    const QString tail = suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix;
    const QString start = folder + QLatin1Char('/') + base;
    QString path = start + tail;
    for (int i = 2; QFileInfo::exists(path); ++i)
        path = start + QLatin1Char(' ') + QString::number(i) + tail;
    return path;
}

void discard(const QString& path) {
    if (!QFile::moveToTrash(path)) {
        if (QFileInfo(path).isDir())
            QDir(path).removeRecursively();
        else
            QFile::remove(path);
    }
}

bool writeDrawing(const QString& path, const PageData& items) {
    bool valid = true;
    const QByteArray bytes = QJsonDocument(serializePage(items, valid)).toJson(QJsonDocument::Compact);
    QSaveFile file(path);
    return valid && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

// Una imagen enorme se achica; lo que se mueve o ya es pequeño se copia igual.
bool addImage(const QString& src, const QString& folder) {
    const QFileInfo info(src);
    QImageReader reader(src);
    if (!reader.canRead())
        return false;
    const QString suffix = info.suffix().toLower();
    const QSize size = reader.size();
    const bool vector = suffix == QLatin1String("svg");
    const QString base = cleanName(info.completeBaseName());
    const QString name = base.isEmpty() ? QStringLiteral("Imagen") : base;
    if (reader.imageCount() <= 1
        && (vector || suffix == QLatin1String("bmp") || std::max(size.width(), size.height()) > kImageSide)) {
        const int side = vector ? kVectorSide : kImageSide;
        reader.setAutoTransform(true);
        if (vector || std::max(size.width(), size.height()) > side)
            reader.setScaledSize(size.scaled(side, side, Qt::KeepAspectRatio));
        const QImage image = reader.read();
        const bool photo = suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg");
        return !image.isNull()
            && image.save(freePath(folder, name, photo ? QStringLiteral("jpg") : QStringLiteral("png")), nullptr, photo ? 90 : -1);
    }
    return QFile::copy(src, freePath(folder, name, suffix));
}

// Los paquetes de WhatsApp (.wastickers, .enc) son archivos ZIP.
bool unzip(const QString& src, const QString& folder) {
#ifdef Q_OS_WIN
    const QVector<QPair<QString, QStringList>> extractors = {
        {QStringLiteral("tar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), folder}},
    };
#else
    // El tar de GNU no abre ZIP: primero unzip y luego bsdtar.
    const QVector<QPair<QString, QStringList>> extractors = {
        {QStringLiteral("unzip"), {QStringLiteral("-o"), QStringLiteral("-q"), src, QStringLiteral("-d"), folder}},
        {QStringLiteral("bsdtar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), folder}},
        {QStringLiteral("tar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), folder}},
    };
#endif
    for (const auto& [program, args] : extractors) {
        QProcess proc;
#ifdef Q_OS_WIN
        proc.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* cpArgs) {
            cpArgs->flags |= 0x08000000; // CREATE_NO_WINDOW
        });
#endif
        proc.start(program, args);
        if (proc.waitForStarted(5000) && proc.waitForFinished(30000)
            && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0)
            return true;
    }
    return false;
}

bool addTo(const QString& base, const QVector<Offered>& pieces) {
    QDateTime when = QDateTime::currentDateTime();
    bool ok = !pieces.isEmpty();
    for (const Offered& piece : pieces) {
        const QString path = base + QLatin1Char('/') + piece.target;
        if (QFileInfo::exists(path))
            continue; // ya lo tenía
        if (!QDir().mkpath(QFileInfo(path).path()))
            return false;
        if (!piece.image.isEmpty()) {
            ok = QFile::copy(piece.image, path) && ok;
            QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
            continue;
        }
        ok = writeDrawing(path, piece.drawing) && ok;
        // En el orden en que los puso su autor.
        when = when.addSecs(-1);
        if (QFile file(path); file.open(QIODevice::ReadWrite))
            file.setFileTime(when, QFileDevice::FileModificationTime);
    }
    return ok;
}

// «Ejercicio» dentro de su marco: los sellos de antes, que eran solo un texto y un color.
PageData framedWord(const QString& text, const QColor& color) {
    PageData page;
    TextItem word;
    word.id = freshId();
    word.groupId = freshId();
    word.text = text;
    word.color = color;
    word.fontSize = 26.0;
    word.bold = true;
    word.bounds = textBounds(word);
    ShapeItem frame;
    frame.id = freshId();
    frame.groupId = word.groupId;
    frame.kind = ShapeKind::Rectangle;
    frame.fromShapeTool = true;
    frame.color = color;
    frame.size = 2.4;
    const QRectF box = word.bounds.adjusted(-14.0, -7.0, 14.0, 7.0);
    frame.vertices = {box.topLeft(), box.bottomRight()};
    frame.bounds = computeShapeBounds(frame);
    page.texts = {word};
    page.shapes = {frame};
    return page;
}

// Lo de las versiones con Fórmulas, Pegatinas y Sellos.
void gatherOld(const QString& base) {
    for (const QString& old : {QStringLiteral("sticker-packs"), QStringLiteral("image-sections")}) {
        const QDir from(dataPath(old));
        for (const QString& name : from.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            QDir().rename(from.filePath(name), freePath(base, name));
        QDir().rmdir(from.path());
    }
    const QDir seals(dataPath(QStringLiteral("sellos")));
    for (const QString& name : seals.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile::rename(seals.filePath(name), freePath(base, QStringLiteral("Dibujo"), QStringLiteral("json")));
        QFile::remove(seals.filePath(QFileInfo(name).completeBaseName() + QStringLiteral(".png")));
    }
    QDir().rmdir(seals.path());
    const QString kWords = QStringLiteral("elements/mySeals"); // «#color|texto»
    for (const QString& word : readAppSetting(kWords).toStringList()) {
        const QString text = word.section(QLatin1Char('|'), 1), name = cleanName(text);
        if (!text.isEmpty())
            writeDrawing(freePath(base, name.isEmpty() ? QStringLiteral("Dibujo") : name, QStringLiteral("json")),
                         framedWord(text, QColor(word.section(QLatin1Char('|'), 0, 0))));
    }
    for (const InstalledStorePack& pack : StoreCatalog::loadInstalledPacks()) {
        QFile file(StoreCatalog::drawingsDir() + QLatin1Char('/') + pack.fileName);
        if (pack.kind == StorePackKind::Drawings && isSafeStoreAssetName(pack.fileName) && file.open(QIODevice::ReadOnly))
            addTo(base, offeredDrawings(file.readAll(), folderNameFor(pack.courseId, pack.id)));
    }
    for (const char* key : {"elements/mySeals", "elements/lastTab", "elements/tab", "elements/sealStyle", "editor/recentImages",
                            "formulas/recents"})
        removeAppSetting(QLatin1String(key));
}

QString firstItem(const QString& folder, int depth) {
    const Folder in = list(folder);
    if (!in.items.isEmpty())
        return in.items.first();
    for (const QString& sub : in.folders)
        if (depth > 0)
            if (const QString found = firstItem(sub, depth - 1); !found.isEmpty())
                return found;
    return {};
}

double luminance(const QColor& c) {
    return 0.299 * c.redF() + 0.587 * c.greenF() + 0.114 * c.blueF();
}

} // namespace

QString root() {
    const QString path = rootPath();
    if (QFileInfo::exists(path))
        return path;
    // Aparte y al final se renombra: si se corta a medias, la próxima vez sigue.
    const QString draft = path + QStringLiteral(".nuevo");
    QDir().mkpath(draft);
    for (const Included& pack : included())
        addTo(draft, offeredImages(pack));
    gatherOld(draft);
    QDir().rename(draft, path);
    return path;
}

Folder list(const QString& folder) {
    Folder out;
    if (!isRootOrInside(folder))
        return out;
    const QDir dir(folder);
    QCollator order;
    order.setNumericMode(true);
    order.setCaseSensitivity(Qt::CaseInsensitive);
    const auto byName = [&](const QFileInfo& a, const QFileInfo& b) { return order.compare(a.fileName(), b.fileName()) < 0; };
    const auto take = [](QStringList& into, const QFileInfoList& found) {
        for (const QFileInfo& info : found)
            into.append(info.filePath());
    };
    QFileInfoList found = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    std::sort(found.begin(), found.end(), byName);
    take(out.folders, found);
    found = dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files);
    std::sort(found.begin(), found.end(), [&](const QFileInfo& a, const QFileInfo& b) {
        const QDateTime ta = a.lastModified(), tb = b.lastModified();
        return ta != tb ? ta > tb : byName(a, b);
    });
    take(out.items, found);
    found = dir.entryInfoList(imageFilters(), QDir::Files);
    std::sort(found.begin(), found.end(), byName);
    take(out.items, found);
    return out;
}

QString cover(const QString& folder) {
    return firstItem(folder, 3);
}

Folder find(const QString& query) {
    const QString key = fold(query.trimmed());
    Folder out;
    if (key.isEmpty())
        return out;
    const auto walk = [&](const auto& self, const QString& folder, bool all) -> void {
        const Folder in = list(folder);
        for (const QString& item : in.items)
            if (all || fold(title(item)).contains(key))
                out.items.append(item);
        for (const QString& sub : in.folders) {
            const bool match = fold(title(sub)).contains(key);
            if (match)
                out.folders.append(sub);
            self(self, sub, all || match);
        }
    };
    walk(walk, root(), false);
    return out;
}

QString title(const QString& path) {
    const QFileInfo info(path);
    if (info.isDir())
        return info.fileName();
    static const QRegularExpression kNumber(QStringLiteral(R"(^\d+-(?=\D))")); // «01-rosas»
    QString name = info.completeBaseName();
    if (kNumber.match(name).hasMatch()) {
        name.remove(kNumber).replace(QLatin1Char('-'), QLatin1Char(' '));
        name[0] = name.at(0).toUpper();
    }
    return name;
}

bool isDrawing(const QString& path) {
    return path.endsWith(QLatin1String(".json"));
}

bool isFolder(const QString& path) {
    return isRootOrInside(path) && QFileInfo(path).isDir();
}

QString createFolder(const QString& parent, const QString& name) {
    const QString clean = cleanName(name);
    if (clean.isEmpty() || !isFolder(parent))
        return {};
    // En Windows «Clase» y «clase» son la misma carpeta.
    if (QDir(parent).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).contains(clean, Qt::CaseInsensitive))
        return {};
    const QString path = parent + QLatin1Char('/') + clean;
    return QDir().mkdir(path) ? path : QString();
}

QString rename(const QString& path, const QString& name) {
    const QString clean = cleanName(name);
    const QFileInfo info(path);
    if (clean.isEmpty() || !inside(path) || !info.exists())
        return {};
    const QString file = info.isDir() ? clean : clean + QLatin1Char('.') + info.suffix();
    if (file == info.fileName())
        return path;
    const bool sameLetters = file.compare(info.fileName(), Qt::CaseInsensitive) == 0;
    if (!sameLetters && QDir(info.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).contains(file, Qt::CaseInsensitive))
        return {};
    const QString to = info.path() + QLatin1Char('/') + file;
    return QDir().rename(path, to) ? to : QString();
}

bool canMoveInto(const QStringList& paths, const QString& folder) {
    return isFolder(folder) && std::none_of(paths.cbegin(), paths.cend(), [&](const QString& path) {
        return folder == path || folder.startsWith(path + QLatin1Char('/'));
    });
}

QStringList move(const QStringList& paths, const QString& folder) {
    QStringList out;
    if (!canMoveInto(paths, folder))
        return out;
    for (const QString& path : paths) {
        const QFileInfo info(path);
        if (!inside(path) || !info.exists())
            continue;
        if (info.path() == folder) {
            out.append(path); // ya estaba ahí
            continue;
        }
        const QString to = info.isDir() ? freePath(folder, info.fileName()) : freePath(folder, info.completeBaseName(), info.suffix());
        if (QDir().rename(path, to))
            out.append(to);
    }
    return out;
}

Removed remove(const QStringList& paths) {
    Removed out;
    const QString place = removedPath();
    for (const QFileInfo& old : QDir(place).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot))
        discard(old.filePath()); // lo anterior, a la papelera
    QDir().mkpath(place);
    for (const QString& path : paths) {
        const QFileInfo info(path);
        if (!inside(path) || !info.exists())
            continue;
        const QString to = info.isDir() ? freePath(place, info.fileName()) : freePath(place, info.completeBaseName(), info.suffix());
        if (QDir().rename(path, to))
            out.append({to, path});
    }
    return out;
}

void restore(const Removed& removed) {
    for (const auto& [now, before] : removed) {
        const QFileInfo info(before);
        if (QFileInfo::exists(now) && QDir().mkpath(info.path()))
            QDir().rename(now, info.exists() ? freePath(info.path(), info.completeBaseName(), info.suffix()) : before);
    }
}

QString saveDrawing(const QString& folder, const QString& name, const PageData& items) {
    if (!isFolder(folder))
        return {};
    const QString clean = cleanName(name);
    const QString path = freePath(folder, clean.isEmpty() ? QStringLiteral("Dibujo") : clean, QStringLiteral("json"));
    return writeDrawing(path, items) ? path : QString();
}

std::optional<PageData> loadDrawing(const QString& path) {
    QFile file(path);
    if (!inside(path) || !isDrawing(path) || !file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return std::nullopt;
    return deserializePage(document.object());
}

void adaptInks(PageData& items, const QColor& background) {
    const double under = luminance(background);
    const QColor visible = under < 0.5 ? QColor("#F4F4F5") : QColor("#18181B");
    const auto fix = [&](auto& list) {
        for (auto& item : list)
            if (std::abs(luminance(item.color) - under) < 0.12) {
                const int alpha = item.color.alpha();
                item.color = visible;
                item.color.setAlpha(alpha);
            }
    };
    fix(items.strokes);
    fix(items.shapes);
    fix(items.texts);
}

QImage renderDrawing(const PageData& items, int maxSide, bool lightBackground) {
    const QVector<LayerSlice> slices = pageSlices(items);
    if (slices.isEmpty() || slices.first().isEmpty())
        return {};
    const QRectF area = slices.first().bounds();
    const double scale = maxSide / std::max({1.0, area.width(), area.height()});
    QImage image((area.size() * scale).toSize().expandedTo({1, 1}), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    p.scale(scale, scale);
    p.translate(-area.topLeft());
    slices.first().draw(p, lightBackground);
    return image;
}

int addImages(const QString& folder, const QStringList& files) {
    if (!isFolder(folder))
        return 0;
    int added = 0;
    for (const QString& src : files) {
        const QFileInfo info(src);
        if (QDir::match(imageFilters(), info.fileName())) {
            added += addImage(src, folder);
            continue;
        }
        const QTemporaryDir opened;
        if (!QDir::match(QStringLiteral("*.wastickers;*.enc;*.zip"), info.fileName()) || !opened.isValid()
            || !unzip(src, opened.path()))
            continue;
        QStringList found;
        for (QDirIterator it(opened.path(), imageFilters(), QDir::Files, QDirIterator::Subdirectories); it.hasNext();)
            found.append(it.next());
        found.sort();
        if (found.isEmpty())
            continue;
        // WhatsApp les pone «STK_PK-…», que no le dice nada a nadie.
        const bool named = !info.completeBaseName().startsWith(QLatin1String("STK_PK-"));
        const QString name = named ? cleanName(info.completeBaseName()) : QString();
        const QString into = freePath(folder, name.isEmpty() ? QStringLiteral("Pegatinas") : name);
        if (!QDir().mkpath(into))
            continue;
        for (const QString& image : std::as_const(found))
            added += addImage(image, into);
    }
    return added;
}

const QVector<Included>& included() {
    static const QVector<Included> packs = [] {
        QVector<Included> out = {{QStringLiteral("jardin"), QStringLiteral("Jardín"), {}},
                                 {QStringLiteral("papeleria"), QStringLiteral("Papelería"), {}}};
        for (Included& pack : out) {
            const QString path = QStringLiteral(":/resources/pegatinas/") + pack.id + QLatin1Char('/');
            for (const QString& file : QDir(path).entryList(QDir::Files, QDir::Name))
                pack.files.append(path + file);
        }
        return out;
    }();
    return packs;
}

QVector<Offered> offeredImages(const Included& pack) {
    QVector<Offered> out;
    for (const QString& file : pack.files)
        out.append({pack.name + QLatin1Char('/') + QFileInfo(file).fileName(), {}, file, {}});
    return out;
}

QVector<Offered> offeredDrawings(const QByteArray& json, const QString& folderName) {
    QVector<Offered> out;
    const QString name = cleanName(folderName);
    if (name.isEmpty())
        return out;
    const ThemeConfig light = getThemeConfig(ThemeId::PaperLight);
    for (const StickerTemplate& drawing : stickersFromJson(json)) {
        const InstantiatedSticker inst = instantiateSticker(drawing, {}, light);
        Offered piece;
        piece.drawing.shapes = inst.shapes;
        piece.drawing.strokes = inst.strokes;
        piece.drawing.texts = inst.texts;
        piece.topic = cleanName(drawing.category);
        const QString title = cleanName(drawing.title);
        piece.target = name + QLatin1Char('/') + (piece.topic.isEmpty() ? QString() : piece.topic + QLatin1Char('/'))
            + (title.isEmpty() ? QStringLiteral("Dibujo") : title) + QStringLiteral(".json");
        out.append(piece);
    }
    return out;
}

bool has(const Offered& piece) {
    return QFileInfo::exists(root() + QLatin1Char('/') + piece.target);
}

bool add(const QVector<Offered>& pieces) {
    return addTo(root(), pieces);
}

QString folderNameFor(const QString& courseId, const QString& packName) {
    static const QHash<QString, QString> kCourses = {
        {QStringLiteral("algebra"), QStringLiteral("Álgebra")},
        {QStringLiteral("aritmetica"), QStringLiteral("Aritmética")},
        {QStringLiteral("geometria"), QStringLiteral("Geometría")},
        {QStringLiteral("trigonometria"), QStringLiteral("Trigonometría")},
        {QStringLiteral("fisica"), QStringLiteral("Física")},
        {QStringLiteral("quimica"), QStringLiteral("Química")},
        {QStringLiteral("biologia"), QStringLiteral("Biología")},
        {QStringLiteral("analitica"), QStringLiteral("Geometría analítica")},
        {QStringLiteral("estadistica"), QStringLiteral("Estadística")},
        {QStringLiteral("razonamiento"), QStringLiteral("Razonamiento matemático")},
        {QStringLiteral("calculo"), QStringLiteral("Cálculo")},
        {QStringLiteral("economia"), QStringLiteral("Economía")},
    };
    return kCourses.value(courseId, cleanName(packName));
}

bool hasFolder(const QString& name) {
    return !name.isEmpty() && QFileInfo(root() + QLatin1Char('/') + name).isDir();
}

} // namespace finily::elements
