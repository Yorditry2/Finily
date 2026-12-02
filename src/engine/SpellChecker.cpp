#include "SpellChecker.h"

#include "HandwritingOcrEngine.h"
#include "core/Utils.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QVector>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace finily {
namespace {

constexpr int kMaxDelete1Bucket = 6;
constexpr uint32_t kMinSplitWordFreq = 500;
constexpr uint32_t kMinOcrAutoEditFreq = 1000;
// Una palabra válida pero rara se cambia por su vecina con una letra que a mano se
// confunde a menudo (hala→hola) solo si la vecina es mucho más frecuente.
constexpr uint32_t kConfusableFreqRatio = 100;
constexpr uint32_t kMinConfusableTargetFreq = 20000;
constexpr uint32_t kMaxCommonStopwordFreqForBothKnownSplit = 15000;

QMutex& personalDictMutex() {
    static QMutex mutex;
    return mutex;
}

QString encodeWordKey(const QString& wordLower) {
    return QString::fromLatin1(wordLower.toUtf8().toHex());
}

QString cleanTokenCore(const QString& word) {
    const QString trimmed = word.trimmed();
    qsizetype start = 0;
    const qsizetype n = trimmed.size();
    while (start < n && !trimmed[start].isLetterOrNumber())
        ++start;
    qsizetype end = n;
    while (end > start && !trimmed[end - 1].isLetterOrNumber())
        --end;
    const QString core = trimmed.mid(start, end - start);
    return core.isEmpty() ? trimmed : core;
}

bool hasAnyDigit(const QString& s) {
    return std::any_of(s.cbegin(), s.cend(), [](QChar ch) { return ch.isDigit(); });
}

bool isAllUpperWord(const QString& s) {
    bool hasLetter = false;
    for (const QChar ch : s) {
        if (ch.isLetter()) {
            hasLetter = true;
            if (!ch.isUpper())
                return false;
        }
    }
    return hasLetter;
}

bool hasLowerLetter(const QString& s) {
    return std::any_of(s.cbegin(), s.cend(), [](QChar ch) { return ch.isLower(); });
}

QString applyWordCasing(const QString& original, const QString& targetLower) {
    if (targetLower.isEmpty() || original.isEmpty())
        return targetLower;
    if (original.size() >= 2 && isAllUpperWord(original))
        return targetLower.toUpper();
    if (original[0].isUpper())
        return targetLower[0].toUpper() + targetLower.mid(1);
    return targetLower;
}

QString applySplitWordCasing(const QString& first, const QString& second, const QString& targetLower) {
    if (targetLower.isEmpty() || first.isEmpty())
        return targetLower;
    if (first.size() >= 2 && second.size() >= 2 && isAllUpperWord(first) && isAllUpperWord(second))
        return targetLower.toUpper();
    if (first[0].isUpper())
        return targetLower[0].toUpper() + targetLower.mid(1);
    return targetLower;
}

QSet<QString> loadIgnoredWordsSet() {
    QMutexLocker locker(&personalDictMutex());
    QSet<QString> ignored;
    auto settings = appSettings();
    settings->beginGroup(QStringLiteral("spellcheck/ignoredWords"));
    const QStringList keys = settings->childKeys();
    ignored.reserve(keys.size());
    for (const QString& hexKey : keys) {
        if (!settings->value(hexKey, false).toBool())
            continue;
        const QString w = QString::fromUtf8(QByteArray::fromHex(hexKey.toLatin1()));
        if (!w.isEmpty())
            ignored.insert(w);
    }
    settings->endGroup();
    return ignored;
}

QSet<QString> loadLearnedCorrectionTargets() {
    QSet<QString> targets;
    auto settings = appSettings();
    settings->beginGroup(QStringLiteral("handwritingOcr/wordCorrections"));
    const QStringList groups = settings->childGroups();
    targets.reserve(groups.size());
    for (const QString& hexFrom : groups) {
        const QString target = settings->value(hexFrom + QStringLiteral("/target")).toString().trimmed().toLower();
        const int count = settings->value(hexFrom + QStringLiteral("/count"), 0).toInt();
        if (count > 0 && !target.isEmpty())
            targets.insert(target);
    }
    settings->endGroup();
    return targets;
}

struct EditMetrics {
    int rawDist = 0;      // Distancia Damerau-Levenshtein sobre minúsculas sin diacríticos
    double weighted = 0.; // Coste ponderado: diferencia solo tilde/ñ = 0.25, edición real = 1.0
};

EditMetrics computeDamerauLevenshtein(const QString& aLower,
                                      const QString& aStripped,
                                      const QString& bLower,
                                      const QString& bStripped) {
    const qsizetype m = aLower.size();
    const qsizetype n = bLower.size();
    if (aStripped == bStripped && m == n) {
        int diacriticDiffs = 0;
        for (qsizetype i = 0; i < m; ++i) {
            if (aLower[i] != bLower[i])
                ++diacriticDiffs;
        }
        return {0, double(diacriticDiffs) * 0.25};
    }

    const size_t cols = size_t(n) + 1;
    std::vector<int> rawDp(size_t(m + 1) * cols, 0);
    std::vector<double> wDp(size_t(m + 1) * cols, 0.0);

    auto atRaw = [&](qsizetype i, qsizetype j) -> int& {
        return rawDp[size_t(i) * cols + size_t(j)];
    };
    auto atW = [&](qsizetype i, qsizetype j) -> double& {
        return wDp[size_t(i) * cols + size_t(j)];
    };

    for (qsizetype i = 0; i <= m; ++i) {
        atRaw(i, 0) = int(i);
        atW(i, 0) = double(i);
    }
    for (qsizetype j = 0; j <= n; ++j) {
        atRaw(0, j) = int(j);
        atW(0, j) = double(j);
    }

    for (qsizetype i = 1; i <= m; ++i) {
        for (qsizetype j = 1; j <= n; ++j) {
            const bool exactChar = (aLower[i - 1] == bLower[j - 1]);
            const bool sameBase = (aStripped[i - 1] == bStripped[j - 1]);
            const int rawSub = sameBase ? 0 : 1;
            const double wSub = exactChar ? 0.0 : (sameBase ? 0.25 : 1.0);

            int bestRaw = std::min({atRaw(i - 1, j) + 1,
                                    atRaw(i, j - 1) + 1,
                                    atRaw(i - 1, j - 1) + rawSub});
            double bestW = std::min({atW(i - 1, j) + 1.0,
                                     atW(i, j - 1) + 1.0,
                                     atW(i - 1, j - 1) + wSub});

            if (i > 1 && j > 1
                && aStripped[i - 1] == bStripped[j - 2]
                && aStripped[i - 2] == bStripped[j - 1]) {
                bestRaw = std::min(bestRaw, atRaw(i - 2, j - 2) + 1);
                double wTrans = 1.0;
                if (aLower[i - 1] != bLower[j - 2])
                    wTrans += 0.25;
                if (aLower[i - 2] != bLower[j - 1])
                    wTrans += 0.25;
                bestW = std::min(bestW, atW(i - 2, j - 2) + wTrans);
            }

            atRaw(i, j) = bestRaw;
            atW(i, j) = bestW;
        }
    }

    return {atRaw(m, n), atW(m, n)};
}

bool isMidSentenceCapitalizedProperNoun(const QString& text, int start, const QString& original) {
    if (original.isEmpty() || !original[0].isUpper() || !hasLowerLetter(original))
        return false;

    int p = start - 1;
    while (p >= 0 && (text[p] == u' ' || text[p] == u'\t'))
        --p;
    if (p < 0)
        return false;

    const QChar prev = text[p];
    if (prev == u'\n' || prev == u'\r' || prev == u'.' || prev == u'?' || prev == u'!'
        || prev == QChar(0x00BF) || prev == QChar(0x00A1) || prev == u':'
        || prev == u'(' || prev == u'[' || prev == u'{' || prev == u'"') {
        return false;
    }
    return true;
}

QByteArray readDictionaryBytes() {
    QStringList candidates = {
        QStringLiteral(":/resources/dict/es_freq.txt"),
        QStringLiteral("resources/dict/es_freq.txt"),
        QStringLiteral("../resources/dict/es_freq.txt"),
    };
    if (QCoreApplication::instance()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        candidates.append(appDir + QStringLiteral("/resources/dict/es_freq.txt"));
        candidates.append(appDir + QStringLiteral("/../resources/dict/es_freq.txt"));
    }
    candidates.append(QFileInfo(QStringLiteral(__FILE__)).absolutePath()
                      + QStringLiteral("/../../resources/dict/es_freq.txt"));

    for (const QString& path : candidates) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly))
            return file.readAll();
    }
    return {};
}

} // namespace

