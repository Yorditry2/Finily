#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

class QTemporaryDir;
class QWidget;

namespace finily {

// Lo que cada quien arma con sus imágenes: paquetes de stickers y secciones de Imágenes. Cada uno es una carpeta.
enum class PackKind { Stickers, Images };

struct MediaPack {
    QString name;
    QStringList files; // rutas completas
};

QString packsRoot(PackKind kind);
QVector<MediaPack> loadMediaPacks(PackKind kind);
bool mediaPackExists(PackKind kind, const QString& name);
QString cleanPackName(const QString& text); // sin lo que no puede ir en el nombre de una carpeta

// Deja la carpeta `name` con exactamente esas imágenes: copia las nuevas y manda a la papelera las que ya no están.
// `before` es su nombre anterior, vacío si es nueva. Las que vienen de fuera no se tocan.
bool saveMediaPack(PackKind kind, const QString& before, const QString& name, const QStringList& files);
void removeMediaPack(PackKind kind, const QString& name);
void removePackFile(const QString& path);

// Pregunta por archivos; los stickers admiten también paquetes de WhatsApp.
QStringList askPackFiles(QWidget* parent, PackKind kind);
// Las imágenes que hay en lo elegido. Los paquetes se abren en `unpacked` y dan nombre si `name` está vacío.
QStringList packImages(const QStringList& picked, const QTemporaryDir& unpacked, QString* name = nullptr);

} // namespace finily
