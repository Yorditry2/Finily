#include "engine/SpanishLineFusion.h"

#include "engine/SpanishTextCorrector.h"

#include <QHash>
#include <QSet>
#include <QVarLengthArray>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace finily {
namespace {

constexpr double kUnknownWordCost = 3.0;   // coste de una palabra que no está en el léxico…
constexpr double kUnknownLetterCost = 0.8; // …más este por cada letra
constexpr float kLookalikeWeight = 0.02f;  // parte de la probabilidad de una letra parecida
constexpr double kRankCost = 0.2;          // coste (logarítmico) de las palabras menos frecuentes
constexpr double kProbFloor = 1e-4;        // un trazo ambiguo no debe vetar una palabra entera
constexpr double kNoEvidence = -50.0;
constexpr int kMaxWordLen = 24;

QChar bareLetter(QChar ch) {
    switch (ch.unicode()) {
    case u'á': return u'a';
    case u'é': return u'e';
    case u'í': return u'i';
    case u'ó': return u'o';
    case u'ú':
    case u'ü': return u'u';
    default: return ch;
    }
}

QString bareWord(const QString& text) {
    QString out = text.toLower();
    for (QChar& ch : out)
        ch = bareLetter(ch);
    return out;
}

bool isLetter(QChar ch) {
    const ushort u = bareLetter(ch.toLower()).unicode();
    return (u >= u'a' && u <= u'z') || u == u'ñ';
}

// Dígitos que el modelo confunde con letras dentro de una palabra.
QString lettersForDigit(QChar ch) {
    switch (ch.unicode()) {
    case u'0': return QStringLiteral("o");
    case u'1': return QStringLiteral("il");
    case u'2': return QStringLiteral("z");
    case u'3': return QStringLiteral("e");
    case u'4': return QStringLiteral("a");
    case u'5': return QStringLiteral("s");
    case u'6': return QStringLiteral("bg");
    case u'7': return QStringLiteral("t");
    case u'8': return QStringLiteral("b");
    case u'9': return QStringLiteral("gq");
    default: return {};
    }
}

// Letras que el modelo confunde de forma sistemática en letra manuscrita.
QString lookalikes(QChar ch) {
    switch (ch.unicode()) {
    case u'a': return QStringLiteral("oue");
    case u'b': return QStringLiteral("lh6");
    case u'c': return QStringLiteral("eC");
    case u'd': return QStringLiteral("a");
    case u'e': return QStringLiteral("cl");
    case u'g': return QStringLiteral("yq9");
    case u'h': return QStringLiteral("nbk");
    case u'i': return QStringLiteral("rl1jt");
    case u'j': return QStringLiteral("yi");
    case u'l': return QStringLiteral("it1Ie");
    case u'm': return QStringLiteral("nw");
    case u'n': return QStringLiteral("umrvñ");
    case u'ñ': return QStringLiteral("n");
    case u'o': return QStringLiteral("a0cu");
    case u'p': return QStringLiteral("fP");
    case u'q': return QStringLiteral("g9");
    case u'r': return QStringLiteral("vni");
    case u's': return QStringLiteral("5az");
    case u't': return QStringLiteral("lf+i");
    case u'u': return QStringLiteral("vna");
    case u'v': return QStringLiteral("ur");
    case u'x': return QStringLiteral("kX");
    case u'z': return QStringLiteral("2s");
    default: return {};
    }
}

uint32_t letterMask(const QString& word) {
    uint32_t mask = 0;
    for (const QChar ch : word) {
        const ushort u = ch.unicode();
        mask |= uint32_t(1) << ((u >= u'a' && u <= u'z') ? u - u'a' : 26);
    }
    return mask;
}

struct BareEntry {
    QString bare;
    uint32_t mask = 0;
};

// Léxico agrupado por forma sin tildes, que es como se compara con la tinta.
struct BareLexicon {
    QHash<QString, QStringList> spellings;
    QHash<QString, int> rank;
    QVector<QVector<BareEntry>> byLen = QVector<QVector<BareEntry>>(kMaxWordLen + 1);
};

const BareLexicon& bareLexicon() {
    static const BareLexicon lexicon = [] {
        BareLexicon lex;
        const QHash<QString, int>& ranks = spanishLexiconRanks();
        for (auto it = ranks.cbegin(); it != ranks.cend(); ++it) {
            const QString bare = bareWord(it.key());
            if (bare.isEmpty() || bare.size() > kMaxWordLen)
                continue;
            QStringList& forms = lex.spellings[bare];
            if (forms.isEmpty())
                lex.byLen[bare.size()].append({bare, letterMask(bare)});
            forms.append(it.key());
            const auto known = lex.rank.constFind(bare);
            if (known == lex.rank.cend() || it.value() < known.value())
                lex.rank.insert(bare, it.value());
        }
        for (QStringList& forms : lex.spellings) {
            std::sort(forms.begin(), forms.end(), [&](const QString& a, const QString& b) {
                return ranks.value(a) < ranks.value(b);
            });
        }
        return lex;
    }();
    return lexicon;
}

int editDistance(const QString& a, const QString& b, int limit) {
    std::array<int, kMaxWordLen + 1> row{};
    const int n = int(b.size());
    for (int j = 0; j <= n; ++j)
        row[size_t(j)] = j;
    for (int i = 1; i <= int(a.size()); ++i) {
        int diag = row[0];
        row[0] = i;
        int rowMin = i;
        for (int j = 1; j <= n; ++j) {
            const int up = row[size_t(j)];
            row[size_t(j)] = std::min({up + 1, row[size_t(j - 1)] + 1,
                                       diag + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diag = up;
            rowMin = std::min(rowMin, row[size_t(j)]);
        }
        if (rowMin > limit)
            return limit + 1;
    }
    return row[size_t(n)];
}

double wordCost(const QString& bare) {
    const BareLexicon& lex = bareLexicon();
    const auto it = lex.rank.constFind(bare);
    if (it == lex.rank.cend())
        return kUnknownWordCost + kUnknownLetterCost * double(bare.size());
    return kRankCost * std::log1p(it.value() / 50.0);
}

struct Emission {
    QChar ch;
    double step = 0.0;
    double prob = 0.0;
};

class ReadingView {
public:
    ReadingView(const CtcReading& reading, const QHash<QChar, QVector<int>>& classesOf)
        : m_reading(reading), m_classesOf(classesOf) {}

    int steps() const { return m_reading.steps; }
    double xAt(double step) const { return m_reading.xOrigin + step * m_reading.xPerStep; }
    double stepAt(double x) const { return (x - m_reading.xOrigin) / m_reading.xPerStep; }

    // Verosimilitud CTC de `word` en los pasos [from, to). Con `exact`, distingue las tildes.
    double score(const QString& word, int from, int to, bool exact = false) const {
        const int n = int(word.size());
        const int len = to - from;
        if (len <= 0 || n == 0)
            return kNoEvidence;
        QVarLengthArray<const float*, 64> emission(n);
        for (int i = 0; i < n; ++i)
            emission[i] = column(word[i], exact);
        QVarLengthArray<double, 130> state(2 * n + 1), next(2 * n + 1);
        std::fill(state.begin(), state.end(), 0.0);
        state[0] = blank(from);
        state[1] = emission[0][from];
        double logSum = 0.0;
        for (int t = from + 1; t < to; ++t) {
            double total = 0.0;
            for (int k = 0; k <= 2 * n; ++k) {
                double v = state[k];
                if (k > 0)
                    v += state[k - 1];
                if ((k & 1) && k >= 3 && word[k / 2] != word[k / 2 - 1])
                    v += state[k - 2];
                v *= (k & 1) ? double(emission[k / 2][t]) : blank(t);
                next[k] = v;
                total += v;
            }
            if (total <= 0.0)
                return kNoEvidence;
            logSum += std::log(total);
            for (int k = 0; k <= 2 * n; ++k)
                state[k] = next[k] / total;
        }
        return logSum + std::log(std::max(state[2 * n] + state[2 * n - 1], 1e-12));
    }

private:
    double blank(int t) const {
        return std::max(double(m_reading.probs[size_t(t) * size_t(m_reading.classes)]), kProbFloor);
    }

    const float* column(QChar ch, bool exact) const {
        std::vector<float>& col = (exact ? m_exact : m_merged)[ch];
        if (col.empty()) {
            col.assign(size_t(m_reading.steps), 0.0f);
            QString forms(ch);
            if (!exact) {
                switch (ch.unicode()) {
                case u'a': forms = QStringLiteral("aá"); break;
                case u'e': forms = QStringLiteral("eé"); break;
                case u'i': forms = QStringLiteral("ií"); break;
                case u'o': forms = QStringLiteral("oó"); break;
                case u'u': forms = QStringLiteral("uúü"); break;
                default: break;
                }
            }
            QSet<int> classes;
            for (const QChar form : std::as_const(forms)) {
                for (const QChar cased : {form, form.toUpper()}) {
                    for (const int c : m_classesOf.value(cased))
                        classes.insert(c);
                }
            }
            QVector<int> lookalike;
            QVector<int> tildeLike;
            if (!exact) {
                for (const QChar form : lookalikes(ch)) {
                    if ((ch == u'ñ' && form == u'n') || (ch == u'n' && form == u'ñ'))
                        tildeLike += m_classesOf.value(form);
                    else
                        lookalike += m_classesOf.value(form);
                }
            }
            for (int t = 0; t < m_reading.steps; ++t) {
                float sum = 0.0f;
                for (const int c : std::as_const(classes))
                    sum += m_reading.probs[size_t(t) * size_t(m_reading.classes) + size_t(c)];
                if (!lookalike.isEmpty()) {
                    float other = 0.0f;
                    for (const int c : std::as_const(lookalike))
                        other += m_reading.probs[size_t(t) * size_t(m_reading.classes) + size_t(c)];
                    sum += kLookalikeWeight * other;
                }
                if (!tildeLike.isEmpty()) {
                    float other = 0.0f;
                    for (const int c : std::as_const(tildeLike))
                        other += m_reading.probs[size_t(t) * size_t(m_reading.classes) + size_t(c)];
                    sum += 0.15f * other;
                }
                col[size_t(t)] = std::max(sum, float(kProbFloor));
            }
        }
        return col.data();
    }

    const CtcReading& m_reading;
    const QHash<QChar, QVector<int>>& m_classesOf;
    mutable QHash<QChar, std::vector<float>> m_merged;
    mutable QHash<QChar, std::vector<float>> m_exact;
};

std::vector<Emission> greedyDecode(const CtcReading& reading, const QVector<QString>& vocab,
                                   double* confidence) {
    std::vector<Emission> out;
    int previous = 0;
    double probSum = 0.0;
    int count = 0;
    for (int t = 0; t < reading.steps; ++t) {
        const float* row = reading.probs.data() + size_t(t) * size_t(reading.classes);
        const int best = int(std::max_element(row, row + reading.classes) - row);
        if (best != 0 && best != previous && best < vocab.size()) {
            // El diccionario trae ligaduras ("ﬁ") y variantes de ancho: se pasan a letras normales,
            // salvo los signos volados, que la normalización convertiría en cifras.
            const QString raw = vocab.at(best);
            const bool volado = raw.contains(u'²') || raw.contains(u'³') || raw.contains(u'¹')
                                || raw.contains(u'º') || raw.contains(u'ª') || raw.contains(u'″');
            const QString token = volado ? raw : raw.normalized(QString::NormalizationForm_KC);
            for (const QChar ch : token)
                out.push_back({ch, double(t), double(row[best])});
            probSum += double(row[best]);
            ++count;
        }
        previous = best;
    }
    if (confidence)
        *confidence = count > 0 ? probSum / count : 0.0;
    return out;
}

// Palabras del léxico a pocas letras de distancia.
void addNeighbours(const QString& word, QSet<QString>& out) {
    const BareLexicon& lex = bareLexicon();
    const int n = int(word.size());
    const int limit = n <= 3 ? 1 : n <= 7 ? 2 : 3;
    const uint32_t mask = letterMask(word);
    for (int len = std::max(2, n - limit); len <= std::min(kMaxWordLen, n + limit); ++len) {
        for (const BareEntry& entry : lex.byLen[len]) {
            if (std::popcount(mask & ~entry.mask) > limit || std::popcount(entry.mask & ~mask) > limit)
                continue;
            if (editDistance(word, entry.bare, limit) <= limit)
                out.insert(entry.bare);
        }
    }
}

// "lasuma" -> "la suma": solo se parte tras una palabra corta que suele quedar pegada.
void addSplits(const QString& word, QSet<QString>& out) {
    static const QStringList kGlue = {
        QStringLiteral("la"), QStringLiteral("el"), QStringLiteral("los"), QStringLiteral("las"),
        QStringLiteral("de"), QStringLiteral("del"), QStringLiteral("en"), QStringLiteral("un"),
        QStringLiteral("una"), QStringLiteral("con"), QStringLiteral("por"), QStringLiteral("que"),
        QStringLiteral("es"), QStringLiteral("su"), QStringLiteral("al"), QStringLiteral("y"),
    };
    const BareLexicon& lex = bareLexicon();
    for (const QString& head : kGlue) {
        if (word.size() >= head.size() + 3 && word.startsWith(head)
            && lex.rank.contains(word.mid(head.size()))) {
            out.insert(head + u' ' + word.mid(head.size()));
        }
    }
}

// "opac dad" -> "opacidad": entre dos trozos se perdió, como mucho, una letra. Vacío si no hay palabra.
QString joinedWord(const QString& head, const QString& tail) {
    const BareLexicon& lex = bareLexicon();
    const QString joined = head + tail;
    if (joined.size() < 5 || (lex.rank.contains(head) && lex.rank.contains(tail)))
        return {};
    if (lex.rank.contains(joined))
        return joined;
    if (joined.size() < 7 || joined.size() >= kMaxWordLen || head.size() < 3 || tail.size() < 3)
        return {};
    QString best;
    int bestRank = 0;
    for (const int len : {int(joined.size()), int(joined.size()) + 1}) {
        for (const BareEntry& entry : lex.byLen[len]) {
            if (editDistance(joined, entry.bare, 1) > 1)
                continue;
            const int rank = lex.rank.value(entry.bare);
            if (best.isEmpty() || rank < bestRank) {
                best = entry.bare;
                bestRank = rank;
            }
        }
    }
    return best;
}

// "Discriminan+e" -> "Discriminante": un «+» dentro de una palabra conocida es el cruce de una «t».
void restoreCrossedT(std::vector<Emission>& line) {
    for (size_t i = 1; i + 1 < line.size(); ++i) {
        if (line[i].ch != u'+' || !isLetter(line[i - 1].ch) || !isLetter(line[i + 1].ch))
            continue;
        QString word(u't');
        for (size_t k = i; k-- > 0 && isLetter(line[k].ch);)
            word.prepend(line[k].ch);
        for (size_t k = i + 1; k < line.size() && isLetter(line[k].ch); ++k)
            word.append(line[k].ch);
        if (word.size() >= 4 && bareLexicon().rank.contains(bareWord(word)))
            line[i].ch = u't';
    }
}

QString withCaseOf(const QString& source, const QString& lower) {
    if (source.size() > 1 && source == source.toUpper() && source != source.toLower())
        return lower.toUpper();
    if (source.front().isUpper())
        return lower.front().toUpper() + lower.mid(1);
    return lower;
}

double phraseCost(const QString& bare) {
    double cost = 0.0;
    for (const QString& part : bare.split(u' ', Qt::SkipEmptyParts))
        cost += wordCost(part);
    return cost;
}

void applyColonHints(std::vector<Emission>& line, const ReadingView& view, const LineInkHints& hints) {
    for (const double colonX : hints.colonXs) {
        std::vector<Emission> kept;
        for (const Emission& e : line) {
            const bool overColon = std::abs(view.xAt(e.step) - colonX) <= hints.tolerance;
            const bool colonLike = e.ch == u'i' || e.ch == u'I' || e.ch == u'l' || e.ch == u'L'
                                   || e.ch == u'1' || e.ch == u'!' || e.ch == u'¡';
            if (!overColon || (e.ch.isLetterOrNumber() && !colonLike) || e.ch.isSpace())
                kept.push_back(e);
        }
        const double step = view.stepAt(colonX);
        auto at = std::find_if(kept.begin(), kept.end(), [&](const Emission& e) { return e.step > step; });
        kept.insert(at, {u':', step, 1.0});
        line = std::move(kept);
    }
}

bool isAccentAmbiguousShortWord(const QString& bare) {
    static const QSet<QString> kWords = {
        QStringLiteral("esta"), QStringLiteral("como"), QStringLiteral("que"),
        QStringLiteral("mas"), QStringLiteral("si"), QStringLiteral("se"),
        QStringLiteral("el"), QStringLiteral("tu"), QStringLiteral("mi"),
        QStringLiteral("de"), QStringLiteral("te"), QStringLiteral("solo"),
        QStringLiteral("donde"), QStringLiteral("cuando"), QStringLiteral("quien"),
        QStringLiteral("cual"), QStringLiteral("cuanto"),
    };
    return kWords.contains(bare);
}

} // namespace

bool isReadingConclusive(const CtcReading& reading, const QVector<QString>& vocab) {
    double confidence = 0.0;
    const std::vector<Emission> line = greedyDecode(reading, vocab, &confidence);
    if (line.empty() || confidence < 0.97)
        return false;
    QString word;
    int words = 0;
    const auto known = [&] {
        if (word.isEmpty())
            return true;
        const QString bare = bareWord(word);
        if (isAccentAmbiguousShortWord(bare))
            return false;
        const bool ok = wordCost(bare) < kUnknownWordCost || isProtectedSpanishTerm(bare);
        words += word.size() > 1;
        word.clear();
        return ok;
    };
    for (size_t i = 0; i < line.size(); ++i) {
        const Emission& e = line[i];
        if (e.prob < 0.85)
            return false;
        if (e.ch.isDigit()) {
            const bool adjLetter = (i > 0 && isLetter(line[i - 1].ch))
                                   || (i + 1 < line.size() && isLetter(line[i + 1].ch));
            if (adjLetter || e.prob < 0.96)
                return false;
            if (!known())
                return false;
            continue;
        }
        if (isLetter(e.ch))
            word.append(e.ch);
        else if (!known())
            return false;
    }
    return known() && words > 0;
}

FusedLine fuseSpanishReadings(const std::vector<CtcReading>& readings, const QVector<QString>& vocab,
                              const LineInkHints& hints, int maxAlts) {
    FusedLine result;
    if (readings.empty())
        return result;

    QHash<QChar, QVector<int>> classesOf;
    for (int c = 1; c < vocab.size() && c < readings.front().classes; ++c) {
        if (vocab[c].size() == 1)
            classesOf[vocab[c].front()].append(c);
    }

    std::vector<ReadingView> views;
    std::vector<std::vector<Emission>> lines;
    double confidenceSum = 0.0;
    for (const CtcReading& reading : readings) {
        double confidence = 0.0;
        views.emplace_back(reading, classesOf);
        lines.push_back(greedyDecode(reading, vocab, &confidence));
        restoreCrossedT(lines.back());
        applyColonHints(lines.back(), views.back(), hints);
        confidenceSum += confidence;
    }
    result.confidence = confidenceSum / double(readings.size());

    const BareLexicon& lex = bareLexicon();
    struct Candidate {
        double score = 0.0;
        QString text;
    };
    std::vector<Candidate> candidates;

    for (size_t v = 0; v < views.size(); ++v) {
        const std::vector<Emission>& line = lines[v];
        const int count = int(line.size());
        QString text;
        for (int i = 0; i < count;) {
            if (!isLetter(line[size_t(i)].ch) && !line[size_t(i)].ch.isDigit()) {
                text.append(line[size_t(i++)].ch);
                continue;
            }
            int end = i;
            int letters = 0;
            while (end < count && (isLetter(line[size_t(end)].ch) || line[size_t(end)].ch.isDigit()))
                letters += isLetter(line[size_t(end++)].ch);
            const int digits = end - i - letters;

            // "B inomio" -> "Binomio": el hueco entre dos trozos que solo juntos son palabra.
            if (digits == 0 && end + 1 < count && line[size_t(end)].ch == u' ') {
                int nextEnd = end + 1;
                while (nextEnd < count && isLetter(line[size_t(nextEnd)].ch))
                    ++nextEnd;
                QString head, tail;
                for (int k = i; k < end; ++k)
                    head.append(line[size_t(k)].ch);
                for (int k = end + 1; k < nextEnd; ++k)
                    tail.append(line[size_t(k)].ch);
                const bool followedByDigit = nextEnd < count && line[size_t(nextEnd)].ch.isDigit();
                const QString joined = tail.isEmpty() || followedByDigit
                                           ? QString()
                                           : joinedWord(bareWord(head), bareWord(tail));
                if (!joined.isEmpty()) {
                    const QString spelled = lex.spellings.value(joined).first();
                    text.append(withCaseOf(head.size() > 1 ? head : head + tail, spelled));
                    i = nextEnd;
                    continue;
                }
            }

            QString token;
            for (int k = i; k < end; ++k)
                token.append(line[size_t(k)].ch);
            const bool digitInWord = digits == 1 && letters >= 3;
            if ((digits > 0 && !digitInWord) || token.size() < 2 || token.size() > kMaxWordLen) {
                text.append(token);
                i = end;
                continue;
            }

            // Franja de tinta de la palabra, común a todas las lecturas.
            const double fromStep = i == 0 ? line[size_t(i)].step - 3.0
                                           : (line[size_t(i - 1)].step + line[size_t(i)].step) * 0.5 + 0.01;
            const double toStep = end == count ? line[size_t(end - 1)].step + 3.0
                                               : (line[size_t(end - 1)].step + line[size_t(end)].step) * 0.5;
            const double fromX = views[v].xAt(fromStep);
            const double toX = views[v].xAt(toStep);
            i = end;

            QSet<QString> read;
            const QString own = bareWord(token);
            if (digits == 0) {
                read.insert(own);
            } else {
                for (int k = 0; k < own.size(); ++k) {
                    for (const QChar letter : lettersForDigit(own[k])) {
                        QString fixed = own;
                        fixed[k] = letter;
                        read.insert(fixed);
                    }
                }
            }
            QVarLengthArray<std::pair<int, int>, 8> windows;
            bool sameCapitals = token == token.toUpper();
            bool allClear = digits == 0 && views.size() > 1; // todas la leen igual y sin dudar
            for (size_t w = 0; w < views.size(); ++w) {
                const int from = std::max(0, int(std::ceil(views[w].stepAt(fromX))));
                const int to = std::min(views[w].steps(), int(std::floor(views[w].stepAt(toX))) + 1);
                windows.append({from, to});
                QString other;
                for (const Emission& e : lines[w]) {
                    if (e.step >= from && e.step < to) {
                        other.append(e.ch);
                        allClear = allClear && e.prob >= 0.9;
                    }
                }
                allClear = allClear && bareWord(other) == own;
                if (other.size() > 1 && other.size() <= kMaxWordLen
                    && std::all_of(other.cbegin(), other.cend(), isLetter)) {
                    read.insert(bareWord(other));
                    sameCapitals = sameCapitals && other == other.toUpper();
                }
            }

            // "AB", "ABC": nombres de segmentos y figuras, y abreviaturas técnicas protegidas.
            const bool isProtected = (digits == 0 && isProtectedSpanishTerm(token.toLower()));
            const bool isLabel = isProtected || (digits == 0 && sameCapitals && token.size() <= 3);
            if (isProtected) {
                text.append(token);
                continue;
            }
            QSet<QString> options = read;
            if (!isLabel && !(allClear && lex.rank.contains(own))) {
                for (const QString& word : std::as_const(read)) {
                    addNeighbours(word, options);
                    addSplits(word, options);
                }
            }
            const auto evidence = [&](const QString& word, bool exact) {
                double sum = 0.0;
                for (size_t w = 0; w < views.size(); ++w)
                    sum += views[w].score(word, windows[qsizetype(w)].first, windows[qsizetype(w)].second, exact);
                return sum / double(views.size());
            };
            QString best;
            double bestScore = -1e18;
            for (const QString& option : std::as_const(options)) {
                if (digits > 0 && option.size() != token.size())
                    continue; // "5grados" no pierde su cifra
                const double score = evidence(option, false) - (isLabel ? 0.0 : phraseCost(option));
                if (score > bestScore || (score == bestScore && option < best)) {
                    bestScore = score;
                    best = option;
                }
            }
            if (digits > 0 && !lex.rank.contains(best)) {
                text.append(token);
                continue;
            }
            // Tildes: si el léxico admite varias formas (esta/está), decide la tinta.
            const QStringList spellings = lex.spellings.value(best);
            QString spelled = spellings.isEmpty() ? best : spellings.first();
            if (spellings.size() > 1 && !isLabel) {
                double top = -1e18;
                const QHash<QString, int>& ranks = spanishLexiconRanks();
                for (const QString& form : spellings) {
                    const double score = evidence(form, true) - kRankCost * std::log1p(ranks.value(form) / 50.0);
                    if (score > top) {
                        top = score;
                        spelled = form;
                    }
                }
            }
            if (isLabel)
                spelled = best;
            else if (spellings.isEmpty() && best == own)
                spelled = token.toLower(); // palabra desconocida: se conserva como se leyó
            text.append(withCaseOf(token, spelled));
        }

        // Puntuación del renglón completo, para elegir entre lecturas con distinto troceado.
        QString plain;
        for (const QChar ch : bareWord(text)) {
            if (classesOf.contains(ch) || classesOf.contains(ch.toUpper()))
                plain.append(ch);
        }
        plain = plain.trimmed();
        double score = 0.0;
        for (const ReadingView& view : views)
            score += view.score(plain, 0, view.steps());
        score /= double(views.size());
        QString word;
        for (const QChar ch : bareWord(text) + u' ') {
            if (isLetter(ch)) {
                word.append(ch);
            } else {
                if (word.size() > 1)
                    score -= wordCost(word);
                word.clear();
            }
        }
        candidates.push_back({score, text.simplified()});
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    result.text = candidates.front().text;
    const auto addAlternative = [&](const QString& text) {
        if (!text.isEmpty() && !result.alternatives.contains(text) && result.alternatives.size() < maxAlts)
            result.alternatives.append(text);
    };
    for (const Candidate& candidate : candidates)
        addAlternative(candidate.text);
    QString raw;
    for (const Emission& e : lines.front())
        raw.append(e.ch);
    addAlternative(raw.simplified());
    return result;
}

} // namespace finily