struct SpellChecker::Impl {
    QHash<QString, uint32_t> wordFreq;
    QHash<QString, QVector<QString>> accentlessMap;
    QHash<QString, QVector<QString>> delete1Index;
    bool loaded = false;

    void loadDictionary() {
        const QByteArray raw = readDictionaryBytes();
        if (raw.isEmpty())
            return;

        struct WordEntry {
            QString word;
            uint32_t freq = 0;
        };

        std::vector<WordEntry> entries;
        entries.reserve(38000);
        QHash<QString, size_t> seenPos;
        seenPos.reserve(40000);

        const char* data = raw.constData();
        const qsizetype len = raw.size();
        qsizetype pos = 0;

        // Omitir BOM UTF-8 si existiera.
        if (len >= 3 && static_cast<unsigned char>(data[0]) == 0xEF
            && static_cast<unsigned char>(data[1]) == 0xBB
            && static_cast<unsigned char>(data[2]) == 0xBF) {
            pos = 3;
        }

        while (pos < len) {
            qsizetype lineEnd = pos;
            while (lineEnd < len && data[lineEnd] != '\n')
                ++lineEnd;
            qsizetype trimmedEnd = lineEnd;
            if (trimmedEnd > pos && data[trimmedEnd - 1] == '\r')
                --trimmedEnd;

            if (trimmedEnd > pos) {
                const char* linePtr = data + pos;
                const qsizetype lineLen = trimmedEnd - pos;
                qsizetype sep = -1;
                for (qsizetype k = 0; k < lineLen; ++k) {
                    if (linePtr[k] == ' ' || linePtr[k] == '\t') {
                        sep = k;
                        break;
                    }
                }
                if (sep > 0 && sep + 1 < lineLen) {
                    const QString word = QString::fromUtf8(linePtr, sep).trimmed().toLower();
                    qsizetype freqStart = sep + 1;
                    while (freqStart < lineLen && (linePtr[freqStart] == ' ' || linePtr[freqStart] == '\t'))
                        ++freqStart;
                    uint64_t freqVal = 0;
                    bool okFreq = (freqStart < lineLen);
                    for (qsizetype k = freqStart; k < lineLen; ++k) {
                        const char ch = linePtr[k];
                        if (ch < '0' || ch > '9') {
                            okFreq = false;
                            break;
                        }
                        freqVal = freqVal * 10 + uint64_t(ch - '0');
                    }
                    if (!word.isEmpty() && okFreq && freqVal > 0) {
                        const uint32_t clampedFreq = uint32_t(std::min<uint64_t>(freqVal, UINT32_MAX));
                        const auto it = seenPos.constFind(word);
                        if (it != seenPos.constEnd()) {
                            entries[it.value()].freq = std::max(entries[it.value()].freq, clampedFreq);
                        } else {
                            seenPos.insert(word, entries.size());
                            entries.push_back({word, clampedFreq});
                        }
                    }
                }
            }
            pos = lineEnd + 1;
        }

        if (entries.empty())
            return;

        // Nombres propios geográficos frecuentes en español ausentes en corpus en minúsculas.
        static constexpr std::array<std::pair<const char*, uint32_t>, 17> kSpanishProperNouns = {{
            {"españa", 15000},
            {"méxico", 12000},
            {"colombia", 10000},
            {"perú", 8000},
            {"ecuador", 7000},
            {"venezuela", 7000},
            {"bolivia", 6000},
            {"uruguay", 5000},
            {"paraguay", 5000},
            {"chile", 8000},
            {"madrid", 10000},
            {"barcelona", 9000},
            {"europa", 12000},
            {"américa", 12000},
            {"áfrica", 8000},
            {"asia", 8000},
            {"oceanía", 4000},
        }};
        for (const auto& [nounUtf8, freq] : kSpanishProperNouns) {
            const QString noun = QString::fromUtf8(nounUtf8);
            if (!seenPos.contains(noun)) {
                seenPos.insert(noun, entries.size());
                entries.push_back({noun, freq});
            }
        }

        std::sort(entries.begin(), entries.end(), [](const WordEntry& a, const WordEntry& b) {
            if (a.freq != b.freq)
                return a.freq > b.freq;
            return a.word < b.word;
        });

        wordFreq.reserve(qsizetype(entries.size()) + 1024);
        accentlessMap.reserve(qsizetype(entries.size()));
        delete1Index.reserve(qsizetype(entries.size()) * 9);

        QStringList delKeys;
        delKeys.reserve(32);

        for (const WordEntry& e : entries) {
            wordFreq.insert(e.word, e.freq);
            const QString stripped = SpellChecker::stripDiacritics(e.word);
            accentlessMap[stripped].append(e.word);

            if (e.word.size() < 2)
                continue;

            delKeys.clear();
            auto appendDeletesFor = [&delKeys](const QString& base) {
                const qsizetype n = base.size();
                for (qsizetype i = 0; i < n; ++i) {
                    QString d;
                    d.reserve(n - 1);
                    d.append(QStringView(base).left(i));
                    d.append(QStringView(base).mid(i + 1));
                    if (!delKeys.contains(d))
                        delKeys.append(std::move(d));
                }
            };
            appendDeletesFor(e.word);
            if (stripped != e.word)
                appendDeletesFor(stripped);

            for (const QString& key : delKeys) {
                QVector<QString>& bucket = delete1Index[key];
                if (bucket.size() < kMaxDelete1Bucket && !bucket.contains(e.word))
                    bucket.append(e.word);
            }
        }

        loaded = !wordFreq.isEmpty();
    }

