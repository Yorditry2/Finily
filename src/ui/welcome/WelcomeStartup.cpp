#include "WelcomeStartup.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"

#include <QDirIterator>

namespace finily::welcome {

bool consumeFirstLaunch() {
    const QString key = QStringLiteral("welcome/seen");
    if (readAppSetting(key, false).toBool())
        return false;

    // A library lookup is only needed on the first run without existing settings.
    bool existing = !appSettings()->allKeys().isEmpty() || LibraryStore::hasRecoverableDraft();
    if (!existing) {
        for (const QString& directory : LibraryStore::libraryDirectories()) {
            QDirIterator books(directory, {QStringLiteral("*.finily")},
                               QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            if (books.hasNext()) {
                existing = true;
                break;
            }
        }
    }
    writeAppSetting(key, true);
    return !existing;
}

} // namespace finily::welcome
