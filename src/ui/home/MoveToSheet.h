#pragma once

#include "engine/LibraryStore.h"
#include "ui/home/GlassSheet.h"

#include <QHash>
#include <QImage>
#include <QStringList>
#include <QVector>

class QLineEdit;
class QScrollArea;

namespace finily {

class FormGroup;
class MoveGrid;

// «Mover»: eliges la carpeta viéndola, con sus hojas asomando. Un toque y listo.
class MoveToSheet : public GlassSheet {
    Q_OBJECT

public:
    struct Request {
        int count = 1;
        QString currentRel;      // carpeta donde ya está todo (no se ofrece)
        bool insideFolder = false; // algo está en una carpeta: se puede sacar
        QStringList movingFolders; // ni a sí mismas ni a lo que tienen dentro
    };

    explicit MoveToSheet(QWidget* parent = nullptr);
    void openMove(const Request& request, const QVector<FolderMeta>& folders,
                  const QHash<QString, QVector<QImage>>& sheets, const HomePalette& pal, bool dark);

signals:
    void moveSubmitted(const QString& targetRelativePath);
    void newFolderRequested(); // crear una y mover ahí

protected:
    void onConfirmed() override {}

private:
    void submit(const QString& rel);

    QLineEdit* m_search = nullptr; // solo si hay muchas carpetas
    QScrollArea* m_scroll = nullptr;
    MoveGrid* m_grid = nullptr;
    FormGroup* m_out = nullptr;
};

} // namespace finily