    bool isKnownLowerFast(const QString& lower,
                          const QSet<QString>& ignoredSet,
                          const QSet<QString>& learnedTargetsSet) const {
        if (lower.size() <= 1 || hasAnyDigit(lower))
            return true;
        if (wordFreq.contains(lower))
            return true;
        if (ignoredSet.contains(lower))
            return true;
        if (learnedTargetsSet.contains(lower))
            return true;
        return false;
    }

    QStringList suggestForCore(const QString& core, int maxSuggestions) const {
        if (maxSuggestions <= 0 || core.isEmpty())
            return {};

        const QString lower = core.toLower();
        const QString stripped = SpellChecker::stripDiacritics(lower);

        QStringList out;
        QSet<QString> seenCased;
        out.reserve(maxSuggestions);

        const QString learnedRaw = HandwritingOcrEngine::userCorrectionForWord(lower);
        if (!learnedRaw.isEmpty()) {
            const QString learnedLower = cleanTokenCore(learnedRaw).toLower();
            if (!learnedLower.isEmpty() && learnedLower != lower) {
                const QString cased = applyWordCasing(core, learnedLower);
                seenCased.insert(cased);
                out.append(cased);
                if (out.size() >= maxSuggestions)
                    return out;
            }
        }

        if (!loaded)
            return out;

        QSet<QString> candidateSet;
        auto addBucket = [&candidateSet](const QVector<QString>& words) {
            for (const QString& w : words)
                candidateSet.insert(w);
        };

        addBucket(accentlessMap.value(stripped));
        addBucket(delete1Index.value(lower));
        if (stripped != lower)
            addBucket(delete1Index.value(stripped));

        auto collectDelete1 = [&](const QString& base) {
            const qsizetype n = base.size();
            if (n < 2)
                return;
            for (qsizetype i = 0; i < n; ++i) {
                QString d;
                d.reserve(n - 1);
                d.append(QStringView(base).left(i));
                d.append(QStringView(base).mid(i + 1));
                if (wordFreq.contains(d))
                    candidateSet.insert(d);
                addBucket(accentlessMap.value(d));
                addBucket(delete1Index.value(d));
            }
        };

        collectDelete1(lower);
        if (stripped != lower)
            collectDelete1(stripped);

        struct ScoredCandidate {
            QString word;
            double weightedCost = 0.0;
            uint32_t freq = 0;
        };

        QVector<ScoredCandidate> scored;
        scored.reserve(candidateSet.size());

        auto scoreCandidates = [&](const QSet<QString>& pool, int maxRawDist) {
            for (const QString& cand : pool) {
                if (cand == lower)
                    continue;
                if (std::abs(cand.size() - lower.size()) > maxRawDist)
                    continue;
                const QString candStripped = SpellChecker::stripDiacritics(cand);
                const EditMetrics metrics =
                    computeDamerauLevenshtein(lower, stripped, cand, candStripped);
                if (metrics.rawDist <= maxRawDist)
                    scored.append({cand, metrics.weighted, wordFreq.value(cand, 0)});
            }
        };

        scoreCandidates(candidateSet, 1);

        if (scored.isEmpty() && lower.size() >= 4 && lower.size() <= 24) {
            QSet<QString> dist2Set;
            auto collectDelete2 = [&](const QString& base) {
                const qsizetype n = base.size();
                for (qsizetype i = 0; i < n; ++i) {
                    for (qsizetype j = i + 1; j < n; ++j) {
                        QString d;
                        d.reserve(n - 2);
                        d.append(QStringView(base).left(i));
                        d.append(QStringView(base).mid(i + 1, j - i - 1));
                        d.append(QStringView(base).mid(j + 1));
                        if (wordFreq.contains(d) && !candidateSet.contains(d))
                            dist2Set.insert(d);
                        for (const QString& w : accentlessMap.value(d)) {
                            if (!candidateSet.contains(w))
                                dist2Set.insert(w);
                        }
                        for (const QString& w : delete1Index.value(d)) {
                            if (!candidateSet.contains(w))
                                dist2Set.insert(w);
                        }
                    }
                }
            };
            collectDelete2(lower);
            if (stripped != lower)
                collectDelete2(stripped);
            scoreCandidates(dist2Set, 2);
        }

        // Respaldo para palabras largas: los índices de borrado no cubren dos
        // ediciones repartidas entre ambas palabras (triangle→triangulo).
        if (scored.isEmpty() && stripped.size() >= 7 && stripped.size() <= 24) {
            QSet<QString> longPool;
            const QChar first = stripped.front();
            for (auto it = wordFreq.cbegin(); it != wordFreq.cend(); ++it) {
                const QString& cand = it.key();
                if (std::abs(cand.size() - stripped.size()) > 2 || cand.isEmpty())
                    continue;
                if (SpellChecker::stripDiacritics(cand.left(1)).front() != first)
                    continue;
                longPool.insert(cand);
            }
            scoreCandidates(longPool, 2);
        }

        std::sort(scored.begin(), scored.end(), [](const ScoredCandidate& a, const ScoredCandidate& b) {
            if (std::abs(a.weightedCost - b.weightedCost) > 1e-6)
                return a.weightedCost < b.weightedCost;
            if (a.freq != b.freq)
                return a.freq > b.freq;
            return a.word < b.word;
        });

        for (const ScoredCandidate& sc : scored) {
            const QString cased = applyWordCasing(core, sc.word);
            if (seenCased.contains(cased))
                continue;
            seenCased.insert(cased);
            out.append(cased);
            if (out.size() >= maxSuggestions)
                break;
        }

        return out;
    }

