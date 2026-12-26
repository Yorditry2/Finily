#pragma once
#include "core/Utils.h"

#include <QStringList>
#include <QVariantMap>

#include <algorithm>

namespace finily {
// Lo que más se usa. `key` guarda los últimos usados y `key`+"Count" cuántas veces se usó cada uno.
inline int useCount(const QVariantMap& counts, const QString& id) {
    return counts.value(id).toInt();
}

inline QVariantMap useCounts(const QString& key) {
    return readAppSetting(key + QStringLiteral("Count")).toMap();
}

// Suma un uso. Al llegar a 100 se parte todo a la mitad: así una costumbre nueva puede alcanzar a la vieja.
inline QVariantMap countUse(const QString& key, const QString& id) {
    QVariantMap counts = useCounts(key);
    counts.insert(id, useCount(counts, id) + 1);
    if (useCount(counts, id) >= 100) {
        QVariantMap half;
        for (auto it = counts.cbegin(); it != counts.cend(); ++it)
            if (it.value().toInt() >= 2)
                half.insert(it.key(), it.value().toInt() / 2);
        counts = half;
    }
    writeAppSetting(key + QStringLiteral("Count"), counts);
    return counts;
}

inline void recordUse(const QString& key, const QString& id, int keep) {
    QStringList recents = readAppSetting(key).toStringList();
    recents.removeAll(id);
    recents.prepend(id);
    writeAppSetting(key, QStringList(recents.mid(0, keep)));
    countUse(key, id);
}

// Hasta `n`: primero lo último usado (la mitad) y después lo que más se usa, sin repetir.
inline QStringList frequentItems(const QString& key, int n) {
    const QStringList recents = readAppSetting(key).toStringList();
    const QVariantMap counts = useCounts(key);
    QStringList out = recents.mid(0, (n + 1) / 2);
    QStringList rest = recents.mid((n + 1) / 2);
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        if (!recents.contains(it.key()))
            rest.append(it.key());
    std::stable_sort(rest.begin(), rest.end(), [&](const QString& a, const QString& b) {
        return useCount(counts, a) > useCount(counts, b);
    });
    return out + rest.mid(0, std::max<qsizetype>(0, n - out.size()));
}
} // namespace finily
