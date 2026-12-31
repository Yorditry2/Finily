#include "MathOcrEngine.h"
#include "MathOcrInternal.h"

#include "core/Utils.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace finily {
namespace {

bool isAsciiAlpha(QChar ch) {
    const ushort u = ch.unicode();
    return (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z');
}

bool isTextOrEnvCommand(const QString& cmd) {
    return cmd == QLatin1String("\\text") || cmd == QLatin1String("\\mathrm")
           || cmd == QLatin1String("\\mathbf") || cmd == QLatin1String("\\mathit")
           || cmd == QLatin1String("\\mathsf") || cmd == QLatin1String("\\mathtt")
           || cmd == QLatin1String("\\operatorname") || cmd == QLatin1String("\\begin")
           || cmd == QLatin1String("\\end");
}

// Elimina `\left.` y `\right.` huérfanos o desbalanceados preservando pares válidos (p.ej. `\left. f \right|`).
QString cleanOrphanedLeftRight(const QString& s) {
    if (!s.contains(QLatin1String("\\left")) && !s.contains(QLatin1String("\\right")))
        return s;

    struct TokenSpan {
        qsizetype pos = 0;
        qsizetype len = 0;
        bool isDot = false;
    };

    QVector<TokenSpan> leftStack;
    QVector<std::pair<qsizetype, qsizetype>> removals;
    const qsizetype n = s.size();

    for (qsizetype i = 0; i < n;) {
        if (s[i] != u'\\') {
            ++i;
            continue;
        }
        if (i + 1 >= n)
            break;
        if (!isAsciiAlpha(s[i + 1])) {
            i += 2;
            continue;
        }
        qsizetype j = i + 1;
        while (j < n && isAsciiAlpha(s[j]))
            ++j;
        const QStringView cmd = QStringView(s).sliced(i, j - i);
        if (cmd == QLatin1String("\\left") || cmd == QLatin1String("\\right")) {
            qsizetype k = j;
            while (k < n && s[k].isSpace())
                ++k;
            const bool isDot = (k < n && s[k] == u'.');
            const qsizetype spanLen = isDot ? (k + 1 - i) : (j - i);
            if (cmd == QLatin1String("\\left")) {
                leftStack.append({i, spanLen, isDot});
            } else {
                if (!leftStack.isEmpty()) {
                    leftStack.removeLast();
                } else {
                    removals.append({i, spanLen});
                }
            }
            i = isDot ? (k + 1) : j;
        } else {
            i = j;
        }
    }

    for (const TokenSpan& unmatched : leftStack) {
        removals.append({unmatched.pos, unmatched.len});
    }

    if (removals.isEmpty())
        return s;

    std::sort(removals.begin(), removals.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    QString out = s;
    for (const auto& [pos, len] : removals)
        out.replace(pos, len, QStringLiteral(" "));
    return out;
}

// Si faltan llaves de cierre `}` al final de una expresión simple, las completa,
// y descarta llaves `}` sobrantes cuando la profundidad bajaría de cero.
QString balanceClosingBraces(const QString& s) {
    int depth = 0;
    QString out;
    out.reserve(s.size() + 4);
    const qsizetype n = s.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QChar ch = s[i];
        if (ch == u'\\') {
            out.append(ch);
            if (i + 1 < n)
                out.append(s[++i]);
            continue;
        }
        if (ch == u'{') {
            ++depth;
            out.append(ch);
        } else if (ch == u'}') {
            if (depth > 0) {
                --depth;
                out.append(ch);
            }
        } else {
            out.append(ch);
        }
    }
    if (depth > 0 && depth <= 6)
        out.append(QString(depth, u'}'));
    return out;
}

bool isOperandEdgeChar(QChar ch) {
    return ch.isDigit() || isAsciiAlpha(ch) || ch == u')' || ch == u']' || ch == u'}'
           || ch == u'(' || ch == u'[' || ch == u'{' || ch == u'\\';
}

QString replaceLatexTokenSafely(const QString& latex,
                                const QString& from,
                                bool fromIsCmd,
                                const QString& to,
                                bool toIsCmd) {
    const qsizetype n = latex.size();
    QString out;
    out.reserve(n + 16);
    bool replaced = false;

    for (qsizetype i = 0; i < n;) {
        const QChar ch = latex[i];
        if (ch == u'\\') {
            if (i + 1 < n && isAsciiAlpha(latex[i + 1])) {
                qsizetype j = i + 1;
                while (j < n && isAsciiAlpha(latex[j]))
                    ++j;
                const QString cmd = latex.mid(i, j - i);
                if (isTextOrEnvCommand(cmd)) {
                    out.append(cmd);
                    qsizetype k = j;
                    while (k < n && latex[k].isSpace()) {
                        out.append(latex[k]);
                        ++k;
                    }
                    if (k < n && latex[k] == u'{') {
                        int depth = 0;
                        while (k < n) {
                            const QChar c = latex[k];
                            out.append(c);
                            if (c == u'\\' && k + 1 < n) {
                                out.append(latex[k + 1]);
                                k += 2;
                                continue;
                            }
                            if (c == u'{')
                                ++depth;
                            else if (c == u'}') {
                                --depth;
                                if (depth == 0) {
                                    ++k;
                                    break;
                                }
                            }
                            ++k;
                        }
                    }
                    i = k;
                    continue;
                }
                if (fromIsCmd && cmd == from) {
                    out.append(to);
                    if (j < n && (isAsciiAlpha(latex[j]) || latex[j].isDigit()))
                        out.append(u' ');
                    replaced = true;
                } else {
                    out.append(cmd);
                }
                i = j;
            } else if (i + 1 < n) {
                out.append(latex.mid(i, 2));
                i += 2;
            } else {
                out.append(ch);
                ++i;
            }
            continue;
        }

        if (!fromIsCmd && ch == from[0]) {
            bool allow = true;
            if (from == QLatin1String("x") && to == QLatin1String("\\times")) {
                // Evitar convertir `x^{2}` o `x + 1` en `\times^{2}` o `\times + 1`:
                // solo proponer `\times` cuando `x` actúa entre operandos o está aislado.
                qsizetype prev = i - 1;
                while (prev >= 0 && latex[prev].isSpace())
                    --prev;
                qsizetype next = i + 1;
                while (next < n && latex[next].isSpace())
                    ++next;
                const bool standalone = (prev < 0 && next >= n);
                const bool hasScript = (next < n && (latex[next] == u'^' || latex[next] == u'_'));
                const bool betweenOperands = (prev >= 0 && next < n
                                              && isOperandEdgeChar(latex[prev])
                                              && isOperandEdgeChar(latex[next])
                                              && latex[next] != u')' && latex[next] != u']'
                                              && latex[next] != u'}');
                allow = !hasScript && (standalone || betweenOperands);
            }

            if (allow) {
                if (toIsCmd && !out.isEmpty() && out.back() == u'\\') {
                    out.append(ch);
                } else {
                    out.append(to);
                    if (toIsCmd && i + 1 < n && isAsciiAlpha(latex[i + 1]))
                        out.append(u' ');
                    replaced = true;
                }
                ++i;
                continue;
            }
        }

        out.append(ch);
        ++i;
    }

    if (!replaced)
        return {};
    return MathOcrEngine::cleanRecognizedLatex(out);
}

struct ConfusableRule {
    const char* from;
    const char* to;
    bool fromIsCmd;
    bool toIsCmd;
};

// Griego/operador -> Latino primero (mayor prioridad cuando el modelo sobre-predice griego),
// pares griegos altamente confusables (`\theta` <-> `\phi`/`\varphi`), seguido de Latino -> Griego.
constexpr std::array<ConfusableRule, 29> kConfusableRules = {{
    {"\\theta", "\\phi", true, true},
    {"\\theta", "\\varphi", true, true},
    {"\\vartheta", "\\phi", true, true},
    {"\\phi", "\\theta", true, true},
    {"\\varphi", "\\theta", true, true},
    {"\\phi", "\\varphi", true, true},
    {"\\varphi", "\\phi", true, true},
    {"\\emptyset", "\\phi", true, true},
    {"\\varnothing", "\\phi", true, true},
    {"\\alpha", "a", true, false},
    {"\\nu", "v", true, false},
    {"\\rho", "p", true, false},
    {"\\eta", "n", true, false},
    {"\\mu", "u", true, false},
    {"\\omega", "w", true, false},
    {"\\kappa", "k", true, false},
    {"\\gamma", "r", true, false},
    {"\\chi", "x", true, false},
    {"\\times", "x", true, false},
    {"a", "\\alpha", false, true},
    {"v", "\\nu", false, true},
    {"p", "\\rho", false, true},
    {"n", "\\eta", false, true},
    {"u", "\\mu", false, true},
    {"w", "\\omega", false, true},
    {"k", "\\kappa", false, true},
    {"r", "\\gamma", false, true},
    {"x", "\\times", false, true},
    {"x", "\\chi", false, true},
}};

QString sanitizeBiasTokenKey(const QString& tok) {
    QString k = tok;
    k.replace(u'\\', QStringLiteral("cmd_"));
    return k;
}

QString biasSettingsKey(const QString& fromToken, const QString& toToken) {
    return QStringLiteral("mathOcr/bias/%1__%2")
        .arg(sanitizeBiasTokenKey(fromToken), sanitizeBiasTokenKey(toToken));
}

// Detecta alternativas secundarias "ruido" (símbolos rarísimos ausentes en `primary` o choques de operadores).
bool isNoisyAlternative(const QString& cand, const QString& primary) {
    static const QStringList kRareCommands = {
        QStringLiteral("\\dagger"),   QStringLiteral("\\ddagger"),
        QStringLiteral("\\bot"),      QStringLiteral("\\top"),
        QStringLiteral("\\clubsuit"), QStringLiteral("\\spadesuit"),
        QStringLiteral("\\diamondsuit"), QStringLiteral("\\heartsuit"),
        QStringLiteral("\\bowtie"),   QStringLiteral("\\amalg"),
        QStringLiteral("\\wr"),       QStringLiteral("\\propto"),
    };
    for (const QString& cmd : kRareCommands) {
        if (cand.contains(cmd) && !primary.contains(cmd))
            return true;
    }
    // Evitar choques de operador binario sin sentido (`\times +`, `+\times`, `\cdot +`, etc.)
    static const QRegularExpression badOpClashRe(
        QStringLiteral(R"((?:\\times|\\cdot)\s*[+\-=]|[+\-=]\s*(?:\\times|\\cdot)(?![A-Za-z]))"));
    if (badOpClashRe.match(cand).hasMatch() && !badOpClashRe.match(primary).hasMatch())
        return true;
    return false;
}

// Aplica todas las conversiones Griego -> Latino presentes en `latex` (p.ej. `\alpha^{\eta}` -> `a^{n}`).
QString replaceAllGreekConfusables(const QString& latex) {
    QString cur = latex;
    int changes = 0;
    for (const ConfusableRule& rule : kConfusableRules) {
        if (!rule.fromIsCmd || rule.toIsCmd)
            continue;
        if (std::strcmp(rule.from, "\\times") == 0)
            continue;
        const QString next = replaceLatexTokenSafely(cur,
                                                     QString::fromLatin1(rule.from),
                                                     true,
                                                     QString::fromLatin1(rule.to),
                                                     false);
        if (!next.isEmpty() && next != cur) {
            cur = next;
            ++changes;
        }
    }
    return (changes >= 2) ? cur : QString();
}

} // namespace

namespace math_ocr_detail {

// Clave de deduplicación visual: ignora espacios, llaves redundantes en scripts/fracciones
// de 1 carácter (`a^{n}` == `a^n`, `\frac a b` == `\frac{a}{b}`) y wrappers `\mathrm{...}` externos.
QString visualDedupKey(const QString& latex) {
    QString s = latex.trimmed();
    // Desenvolver un `\mathrm{...}` / `\mathit{...}` que envuelva toda la fórmula
    for (const QString& wrap : {QStringLiteral("\\mathrm{"), QStringLiteral("\\mathit{")}) {
        if (s.startsWith(wrap) && s.endsWith(u'}')) {
            int depth = 0;
            bool wrapsAll = true;
            for (qsizetype i = wrap.size() - 1; i < s.size(); ++i) {
                if (s[i] == u'\\' && i + 1 < s.size()) {
                    ++i;
                    continue;
                }
                if (s[i] == u'{')
                    ++depth;
                else if (s[i] == u'}') {
                    --depth;
                    if (depth == 0 && i + 1 < s.size()) {
                        wrapsAll = false;
                        break;
                    }
                }
            }
            if (wrapsAll && depth == 0) {
                s = s.mid(wrap.size(), s.size() - wrap.size() - 1).trimmed();
            }
        }
    }
    // Desenvolver `\mathrm{x}` / `\mathit{x}` de un solo carácter dentro de la fórmula
    static const QRegularExpression singleRmRe(
        QStringLiteral(R"(\\(?:mathrm|mathit)\{([A-Za-z0-9])\})"));
    s.replace(singleRmRe, QStringLiteral("\\1"));
    // Normalizar `\frac a b`, `\frac{a} b`, `\frac a {b}` -> `\frac{a}{b}`
    static const QRegularExpression bareFracRe(
        QStringLiteral(R"(\\frac\s*(?:\{([A-Za-z0-9])\}|([A-Za-z0-9]))\s*(?:\{([A-Za-z0-9])\}|([A-Za-z0-9]))(?![A-Za-z0-9]))"));
    s.replace(bareFracRe, QStringLiteral("\\frac{\\1\\2}{\\3\\4}"));
    // Normalizar `^{a}` / `_{a}` de 1 solo carácter a `^a` / `_a` solo para la clave de comparación
    static const QRegularExpression singleScriptBraceRe(
        QStringLiteral(R"(([\^_])\{([A-Za-z0-9])\})"));
    s.replace(singleScriptBraceRe, QStringLiteral("\\1\\2"));
    s.remove(u' ');
    return s;
}

// Calcula el sesgo neto aprendido del usuario a favor de convertir `fromLatex` -> `toLatex`.
int userPreferenceScoreForTransition(const QString& fromLatex, const QString& toLatex) {
    const QString targetKey = visualDedupKey(toLatex);
    if (targetKey.isEmpty() || targetKey == visualDedupKey(fromLatex))
        return 0;

    int bestBias = 0;
    for (const ConfusableRule& rule : kConfusableRules) {
        const QString alt = replaceLatexTokenSafely(fromLatex,
                                                    QString::fromLatin1(rule.from),
                                                    rule.fromIsCmd,
                                                    QString::fromLatin1(rule.to),
                                                    rule.toIsCmd);
        if (!alt.isEmpty() && visualDedupKey(alt) == targetKey) {
            bestBias = std::max(bestBias,
                                MathOcrEngine::confusableUserBias(QString::fromLatin1(rule.from),
                                                                  QString::fromLatin1(rule.to)));
        }
    }

    // También cubrir corrección combinada (p.ej. `\alpha^{\eta}` -> `a^{n}`)
    const QString combined = replaceAllGreekConfusables(fromLatex);
    if (!combined.isEmpty() && visualDedupKey(combined) == targetKey) {
        int sumBias = 0;
        for (const ConfusableRule& rule : kConfusableRules) {
            if (!rule.fromIsCmd || rule.toIsCmd || std::strcmp(rule.from, "\\times") == 0)
                continue;
            const QString fromStr = QString::fromLatin1(rule.from);
            if (fromLatex.contains(fromStr)) {
                sumBias += std::max(0, MathOcrEngine::confusableUserBias(fromStr, QString::fromLatin1(rule.to)));
            }
        }
        bestBias = std::max(bestBias, sumBias);
    }

    return bestBias;
}

} // namespace math_ocr_detail

QString MathOcrEngine::cleanRecognizedLatex(const QString& raw) {
    QString s = raw.trimmed();
    if (s.isEmpty())
        return {};

    // Quitar delimitadores exteriores ($$...$$, \[...\], \(...\), $...$)
    for (int pass = 0; pass < 3; ++pass) {
        if (s.startsWith(QLatin1String("$$")) && s.endsWith(QLatin1String("$$")) && s.size() >= 4) {
            s = s.mid(2, s.size() - 4).trimmed();
        } else if (s.startsWith(QLatin1String("\\[")) && s.endsWith(QLatin1String("\\]")) && s.size() >= 4) {
            s = s.mid(2, s.size() - 4).trimmed();
        } else if (s.startsWith(QLatin1String("\\(")) && s.endsWith(QLatin1String("\\)")) && s.size() >= 4) {
            s = s.mid(2, s.size() - 4).trimmed();
        } else if (s.startsWith(u'$') && s.endsWith(u'$') && s.size() >= 2) {
            s = s.mid(1, s.size() - 2).trimmed();
        } else {
            break;
        }
    }

    // Quitar comandos de estilo redundantes (\displaystyle, \textstyle, \scriptstyle, \scriptscriptstyle)
    static const QRegularExpression styleCmdRe(
        QStringLiteral(R"(\\(?:display|text|script|scriptscript)style(?![A-Za-z])\s*)"));
    s.replace(styleCmdRe, QString());

    // Normalizar entornos y comandos no soportados por MicroTeX.
    static const QRegularExpression starredEnvRe(
        QStringLiteral(R"((\\(?:begin|end)\{(?:align|equation|gather|eqnarray))\*\})"));
    s.replace(starredEnvRe, QStringLiteral(R"(\1})"));
    static const QRegularExpression opStarRe(QStringLiteral(R"(\\operatorname\*\s*)"));
    s.replace(opStarRe, QStringLiteral("\\operatorname"));
    static const QRegularExpression tagLabelRe(
        QStringLiteral(R"(\\(?:tag|label)\s*\{[^{}]*\})"));
    s.replace(tagLabelRe, QString());
    static const QRegularExpression noTagRe(
        QStringLiteral(R"(\\(?:notag|nonumber)(?![A-Za-z])\s*)"));
    s.replace(noTagRe, QString());

    // Limpiar \left / \right huérfanos o desbalanceados
    s = cleanOrphanedLeftRight(s);

    // Eliminar artefactos de kerning negativo `\!` que emite pix2text-mfr-1.5
    static const QRegularExpression negSpaceRe(QStringLiteral(R"(\s*\\!\s*)"));
    s.replace(negSpaceRe, QStringLiteral(" "));

    // Quitar scripts redundantes al inicio si el modelo generó ^{expr} sin base
    static const QRegularExpression leadingScriptRe(QStringLiteral(R"(^[\^_]\s*\{\s*([^{}]*?)\s*\})"));
    s.replace(leadingScriptRe, QStringLiteral("\\1"));

    // Eliminar bloques vacíos (^{}, _{}, \text{}, \hat{}, etc.)
    static const QRegularExpression emptyWrapperRe(
        QStringLiteral(R"((?:[\^_]|\\(?:text|mathrm|hat|tilde|bar|vec|acute|grave|breve|overline|dot|ddot|widehat|widetilde))\s*\{\s*\})"));
    for (int i = 0; i < 6; ++i) {
        const QString next = QString(s).replace(emptyWrapperRe, QString());
        if (next == s)
            break;
        s = next;
    }

    // Quitar comandos de espacio al inicio y al final
    static const QRegularExpression leadingSpaceCmdRe(
        QStringLiteral(R"(^(?:\s|\\(?:quad|qquad|,|:|;|enspace|thinspace|!|\s))+)"));
    s.replace(leadingSpaceCmdRe, QString());

    static const QRegularExpression trailingSpaceCmdRe(
        QStringLiteral(R"((?:\s|\\(?:quad|qquad|,|:|;|enspace|thinspace|!|\s))+$)"));
    s.replace(trailingSpaceCmdRe, QString());

    // Normalizar espacios alrededor de ^, _ y llaves {}
    static const QRegularExpression scriptSpaceRe(QStringLiteral(R"(\s*([\^_])\s*)"));
    s.replace(scriptSpaceRe, QStringLiteral("\\1"));

    static const QRegularExpression openBraceSpaceRe(QStringLiteral(R"(\{\s+)"));
    s.replace(openBraceSpaceRe, QStringLiteral("{"));

    static const QRegularExpression closeBraceSpaceRe(QStringLiteral(R"(\s+\})"));
    s.replace(closeBraceSpaceRe, QStringLiteral("}"));

    static const QRegularExpression adjacentBracesRe(QStringLiteral(R"(\}\s+\{)"));
    s.replace(adjacentBracesRe, QStringLiteral("}{"));

    // Quitar espacios tras \comando cuando NO le sigue una letra ni dígito (mantiene `\alpha x` y `2 \times 3`, limpia `\frac {a}{b}` -> `\frac{a}{b}`)
    static const QRegularExpression cmdSpaceRe(QStringLiteral(R"((\\[a-zA-Z]+)\s+(?![a-zA-Z0-9]))"));
    s.replace(cmdSpaceRe, QStringLiteral("\\1"));

    // Balancear llaves `{` abiertas simples que quedaron sin cerrar al final
    s = balanceClosingBraces(s);

    // Colapsar espacios múltiples
    static const QRegularExpression multiSpaceRe(QStringLiteral(R"(\s+)"));
    s.replace(multiSpaceRe, QStringLiteral(" "));

    return s.trimmed();
}

QStringList MathOcrEngine::buildConfusableAlternatives(const QString& latex,
                                                       const QStringList& beamCandidates) {
    using math_ocr_detail::kMaxCandidates;
    using math_ocr_detail::userPreferenceScoreForTransition;
    using math_ocr_detail::visualDedupKey;

    const QString primary = cleanRecognizedLatex(latex);
    if (primary.isEmpty())
        return {};

    const QString primaryKey = visualDedupKey(primary);

    QStringList beamClean;
    QStringList beamNoisy;
    QSet<QString> seenExtraKeys;
    seenExtraKeys.insert(primaryKey);
    for (const QString& rawCand : beamCandidates) {
        const QString c = cleanRecognizedLatex(rawCand);
        if (c.isEmpty())
            continue;
        const QString key = visualDedupKey(c);
        if (seenExtraKeys.contains(key))
            continue;
        seenExtraKeys.insert(key);
        if (isNoisyAlternative(c, primary))
            beamNoisy.append(c);
        else
            beamClean.append(c);
    }

    // Generar alternativas confusables (incluyendo corrección combinada de múltiples griegos)
    // y puntuarlas usando prioridad natural + sesgo aprendido del usuario.
    struct ConfCand {
        QString latex;
        int priority = 0; // mayor es mejor
        int order = 0;
    };
    QVector<ConfCand> confList;
    QSet<QString> seenConfKeys;
    seenConfKeys.insert(primaryKey);
    int orderIdx = 0;

    // 1) Corrección combinada si hay >= 2 griegos confusables (p. ej. `\alpha^{\eta}` -> `a^{n}`)
    const QString combined = replaceAllGreekConfusables(primary);
    if (!combined.isEmpty()) {
        const QString key = visualDedupKey(combined);
        if (!seenConfKeys.contains(key)) {
            seenConfKeys.insert(key);
            const int userBias = userPreferenceScoreForTransition(primary, combined);
            confList.append(ConfCand{combined, 30 + userBias * 10, orderIdx++});
        }
    }

    // 2) Reglas individuales
    for (const ConfusableRule& rule : kConfusableRules) {
        const QString alt = replaceLatexTokenSafely(primary,
                                                    QString::fromLatin1(rule.from),
                                                    rule.fromIsCmd,
                                                    QString::fromLatin1(rule.to),
                                                    rule.toIsCmd);
        if (alt.isEmpty())
            continue;
        const QString key = visualDedupKey(alt);
        if (seenConfKeys.contains(key))
            continue;
        seenConfKeys.insert(key);
        const int basePri = (rule.fromIsCmd && rule.toIsCmd)
            ? 26
            : ((rule.fromIsCmd && !rule.toIsCmd) ? 20 : 10);
        const int userBias = confusableUserBias(QString::fromLatin1(rule.from), QString::fromLatin1(rule.to));
        confList.append(ConfCand{alt, basePri + userBias * 10, orderIdx++});
    }

    std::stable_sort(confList.begin(), confList.end(),
                     [](const ConfCand& a, const ConfCand& b) {
                         if (a.priority != b.priority)
                             return a.priority > b.priority;
                         return a.order < b.order;
                     });

    QStringList confusables;
    confusables.reserve(confList.size());
    for (const ConfCand& cc : confList)
        confusables.append(cc.latex);

    QStringList out;
    QSet<QString> seenOutKeys;
    out.reserve(kMaxCandidates);
    out.append(primary);
    seenOutKeys.insert(primaryKey);

    auto tryAdd = [&](const QString& cand) {
        if (out.size() >= kMaxCandidates || cand.isEmpty())
            return;
        const QString key = visualDedupKey(cand);
        if (!seenOutKeys.contains(key)) {
            seenOutKeys.insert(key);
            out.append(cand);
        }
    };

    // Si hay una alternativa confusable respaldada por preferencia aprendida del usuario
    // o por corrección combinada/griego->latino de alta prioridad, mostrarla enseguida.
    const bool hasStrongConfusable = !confList.isEmpty() && confList.front().priority >= 25;
    if (hasStrongConfusable)
        tryAdd(confusables.front());

    // 1) Mejor candidato #2 limpio del beam search
    if (!beamClean.isEmpty())
        tryAdd(beamClean.front());

    // 2) Alternativa confusable principal (p. ej. `\alpha^{n}` <-> `a^{n}`)
    if (!confusables.isEmpty())
        tryAdd(confusables.front());

    // 3) Resto de candidatos limpios del beam search
    for (int i = 1; i < beamClean.size() && out.size() < kMaxCandidates; ++i)
        tryAdd(beamClean[i]);

    // 4) Resto de alternativas confusables
    for (int i = 1; i < confusables.size() && out.size() < kMaxCandidates; ++i)
        tryAdd(confusables[i]);

    // 5) Solo como último recurso si aún sobran huecos, no incluir ruido como `\dagger`/`\bot`
    //    salvo que no haya ninguna otra alternativa en absoluto.
    if (out.size() == 1 && !beamNoisy.isEmpty())
        tryAdd(beamNoisy.front());

    return out;
}

void MathOcrEngine::recordUserCorrection(const QString& fromLatex, const QString& toLatex) {
    using math_ocr_detail::visualDedupKey;

    const QString fromClean = cleanRecognizedLatex(fromLatex);
    const QString toClean = cleanRecognizedLatex(toLatex);
    const QString fromKey = visualDedupKey(fromClean);
    const QString toKey = visualDedupKey(toClean);
    if (fromKey.isEmpty() || toKey.isEmpty() || fromKey == toKey)
        return;

    auto bumpRule = [](const QString& fromTok, const QString& toTok) {
        auto s = appSettings();
        const QString fwdKey = biasSettingsKey(fromTok, toTok);
        const QString revKey = biasSettingsKey(toTok, fromTok);
        const int fwd = std::clamp(s->value(fwdKey, 0).toInt() + 1, -4, 4);
        const int rev = std::clamp(s->value(revKey, 0).toInt() - 1, -4, 4);
        s->setValue(fwdKey, fwd);
        s->setValue(revKey, rev);
    };

    bool matchedSingle = false;
    for (const ConfusableRule& rule : kConfusableRules) {
        const QString fromTok = QString::fromLatin1(rule.from);
        const QString toTok = QString::fromLatin1(rule.to);
        const QString alt = replaceLatexTokenSafely(fromClean, fromTok, rule.fromIsCmd, toTok, rule.toIsCmd);
        if (!alt.isEmpty() && visualDedupKey(alt) == toKey) {
            bumpRule(fromTok, toTok);
            matchedSingle = true;
            break;
        }
    }

    // También aprender correcciones combinadas (p. ej. `\alpha^{\eta}` -> `a^{n}`)
    if (!matchedSingle) {
        const QString combined = replaceAllGreekConfusables(fromClean);
        if (!combined.isEmpty() && visualDedupKey(combined) == toKey) {
            for (const ConfusableRule& rule : kConfusableRules) {
                if (!rule.fromIsCmd || rule.toIsCmd || std::strcmp(rule.from, "\\times") == 0)
                    continue;
                const QString fromTok = QString::fromLatin1(rule.from);
                const QString toTok = QString::fromLatin1(rule.to);
                if (fromClean.contains(fromTok))
                    bumpRule(fromTok, toTok);
            }
        }
    }
}

int MathOcrEngine::confusableUserBias(const QString& fromToken, const QString& toToken) {
    if (fromToken.isEmpty() || toToken.isEmpty())
        return 0;
    auto s = appSettings();
    return std::clamp(s->value(biasSettingsKey(fromToken, toToken), 0).toInt(), -4, 4);
}

} // namespace finily