    QVector<SpellIssue> analyzeTextInternal(const QString& text) const {
        if (text.isEmpty())
            return {};

        struct TextToken {
            int start = 0;
            int length = 0;
            QString text;
            bool allLetters = true;
            bool hasDigits = false;
        };

        QVector<TextToken> tokens;
        const qsizetype n = text.size();
        for (qsizetype i = 0; i < n;) {
            if (!text[i].isLetterOrNumber()) {
                ++i;
                continue;
            }
            const qsizetype start = i;
            bool allLetters = true;
            bool hasDigits = false;
            while (i < n && text[i].isLetterOrNumber()) {
                if (text[i].isDigit()) {
                    hasDigits = true;
                    allLetters = false;
                } else if (!text[i].isLetter()) {
                    allLetters = false;
                }
                ++i;
            }
            tokens.append({int(start), int(i - start), text.mid(start, i - start), allLetters, hasDigits});
        }

        if (tokens.isEmpty())
            return {};

        const QSet<QString> ignoredSet = loadIgnoredWordsSet();
        const QSet<QString> learnedTargetsSet = loadLearnedCorrectionTargets();

        QVector<SpellIssue> issues;
        for (qsizetype idx = 0; idx < tokens.size(); ++idx) {
            const TextToken& a = tokens[idx];

            // Reparación de palabras partidas accidentalmente (OCR).
            if (idx + 1 < tokens.size()) {
                const TextToken& b = tokens[idx + 1];
                const int gapStart = a.start + a.length;
                const int gapLen = b.start - gapStart;
                const bool singleSpace = (gapLen == 1 && text[gapStart] == u' ');
                if (singleSpace && a.allLetters && b.allLetters) {
                    const QString lowA = a.text.toLower();
                    const QString lowB = b.text.toLower();
                    const uint32_t freqA = wordFreq.value(lowA, 0);
                    const uint32_t freqB = wordFreq.value(lowB, 0);
                    const bool knownA = (freqA > 0) || ignoredSet.contains(lowA) || learnedTargetsSet.contains(lowA);
                    const bool knownB = (freqB > 0) || ignoredSet.contains(lowB) || learnedTargetsSet.contains(lowB);

                    const bool atLeastOneUnknown = (!knownA || !knownB);
                    const bool bothShortValid = (knownA && knownB
                                                 && lowA.size() >= 2 && lowB.size() >= 2
                                                 && lowA.size() <= 4 && lowB.size() <= 4
                                                 && std::min(freqA, freqB) < kMaxCommonStopwordFreqForBothKnownSplit);

                    if (atLeastOneUnknown || bothShortValid) {
                        const QString concat = lowA + lowB;
                        QString mergedLower;
                        if (ignoredSet.contains(concat) || learnedTargetsSet.contains(concat)
                            || wordFreq.value(concat, 0) >= kMinSplitWordFreq) {
                            mergedLower = concat;
                        } else {
                            const QVector<QString> accented =
                                accentlessMap.value(SpellChecker::stripDiacritics(concat));
                            if (!accented.isEmpty() && wordFreq.value(accented.front(), 0) >= kMinSplitWordFreq)
                                mergedLower = accented.front();
                        }

                        if (!mergedLower.isEmpty() && !atLeastOneUnknown) {
                            const uint32_t mergedFreq = wordFreq.value(mergedLower, 0);
                            const uint32_t minPartFreq = std::min(freqA, freqB);
                            if (!ignoredSet.contains(mergedLower) && mergedFreq < minPartFreq * 4)
                                mergedLower.clear();
                        }

                        if (!mergedLower.isEmpty()) {
                            const int spanLen = (b.start + b.length) - a.start;
                            const QString cased = applySplitWordCasing(a.text, b.text, mergedLower);
                            issues.append({a.start, spanLen, text.mid(a.start, spanLen), {cased}, true});
                            ++idx;
                            continue;
                        }
                    }
                }
            }

            if (!a.allLetters || a.hasDigits || a.text.size() <= 1)
                continue;

            const QString lowA = a.text.toLower();
            if (isKnownLowerFast(lowA, ignoredSet, learnedTargetsSet))
                continue;

            if (a.text.size() <= 4 && isAllUpperWord(a.text))
                continue;

            const QStringList suggs = suggestForCore(a.text, 3);
            if (!suggs.isEmpty())
                issues.append({a.start, a.length, a.text, suggs, false});
        }

        return issues;
    }
};

