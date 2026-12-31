#include "engine/SpanishTextCorrector.h"

#include <QFile>
#include <QHash>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace finily {
namespace {

constexpr int kMaxLexiconLen = 24;
constexpr double kSkipAllCharsConf = 0.992;
constexpr double kCommonMaxCost = 1.10;
constexpr int kCommonRankLimit = 4000;
constexpr double kRareMaxCost = 0.65;
// En una pizarra de clase, "vértice" es tan probable como una palabra corriente.
constexpr int kSchoolWordRank = 800;

struct LexEntry {
    QString word;
    uint32_t mask = 0;
    int rank = 0;
};

struct LexiconData {
    QHash<QString, int> rankByWord;
    QHash<QString, QString> unambiguousAccentMap;
    std::array<QVector<LexEntry>, kMaxLexiconLen + 1> byLen;
    bool loaded = false;
};

QChar stripSpanishAccent(QChar ch) {
    switch (ch.unicode()) {
    case u'á': return u'a';
    case u'é': return u'e';
    case u'í': return u'i';
    case u'ó': return u'o';
    case u'ú':
    case u'ü': return u'u';
    case u'ñ': return u'n';
    default: return ch;
    }
}

QString stripAccents(const QString& lower) {
    QString out;
    out.reserve(lower.size());
    for (const QChar ch : lower)
        out.append(stripSpanishAccent(ch));
    return out;
}

uint32_t wordLetterMask(const QString& lower) {
    uint32_t mask = 0;
    for (const QChar ch : lower) {
        const QChar b = stripSpanishAccent(ch);
        const ushort u = b.unicode();
        if (u >= u'a' && u <= u'z')
            mask |= (uint32_t(1) << (u - u'a'));
    }
    return mask;
}

bool isProtectedTerm(const QString& lower) {
    static const QSet<QString> kProtected = {
        QStringLiteral("sen"), QStringLiteral("sin"), QStringLiteral("cos"),
        QStringLiteral("tan"), QStringLiteral("tg"), QStringLiteral("sec"),
        QStringLiteral("csc"), QStringLiteral("cosec"), QStringLiteral("cot"),
        QStringLiteral("ctg"), QStringLiteral("ln"), QStringLiteral("log"),
        QStringLiteral("arcsin"), QStringLiteral("arccos"), QStringLiteral("arctan"),
        QStringLiteral("sqrt"), QStringLiteral("mod"), QStringLiteral("lim"),
        QStringLiteral("max"), QStringLiteral("min"), QStringLiteral("det"),
        QStringLiteral("cm"), QStringLiteral("mm"), QStringLiteral("km"),
        QStringLiteral("dm"), QStringLiteral("kg"), QStringLiteral("mg"),
        QStringLiteral("ml"), QStringLiteral("hz"), QStringLiteral("khz"),
        QStringLiteral("mhz"), QStringLiteral("ghz"), QStringLiteral("gb"),
        QStringLiteral("mb"), QStringLiteral("kb"), QStringLiteral("tb"),
        QStringLiteral("px"), QStringLiteral("dp"), QStringLiteral("pdf"),
        QStringLiteral("svg"), QStringLiteral("png"), QStringLiteral("jpg"),
        QStringLiteral("cpu"), QStringLiteral("gpu"), QStringLiteral("ram"),
        QStringLiteral("rom"), QStringLiteral("api"), QStringLiteral("url"),
        QStringLiteral("uri"), QStringLiteral("html"), QStringLiteral("css"),
        QStringLiteral("sql"), QStringLiteral("json"), QStringLiteral("xml"),
        QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("usb"),
        QStringLiteral("wifi"), QStringLiteral("app"), QStringLiteral("ok"),
        QStringLiteral("etc"), QStringLiteral("ej"), QStringLiteral("fig"),
        QStringLiteral("cap"), QStringLiteral("pag"), QStringLiteral("pág"),
        QStringLiteral("num"), QStringLiteral("núm"), QStringLiteral("vol"),
        QStringLiteral("ec"), QStringLiteral("mcd"), QStringLiteral("mcm"),
    };
    return kProtected.contains(lower);
}

QString foldNonSpanishLatin(const QString& input) {
    QString out = input;
    for (QChar& ch : out) {
        switch (ch.unicode()) {
        case u'à': case u'â': ch = u'á'; break;
        case u'è': case u'ê': ch = u'é'; break;
        case u'ì': case u'î': ch = u'í'; break;
        case u'ò': case u'ô': ch = u'ó'; break;
        case u'ù': case u'û': ch = u'ú'; break;
        case u'À': case u'Â': ch = u'Á'; break;
        case u'È': case u'Ê': ch = u'É'; break;
        case u'Ì': case u'Î': ch = u'Í'; break;
        case u'Ò': case u'Ô': ch = u'Ó'; break;
        case u'Ù': case u'Û': ch = u'Ú'; break;
        case u'ń': case u'ň': ch = u'ñ'; break;
        case u'Ń': case u'Ň': ch = u'Ñ'; break;
        case u'ı': ch = u'i'; break;
        case u'ç': ch = u'c'; break;
        case u'Ç': ch = u'C'; break;
        case u'ł': ch = u'l'; break;
        case u'Ł': ch = u'L'; break;
        default: break;
        }
    }
    return out;
}

bool matchesModuloOneIndel(const QString& a, const QString& b) {
    const qsizetype m = a.size();
    const qsizetype n = b.size();
    if (std::abs(m - n) != 1)
        return false;
    const QString& shorter = (m < n) ? a : b;
    const QString& longer = (m < n) ? b : a;
    qsizetype i = 0;
    qsizetype j = 0;
    bool skipped = false;
    while (i < shorter.size() && j < longer.size()) {
        if (stripSpanishAccent(shorter[i]) == stripSpanishAccent(longer[j])) {
            ++i;
            ++j;
        } else if (!skipped) {
            skipped = true;
            ++j;
        } else {
            return false;
        }
    }
    return true;
}

bool isSpanishAlpha(QChar ch) {
    const QChar l = ch.toLower();
    const ushort u = l.unicode();
    return (u >= u'a' && u <= u'z')
           || u == u'á' || u == u'é' || u == u'í' || u == u'ó' || u == u'ú'
           || u == u'ü' || u == u'ñ';
}

bool isWordDigit(QChar ch) {
    return ch.unicode() >= u'0' && ch.unicode() <= u'9';
}

bool isEquationOperator(QChar ch) {
    const ushort u = ch.unicode();
    return u == u'+' || u == u'-' || u == u'*' || u == u'/' || u == u'='
           || u == u'×' || u == u'÷';
}

bool isTrimBeforePunct(QChar ch) {
    const ushort u = ch.unicode();
    return u == u'?' || u == u'!' || u == u',' || u == u'.' || u == u':' || u == u';'
           || u == u'°' || u == u'′' || u == u'″' || u == u')' || u == u']';
}

bool isTrimAfterPunct(QChar ch) {
    const ushort u = ch.unicode();
    return u == u'¿' || u == u'¡' || u == u'(' || u == u'[';
}

const LexiconData& spanishLexicon() {
    static LexiconData data;
    static std::once_flag once;
    std::call_once(once, [] {
        const auto readWords = [](const QString& path) {
            QStringList words;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return words;
            for (const QByteArray& raw : file.readAll().split('\n')) {
                const QString word = QString::fromUtf8(raw.trimmed()).toLower();
                if (!word.isEmpty() && word.size() <= kMaxLexiconLen)
                    words.append(word);
            }
            return words;
        };
        const QStringList common = readWords(QStringLiteral(":/resources/lexicon/es_common.txt"));
        if (common.isEmpty())
            return;
        const QStringList school = readWords(QStringLiteral(":/resources/lexicon/es_escolar.txt"));
        const QSet<QString> schoolSet(school.cbegin(), school.cend());

        QHash<QString, QString> accentCandidates;
        QSet<QString> ambiguousAccentKeys;
        int nextRank = 0;
        for (const QString& word : common + school) {
            if (data.rankByWord.contains(word))
                continue;
            const int rank = schoolSet.contains(word) ? std::min(nextRank, kSchoolWordRank) : nextRank;
            data.rankByWord.insert(word, rank);
            if (word.size() >= 2)
                data.byLen[size_t(word.size())].append({word, wordLetterMask(word), rank});
            ++nextRank;

            const QString bare = stripAccents(word);
            if (bare != word && !ambiguousAccentKeys.contains(bare)) {
                const auto existing = accentCandidates.constFind(bare);
                if (existing == accentCandidates.cend()) {
                    accentCandidates.insert(bare, word);
                } else if (existing.value() != word) {
                    // Si la forma sin tilde tiene dos variantes acentuadas distintas en el léxico,
                    // mantener la más frecuente únicamente si la forma sin tilde no existe; aquí
                    // conservamos la primera (mayor frecuencia) y evitamos sobrescribir.
                    ambiguousAccentKeys.insert(bare);
                }
            }
        }

        for (auto it = accentCandidates.cbegin(); it != accentCandidates.cend(); ++it) {
            if (!data.rankByWord.contains(it.key()) && !ambiguousAccentKeys.contains(it.key()))
                data.unambiguousAccentMap.insert(it.key(), it.value());
        }
        data.loaded = true;
    });
    return data;
}

bool isVisualPair(QChar a, QChar b) {
    if (a > b)
        std::swap(a, b);
    auto match = [&](ushort x, ushort y) {
        if (x > y)
            std::swap(x, y);
        return a.unicode() == x && b.unicode() == y;
    };
    return match(u'm', u'n') || match(u't', u'f') || match(u'r', u'i') || match(u'r', u'v')
           || match(u'r', u'n') || match(u'a', u'o') || match(u'a', u'e') || match(u'e', u'c')
           || match(u'c', u'o') || match(u'u', u'v') || match(u'u', u'n')
           || match(u'b', u'd') || match(u'b', u'h') || match(u'b', u'v')
           || match(u'l', u'i') || match(u'l', u't')
           || match(u'g', u'q') || match(u'g', u'y') || match(u'p', u'q')
           || match(u'd', u'a') || match(u'f', u'r') || match(u'k', u'h')
           || match(u's', u'z') || match(u'ñ', u'n')
           || match(u'á', u'a') || match(u'é', u'e') || match(u'í', u'i')
           || match(u'ó', u'o') || match(u'ú', u'u') || match(u'ü', u'u');
}

bool isThinLetter(QChar ch) {
    const ushort u = ch.unicode();
    return u == u'i' || u == u'l' || u == u'r' || u == u'e'
           || u == u's' || u == u'n' || u == u'a' || u == u'u';
}

bool isCtcAltMatch(const QVector<OcrCharHypothesis>& hyps,
                   qsizetype startIdx,
                   qsizetype pos,
                   QChar targetLower) {
    const qsizetype idx = startIdx + pos;
    if (hyps.isEmpty() || idx < 0 || idx >= hyps.size())
        return false;
    const auto& h = hyps[idx];
    for (const auto& alt : h.alts) {
        if (alt.text.size() == 1 && alt.text.front().toLower() == targetLower)
            return true;
    }
    return false;
}

double weightedVisualEditDistance(const QString& srcLower,
                                  const QString& dstLower,
                                  const QVector<OcrCharHypothesis>& hyps,
                                  qsizetype hypStart,
                                  double maxCost) {
    const qsizetype m = srcLower.size();
    const qsizetype n = dstLower.size();
    if (m <= 0 || n <= 0 || m > kMaxLexiconLen || n > kMaxLexiconLen)
        return 1e9;
    if (std::abs(m - n) > 1)
        return 1e9;
    const bool allowIndel = (m >= 3);
    if (!allowIndel && m != n)
        return 1e9;

    std::array<std::array<double, kMaxLexiconLen + 1>, kMaxLexiconLen + 1> dp{};
    dp[0][0] = 0.0;
    for (qsizetype i = 1; i <= m; ++i)
        dp[i][0] = allowIndel ? dp[i - 1][0] + (isThinLetter(srcLower[i - 1]) ? 0.85 : 1.6) : 1e9;
    for (qsizetype j = 1; j <= n; ++j)
        dp[0][j] = allowIndel ? dp[0][j - 1] + (isThinLetter(dstLower[j - 1]) ? 0.85 : 1.6) : 1e9;

    for (qsizetype i = 1; i <= m; ++i) {
        double rowMin = 1e9;
        const QChar sc = srcLower[i - 1];
        for (qsizetype j = 1; j <= n; ++j) {
            const QChar dc = dstLower[j - 1];
            double subCost = 0.0;
            if (sc != dc) {
                const QChar sb = stripSpanishAccent(sc);
                const QChar db = stripSpanishAccent(dc);
                if (sb == db)
                    subCost = 0.25;
                else if (isCtcAltMatch(hyps, hypStart, i - 1, dc))
                    subCost = 0.35;
                else if (isVisualPair(sc, dc))
                    subCost = 0.55;
                else if (isVisualPair(sb, db))
                    subCost = 0.62;
                else
                    subCost = 1.6;
            }
            double best = dp[i - 1][j - 1] + subCost;
            if (allowIndel) {
                const double delCost = dp[i - 1][j] + (isThinLetter(sc) ? 0.85 : 1.6);
                const double insCost = dp[i][j - 1] + (isThinLetter(dc) ? 0.85 : 1.6);
                best = std::min({best, delCost, insCost});
            }
            dp[i][j] = best;
            rowMin = std::min(rowMin, best);
        }
        if (rowMin > maxCost + 1e-6)
            return rowMin;
    }
    return dp[m][n];
}

QString applyCasePattern(const QString& original, const QString& replacementLower) {
    if (original.isEmpty() || replacementLower.isEmpty())
        return replacementLower;
    bool allUpper = true;
    bool anyAlpha = false;
    for (const QChar ch : original) {
        if (isSpanishAlpha(ch)) {
            anyAlpha = true;
            if (!ch.isUpper()) {
                allUpper = false;
                break;
            }
        }
    }
    if (anyAlpha && allUpper && original.size() > 1)
        return replacementLower.toUpper();
    if (original.front().isUpper())
        return replacementLower.front().toUpper() + replacementLower.mid(1);
    return replacementLower;
}

bool isNumericAmbiguousLetter(QChar ch) {
    const ushort u = ch.unicode();
    return u == u'S' || u == u's' || u == u'O' || u == u'o'
           || u == u'l' || u == u'I' || u == u'B' || u == u'Z';
}

QChar mapNumericAmbiguousLetter(QChar ch) {
    switch (ch.unicode()) {
    case u'S':
    case u's': return u'5';
    case u'O':
    case u'o': return u'0';
    case u'l':
    case u'I': return u'1';
    case u'B': return u'8';
    case u'Z': return u'2';
    default: return ch;
    }
}

QString fixNumericSegment(const QString& seg) {
    int digits = 0;
    int letters = 0;
    bool allLettersAmbiguous = true;
    for (const QChar ch : seg) {
        if (isWordDigit(ch)) {
            ++digits;
        } else if (isSpanishAlpha(ch)) {
            ++letters;
            if (!isNumericAmbiguousLetter(ch))
                allLettersAmbiguous = false;
        }
    }
    if (digits == 0 || letters == 0 || digits < letters || !allLettersAmbiguous)
        return seg;
    QString out = seg;
    for (QChar& ch : out) {
        if (isNumericAmbiguousLetter(ch))
            ch = mapNumericAmbiguousLetter(ch);
    }
    return out;
}

QString tryFixDigitInSpanishWord(const QString& seg, const LexiconData& lex) {
    if (!lex.loaded || seg.size() < 3 || seg.size() > kMaxLexiconLen)
        return seg;
    int letters = 0;
    QVector<qsizetype> digitPositions;
    for (qsizetype i = 0; i < seg.size(); ++i) {
        const QChar ch = seg[i];
        if (isWordDigit(ch)) {
            if (ch != u'1' && ch != u'0' && ch != u'5' && ch != u'8')
                return seg;
            digitPositions.append(i);
            if (digitPositions.size() > 2)
                return seg;
        } else if (isSpanishAlpha(ch)) {
            ++letters;
        } else {
            return seg;
        }
    }
    if (letters < 2 || digitPositions.isEmpty())
        return seg;

    // Respetar números seguidos de unidades u ordinales (p. ej. "30cm", "10a", "1ro", "2do").
    bool allLeadingDigits = true;
    for (qsizetype idx = 0; idx < digitPositions.size(); ++idx) {
        if (digitPositions[idx] != idx) {
            allLeadingDigits = false;
            break;
        }
    }
    if (allLeadingDigits) {
        static const QSet<QString> kNumSuffixes = {
            QStringLiteral("ro"), QStringLiteral("ra"), QStringLiteral("do"),
            QStringLiteral("da"), QStringLiteral("to"), QStringLiteral("ta"),
            QStringLiteral("no"), QStringLiteral("na"), QStringLiteral("mo"),
            QStringLiteral("ma"), QStringLiteral("st"), QStringLiteral("nd"),
            QStringLiteral("rd"), QStringLiteral("th"), QStringLiteral("cm"),
            QStringLiteral("mm"), QStringLiteral("km"), QStringLiteral("dm"),
            QStringLiteral("kg"), QStringLiteral("mg"), QStringLiteral("ml"),
            QStringLiteral("px"), QStringLiteral("dp"), QStringLiteral("hz"),
            QStringLiteral("gb"), QStringLiteral("mb"), QStringLiteral("kb"),
            QStringLiteral("tb"),
        };
        const QString suffix = seg.mid(digitPositions.size()).toLower();
        if (kNumSuffixes.contains(suffix))
            return seg;
    }

    const auto candsForDigit = [](QChar d) -> QStringView {
        switch (d.unicode()) {
        case u'1': return u"lií";
        case u'0': return u"oó";
        case u'2': return u"z";
        case u'3': return u"e";
        case u'4': return u"a";
        case u'5': return u"s";
        case u'6': return u"bg";
        case u'7': return u"t";
        case u'8': return u"b";
        case u'9': return u"gq";
        default: return u"";
        }
    };

    const QString lower = seg.toLower();
    QString bestWord;
    int bestRank = 1'000'000;
    auto checkCandidate = [&](const QString& cand) {
        auto it = lex.rankByWord.constFind(cand);
        if (it != lex.rankByWord.cend()) {
            if (it.value() < bestRank) {
                bestRank = it.value();
                bestWord = cand;
            }
            return;
        }
        auto accIt = lex.unambiguousAccentMap.constFind(cand);
        if (accIt != lex.unambiguousAccentMap.cend()) {
            const int r = lex.rankByWord.value(accIt.value(), 999'999);
            if (r < bestRank) {
                bestRank = r;
                bestWord = accIt.value();
            }
        }
    };

    QString work = lower;
    const QStringView c0 = candsForDigit(lower[digitPositions[0]]);
    for (const QChar ch0 : c0) {
        work[digitPositions[0]] = ch0;
        if (digitPositions.size() == 1) {
            checkCandidate(work);
        } else {
            const QStringView c1 = candsForDigit(lower[digitPositions[1]]);
            for (const QChar ch1 : c1) {
                work[digitPositions[1]] = ch1;
                checkCandidate(work);
            }
        }
    }
    return bestWord.isEmpty() ? seg : applyCasePattern(seg, bestWord);
}

QString interrogativeWithAccent(const QString& lower) {
    static const QHash<QString, QString> kMap = {
        {QStringLiteral("como"), QStringLiteral("cómo")},
        {QStringLiteral("que"), QStringLiteral("qué")},
        {QStringLiteral("donde"), QStringLiteral("dónde")},
        {QStringLiteral("cuando"), QStringLiteral("cuándo")},
        {QStringLiteral("quien"), QStringLiteral("quién")},
        {QStringLiteral("quienes"), QStringLiteral("quiénes")},
        {QStringLiteral("cual"), QStringLiteral("cuál")},
        {QStringLiteral("cuales"), QStringLiteral("cuáles")},
        {QStringLiteral("cuanto"), QStringLiteral("cuánto")},
        {QStringLiteral("cuantos"), QStringLiteral("cuántos")},
        {QStringLiteral("cuanta"), QStringLiteral("cuánta")},
        {QStringLiteral("cuantas"), QStringLiteral("cuántas")},
    };
    return kMap.value(lower);
}

bool hasPrecedingOpenPunct(const QString& s, qsizetype pos, QChar openChar) {
    qsizetype p = pos - 1;
    while (p >= 0 && s[p].isSpace())
        --p;
    return p >= 0 && s[p] == openChar;
}

bool insideQuestionClause(const QString& s, qsizetype pos) {
    for (qsizetype p = pos - 1; p >= 0; --p) {
        const QChar c = s[p];
        if (c == u'¿')
            return true;
        if (c == u'?' || c == u'.' || c == u'!' || c == u'\n')
            return false;
    }
    return false;
}

struct AlphaTokenSpan {
    qsizetype start = 0;
    qsizetype length = 0;
    QString text;
};

QString fixSpacing(const QString& input) {
    QString out;
    out.reserve(input.size());
    for (qsizetype i = 0; i < input.size(); ++i) {
        const QChar ch = input[i];
        if (isTrimBeforePunct(ch)) {
            while (!out.isEmpty() && out.back().isSpace())
                out.chop(1);
            out.append(ch);
            continue;
        }
        if (ch.isSpace() && !out.isEmpty() && isTrimAfterPunct(out.back()))
            continue;
        const qsizetype n = out.size();
        // "hola,como" -> "hola, como"; la coma decimal ("1,5") no se toca.
        if (ch.isLetter() && n >= 2 && (out[n - 1] == u',' || out[n - 1] == u';') && !out[n - 2].isDigit())
            out.append(u' ');
        // "BC= DB" -> "BC = DB": el igual lleva espacio a ambos lados o a ninguno.
        if (ch == u'=' && n >= 1 && !out[n - 1].isSpace() && i + 1 < input.size() && input[i + 1].isSpace())
            out.append(u' ');
        else if (!ch.isSpace() && n >= 3 && out[n - 1] == u'=' && out[n - 2].isSpace())
            out.append(u' ');
        out.append(ch);
    }
    return out;
}

struct RunnerUpCandidate {
    qsizetype start = 0;
    qsizetype length = 0;
    QString replacement;
    double margin = 0.0;
};

QString correctLineInternal(const QString& rawLine,
                            const QVector<OcrCharHypothesis>& hyps,
                            QStringList* outAlts,
                            int maxAlts) {
    if (rawLine.isEmpty()) {
        if (outAlts)
            *outAlts = {};
        return rawLine;
    }

    const LexiconData& lex = spanishLexicon();
    const bool useHyps = (!hyps.isEmpty() && hyps.size() == rawLine.size());
    QString result = foldNonSpanishLatin(rawLine);
    QVector<RunnerUpCandidate> runnerUps;

    // Regla 1: corregir confusiones típicas en tokens numéricos/ecuaciones (S0->50, 3O->30, 1O0->100, 5l->51, 2B->28).
    // Se segmenta por operadores aritméticos y espacios; nunca se alteran variables aisladas (x, X, y, a, b, n).
    qsizetype i = 0;
    while (i < result.size()) {
        if (result[i].isSpace() || isEquationOperator(result[i])) {
            ++i;
            continue;
        }
        const qsizetype start = i;
        while (i < result.size() && !result[i].isSpace() && !isEquationOperator(result[i]))
            ++i;
        const qsizetype len = i - start;
        if (len >= 2) {
            const QString seg = result.mid(start, len);
            QString fixed = fixNumericSegment(seg);
            if (fixed == seg)
                fixed = tryFixDigitInSpanishWord(seg, lex);
            if (fixed != seg)
                result.replace(start, len, fixed);
        }
    }

    // Regla 2: corrección visual + léxico español en palabras alfabéticas puras (len 2..24).
    QVector<AlphaTokenSpan> tokens;
    i = 0;
    qsizetype hypShift = 0;
    while (i < result.size()) {
        if (!isSpanishAlpha(result[i])) {
            ++i;
            continue;
        }
        const qsizetype start = i;
        while (i < result.size() && isSpanishAlpha(result[i]))
            ++i;
        const qsizetype origLen = i - start;
        const qsizetype hypStart = start - hypShift;
        // Evitar corregir tokens pegados directamente a dígitos (p. ej. "2x", "30cm", "10a").
        const bool touchLeftDigit = (start > 0 && isWordDigit(result[start - 1]));
        const bool touchRightDigit = (i < result.size() && isWordDigit(result[i]));
        if (touchLeftDigit || touchRightDigit)
            continue;

        QString tok = result.mid(start, origLen);
        if (lex.loaded && origLen >= 2 && origLen <= kMaxLexiconLen) {
            const QString lower = tok.toLower();
            if (!lex.rankByWord.contains(lower) && !isProtectedTerm(lower)) {
                bool veryHighConf = false;
                if (useHyps && hypStart >= 0 && hypStart + origLen <= hyps.size()) {
                    veryHighConf = true;
                    for (qsizetype k = 0; k < origLen; ++k) {
                        if (hyps[hypStart + k].bestProb < kSkipAllCharsConf) {
                            veryHighConf = false;
                            break;
                        }
                    }
                }
                if (!veryHighConf) {
                    const auto accIt = lex.unambiguousAccentMap.constFind(lower);
                    if (accIt != lex.unambiguousAccentMap.cend()) {
                        tok = applyCasePattern(tok, accIt.value());
                        result.replace(start, origLen, tok);
                        const qsizetype delta = tok.size() - origLen;
                        i += delta;
                        hypShift += delta;
                    } else {
                        const qsizetype minLen = std::max<qsizetype>(2, origLen - 1);
                        const qsizetype maxLen = std::min<qsizetype>(kMaxLexiconLen, origLen + 1);
                        const uint32_t srcMask = wordLetterMask(lower);
                        const int maxMissing = useHyps ? 3 : 2;
                        QString bestWord;
                        double bestCost = 1e9;
                        int bestRank = 1'000'000;
                        QString secondWord;
                        double secondCost = 1e9;
                        int secondRank = 1'000'000;
                        const QVector<OcrCharHypothesis> emptyHyps;
                        const auto& activeHyps = useHyps ? hyps : emptyHyps;

                        for (qsizetype candLen = minLen; candLen <= maxLen; ++candLen) {
                            if (origLen == 2 && candLen != 2)
                                continue;
                            const bool lenDiff = (candLen != origLen);
                            const auto& bucket = lex.byLen[size_t(candLen)];
                            for (const LexEntry& entry : bucket) {
                                if (std::popcount(srcMask & ~entry.mask) > maxMissing
                                    || std::popcount(entry.mask & ~srcMask) > maxMissing) {
                                    continue;
                                }
                                if (lenDiff && !matchesModuloOneIndel(lower, entry.word))
                                    continue;
                                const int rank = entry.rank;
                                const double limit = (rank < kCommonRankLimit) ? kCommonMaxCost : kRareMaxCost;
                                const double searchCap = outAlts
                                    ? std::min(limit, bestCost + 0.35 + 1e-6)
                                    : std::min(limit, bestCost + 1e-6);
                                const double cost = weightedVisualEditDistance(
                                    lower, entry.word, activeHyps, hypStart, searchCap);
                                if (cost > limit + 1e-6)
                                    continue;
                                if (cost + 1e-6 < bestCost
                                    || (std::abs(cost - bestCost) <= 1e-6 && rank < bestRank)) {
                                    secondWord = bestWord;
                                    secondCost = bestCost;
                                    secondRank = bestRank;
                                    bestCost = cost;
                                    bestRank = rank;
                                    bestWord = entry.word;
                                } else if (outAlts && entry.word != bestWord
                                           && (cost + 1e-6 < secondCost
                                               || (std::abs(cost - secondCost) <= 1e-6 && rank < secondRank))) {
                                    secondCost = cost;
                                    secondRank = rank;
                                    secondWord = entry.word;
                                }
                            }
                        }

                        if (!bestWord.isEmpty()) {
                            const QString origTok = tok;
                            tok = applyCasePattern(origTok, bestWord);
                            result.replace(start, origLen, tok);
                            if (outAlts && !secondWord.isEmpty() && secondCost <= bestCost + 0.35 + 1e-6) {
                                runnerUps.append({start, tok.size(), applyCasePattern(origTok, secondWord),
                                                  std::max(0.0, secondCost - bestCost)});
                            }
                            const qsizetype delta = tok.size() - origLen;
                            i += delta;
                            hypShift += delta;
                        }
                    }
                }
            }
        }
        tokens.append({start, tok.size(), tok});
    }

    // Interrogativos/exclamativos tras '¿' o '¡'.
    for (qsizetype t = 0; t < tokens.size(); ++t) {
        if (!hasPrecedingOpenPunct(result, tokens[t].start, u'¿')
            && !hasPrecedingOpenPunct(result, tokens[t].start, u'¡')) {
            continue;
        }
        const QString accented = interrogativeWithAccent(tokens[t].text.toLower());
        if (!accented.isEmpty()) {
            const QString fixed = applyCasePattern(tokens[t].text, accented);
            if (fixed.size() == tokens[t].length) {
                result.replace(tokens[t].start, tokens[t].length, fixed);
                tokens[t].text = fixed;
            }
        }
    }

    // Bigramas de saludo y pregunta inequívocos (tras corrección individual para aprovechar
    // palabras recién corregidas, p. ej. "fodo" -> "todo" antes de evaluar "ben" -> "bien").
    auto isGreetingFollow = [&](qsizetype t, qsizetype tokEnd) {
        if (t + 1 == tokens.size())
            return true;
        const QString nextLower = tokens[t + 1].text.toLower();
        if (nextLower == QStringLiteral("todo") || nextLower == QStringLiteral("bien")
            || nextLower == QStringLiteral("hoy") || nextLower == QStringLiteral("amigo")
            || nextLower == QStringLiteral("amiga") || nextLower == QStringLiteral("amigos")
            || nextLower == QStringLiteral("tú") || nextLower == QStringLiteral("tu")
            || nextLower == QStringLiteral("usted") || nextLower == QStringLiteral("aquí")
            || nextLower == QStringLiteral("ahí") || nextLower == QStringLiteral("listo")
            || nextLower == QStringLiteral("lista")) {
            return true;
        }
        qsizetype p = tokEnd;
        while (p < result.size() && result[p].isSpace())
            ++p;
        return p < result.size() && (result[p] == u'?' || result[p] == u'!');
    };

    for (qsizetype t = 0; t < tokens.size(); ++t) {
        const QString currLower = tokens[t].text.toLower();
        const qsizetype tokEnd = tokens[t].start + tokens[t].length;

        // "¿estos bien?" / "¿estos?" al abrir pregunta.
        if (currLower == QStringLiteral("estos")
            && hasPrecedingOpenPunct(result, tokens[t].start, u'¿')
            && isGreetingFollow(t, tokEnd)) {
            const QString fixed = applyCasePattern(tokens[t].text, QStringLiteral("estás"));
            result.replace(tokens[t].start, tokens[t].length, fixed);
            tokens[t].text = fixed;
            continue;
        }

        if (t == 0)
            continue;
        const QString prevLower = tokens[t - 1].text.toLower();
        const bool inQ = insideQuestionClause(result, tokens[t].start);

        if (prevLower == QStringLiteral("cómo")
            || prevLower == QStringLiteral("dónde")
            || (inQ && (prevLower == QStringLiteral("como") || prevLower == QStringLiteral("donde")))) {
            if ((currLower == QStringLiteral("estos") || currLower == QStringLiteral("estas"))
                && (prevLower == QStringLiteral("cómo") || prevLower == QStringLiteral("dónde")
                    || isGreetingFollow(t, tokEnd))) {
                const QString fixed = applyCasePattern(tokens[t].text, QStringLiteral("estás"));
                result.replace(tokens[t].start, tokens[t].length, fixed);
                tokens[t].text = fixed;
            } else if (currLower == QStringLiteral("esta") && isGreetingFollow(t, tokEnd)) {
                const QString fixed = applyCasePattern(tokens[t].text, QStringLiteral("está"));
                result.replace(tokens[t].start, tokens[t].length, fixed);
                tokens[t].text = fixed;
            }
        } else if (prevLower == QStringLiteral("como") && currLower == QStringLiteral("estos")
                   && isGreetingFollow(t, tokEnd)) {
            // Sin "¿" ni tilde en "como", conserva "hola como estos fodo ben?" -> "hola como estas todo bien?".
            const QString fixed = applyCasePattern(tokens[t].text, QStringLiteral("estas"));
            result.replace(tokens[t].start, tokens[t].length, fixed);
            tokens[t].text = fixed;
        }

        // "todo"/"muy"/"está"/"estás"/"que"/"qué" + "ben"/"ven" (minúscula) -> "bien".
        if ((currLower == QStringLiteral("ben") || currLower == QStringLiteral("ven"))
            && !tokens[t].text.front().isUpper()
            && (prevLower == QStringLiteral("todo") || prevLower == QStringLiteral("muy")
                || prevLower == QStringLiteral("está") || prevLower == QStringLiteral("estas")
                || prevLower == QStringLiteral("estás") || prevLower == QStringLiteral("que")
                || prevLower == QStringLiteral("qué"))) {
            const QString fixed = applyCasePattern(tokens[t].text, QStringLiteral("bien"));
            result.replace(tokens[t].start, tokens[t].length, fixed);
            tokens[t].text = fixed;
        }
    }

    const QString primary = fixSpacing(result);
    if (outAlts) {
        outAlts->clear();
        const int cap = std::max(1, maxAlts);
        auto appendUnique = [&](const QString& cand) {
            const QString cleaned = cand.trimmed();
            if (!cleaned.isEmpty() && !outAlts->contains(cleaned) && outAlts->size() < cap)
                outAlts->append(cleaned);
        };
        appendUnique(primary);
        appendUnique(fixSpacing(rawLine));

        std::stable_sort(runnerUps.begin(), runnerUps.end(),
                         [](const RunnerUpCandidate& a, const RunnerUpCandidate& b) {
                             return a.margin < b.margin;
                         });
        for (const auto& ru : std::as_const(runnerUps)) {
            if (outAlts->size() >= cap)
                break;
            QString variant = result;
            variant.replace(ru.start, ru.length, ru.replacement);
            appendUnique(fixSpacing(variant));
        }
    }
    return primary;
}

} // namespace

const QHash<QString, int>& spanishLexiconRanks() {
    return spanishLexicon().rankByWord;
}

bool isProtectedSpanishTerm(const QString& lowerWord) {
    return isProtectedTerm(lowerWord);
}

QString correctRecognizedSpanishLine(const QString& rawLine,
                                     const QVector<OcrCharHypothesis>& hyps) {
    return correctLineInternal(rawLine, hyps, nullptr, 1);
}

QStringList spanishLineAlternatives(const QString& rawLine,
                                    const QVector<OcrCharHypothesis>& hyps,
                                    int maxAlts) {
    QStringList alts;
    correctLineInternal(rawLine, hyps, &alts, maxAlts);
    return alts;
}

} // namespace finily