SpellChecker& SpellChecker::instance() {
    static SpellChecker checker;
    return checker;
}

SpellChecker::SpellChecker()
    : m_impl(std::make_unique<Impl>()) {
    m_impl->loadDictionary();
}

SpellChecker::~SpellChecker() = default;

bool SpellChecker::isLoaded() const {
    return m_impl->loaded;
}

int SpellChecker::dictionarySize() const {
    return int(m_impl->wordFreq.size());
}

bool SpellChecker::isKnownWord(const QString& word) const {
    const QString core = cleanTokenCore(word);
    const QString lower = core.toLower();
    if (lower.size() <= 1 || hasAnyDigit(lower))
        return true;
    if (m_impl->wordFreq.contains(lower))
        return true;
    if (isIgnoredWord(lower))
        return true;
    return loadLearnedCorrectionTargets().contains(lower);
}

QStringList SpellChecker::suggest(const QString& word, int maxSuggestions) const {
    return m_impl->suggestForCore(cleanTokenCore(word), maxSuggestions);
}

QVector<SpellIssue> SpellChecker::analyzeText(const QString& text) const {
    return m_impl->analyzeTextInternal(text);
}

QString SpellChecker::autocorrectText(const QString& text, int* changesCountOut) const {
    const QVector<SpellIssue> issues = analyzeText(text);
    if (issues.isEmpty()) {
        if (changesCountOut)
            *changesCountOut = 0;
        return text;
    }

    QString out = text;
    int changes = 0;
    for (qsizetype i = issues.size() - 1; i >= 0; --i) {
        const SpellIssue& issue = issues[i];
        if (issue.suggestions.isEmpty())
            continue;
        out.replace(issue.start, issue.length, issue.suggestions.first());
        ++changes;
    }
    if (changesCountOut)
        *changesCountOut = changes;
    return out;
}

QString SpellChecker::autocorrectOcrText(const QString& rawText) const {
    // Una letra suelta que no es palabra (la "g" de "g cometrica") suele ser el
    // inicio de la palabra siguiente separado por el espaciado a mano.
    QString text = rawText;
    {
        static const QString kSingleLetterWords = QStringLiteral("aeouyAEOUY");
        for (qsizetype i = 0; i + 2 < text.size(); ++i) {
            const bool startsToken = (i == 0 || !text[i - 1].isLetter());
            if (!startsToken || !text[i].isLetter() || text[i + 1] != u' ' || !text[i + 2].isLetter())
                continue;
            if (kSingleLetterWords.contains(text[i]))
                continue;
            qsizetype j = i + 2;
            while (j < text.size() && text[j].isLetter())
                ++j;
            const QString next = text.mid(i + 2, j - i - 2);
            if (next.size() < 3 || isKnownWord(next) && next.size() < 3)
                continue;
            const QString joined = text[i] + next;
            QString target;
            if (isKnownWord(joined)) {
                target = joined;
            } else {
                const QStringList sugg = suggest(joined, 3);
                for (const QString& cand : sugg) {
                    const QString cl = stripDiacritics(cand.toLower());
                    const QString jl = stripDiacritics(joined.toLower());
                    if (cl.size() == jl.size()
                        && m_impl->wordFreq.value(cand.toLower(), 0) >= kMinOcrAutoEditFreq) {
                        int diff = 0;
                        for (qsizetype k = 0; k < cl.size(); ++k)
                            diff += cl[k] != jl[k];
                        if (diff <= 1 && cl[0] == jl[0]) {
                            target = cand;
                            break;
                        }
                    }
                }
            }
            if (!target.isEmpty() && !isKnownWord(next))
                text.replace(i, j - i, target);
        }
    }

    const QVector<SpellIssue> issues = analyzeText(text);

    QString out = text;
    for (qsizetype i = issues.size() - 1; i >= 0; --i) {
        const SpellIssue& issue = issues[i];
        if (issue.suggestions.isEmpty())
            continue;

        // Entre variantes que solo difieren en tildes, la más frecuente
        // (triangulo vs triángulo).
        QString best = issue.suggestions.first();
        for (const QString& alt : issue.suggestions) {
            if (stripDiacritics(alt.toLower()) == stripDiacritics(best.toLower())
                && m_impl->wordFreq.value(alt.toLower(), 0)
                       > m_impl->wordFreq.value(best.toLower(), 0))
                best = alt;
        }
        bool shouldApply = false;

        if (issue.isSplitWord) {
            shouldApply = true;
        } else if (stripDiacritics(issue.original) == stripDiacritics(best)) {
            shouldApply = true;
        } else {
            const QString learned = HandwritingOcrEngine::userCorrectionForWord(issue.original);
            if (!learned.isEmpty() && learned.compare(best, Qt::CaseInsensitive) == 0) {
                shouldApply = true;
            } else if (issue.original.size() >= 4
                       && !isMidSentenceCapitalizedProperNoun(text, issue.start, issue.original)) {
                const QString origLower = issue.original.toLower();
                const QString bestLower = best.toLower();
                const EditMetrics metrics = computeDamerauLevenshtein(origLower,
                                                                      stripDiacritics(origLower),
                                                                      bestLower,
                                                                      stripDiacritics(bestLower));
                // Palabras largas toleran dos errores del reconocedor (triangle→triángulo).
                const int maxDist = issue.original.size() >= 7
                        && std::abs(issue.original.size() - best.size()) <= 1 ? 2 : 1;
                if (metrics.rawDist >= 1 && metrics.rawDist <= maxDist
                    && m_impl->wordFreq.value(bestLower, 0) >= kMinOcrAutoEditFreq) {
                    shouldApply = true;
                }
            }
        }

        if (shouldApply)
            out.replace(issue.start, issue.length, best);
    }

    // Letras que el reconocedor confunde en escritura manuscrita.
    static const std::array<std::pair<QChar, QChar>, 4> kConfusable{{
        {u'a', u'o'}, {u'e', u'c'}, {u'u', u'v'}, {u'n', u'u'}}};
    const auto& freq = m_impl->wordFreq;
    if (freq.isEmpty())
        return out;
    QString result;
    result.reserve(out.size());
    qsizetype i = 0;
    while (i < out.size()) {
        if (!out[i].isLetter()) {
            result.append(out[i++]);
            continue;
        }
        qsizetype j = i;
        while (j < out.size() && out[j].isLetter())
            ++j;
        const QString word = out.mid(i, j - i);
        QString replacement = word;
        const QString lower = word.toLower();
        const bool allLower = (lower == word);
        const bool capitalizedOnly = !allLower && word.size() > 1 && word[0].isUpper()
                                     && word.mid(1) == lower.mid(1);
        const uint32_t f = freq.value(lower, 0);
        if (lower.size() >= 4 && f > 0 && (allLower || capitalizedOnly)
            && HandwritingOcrEngine::userCorrectionForWord(lower).isEmpty()) {
            uint32_t bestFreq = 0;
            QString best;
            // La última letra queda fuera: a/o final suele ser género o conjugación.
            for (qsizetype k = 0; k + 1 < lower.size(); ++k) {
                for (const auto& [a, b] : kConfusable) {
                    QChar to;
                    if (lower[k] == a)
                        to = b;
                    else if (lower[k] == b)
                        to = a;
                    else
                        continue;
                    QString cand = lower;
                    cand[k] = to;
                    const uint32_t cf = freq.value(cand, 0);
                    if (cf > bestFreq) {
                        bestFreq = cf;
                        best = cand;
                    }
                }
            }
            if (!best.isEmpty() && bestFreq >= kMinConfusableTargetFreq
                && uint64_t(bestFreq) >= uint64_t(f) * kConfusableFreqRatio) {
                replacement = best;
                if (capitalizedOnly)
                    replacement[0] = replacement[0].toUpper();
            }
        }
        result.append(replacement);
        i = j;
    }
    return result;
}

void SpellChecker::ignoreWord(const QString& word) {
    const QString lower = cleanTokenCore(word).toLower();
    if (lower.isEmpty())
        return;

    QMutexLocker locker(&personalDictMutex());
    auto settings = appSettings();
    settings->beginGroup(QStringLiteral("spellcheck/ignoredWords"));
    settings->setValue(encodeWordKey(lower), true);
    settings->endGroup();
    settings->sync();
}

bool SpellChecker::isIgnoredWord(const QString& word) {
    const QString lower = cleanTokenCore(word).toLower();
    if (lower.isEmpty())
        return false;

    QMutexLocker locker(&personalDictMutex());
    auto settings = appSettings();
    settings->beginGroup(QStringLiteral("spellcheck/ignoredWords"));
    const bool ignored = settings->value(encodeWordKey(lower), false).toBool();
    settings->endGroup();
    return ignored;
}

QString SpellChecker::stripDiacritics(const QString& text) {
    const QString lower = text.toLower();
    QString out;
    out.reserve(lower.size());
    for (const QChar ch : lower) {
        switch (ch.unicode()) {
        case 0x00E1: // á
        case 0x00E0: // à
        case 0x00E4: // ä
        case 0x00E2: // â
            out.append(u'a');
            break;
        case 0x00E9: // é
        case 0x00E8: // è
        case 0x00EB: // ë
        case 0x00EA: // ê
            out.append(u'e');
            break;
        case 0x00ED: // í
        case 0x00EC: // ì
        case 0x00EF: // ï
        case 0x00EE: // î
            out.append(u'i');
            break;
        case 0x00F3: // ó
        case 0x00F2: // ò
        case 0x00F6: // ö
        case 0x00F4: // ô
            out.append(u'o');
            break;
        case 0x00FA: // ú
        case 0x00F9: // ù
        case 0x00FC: // ü
        case 0x00FB: // û
            out.append(u'u');
            break;
        case 0x00F1: // ñ
            out.append(u'n');
            break;
        default:
            out.append(ch);
            break;
        }
    }
    return out;
}

} // namespace finily
