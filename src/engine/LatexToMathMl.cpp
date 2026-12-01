#include "engine/LatexToMathMl.h"

#include <QHash>
#include <QStringList>

#include <algorithm>

namespace finily {
namespace {

constexpr int kMaxRecursionDepth = 64;

QString xmlEscape(const QString& s) {
    QString out;
    out.reserve(s.size() + 8);
    for (QChar ch : s) {
        switch (ch.unicode()) {
        case '&': out += QStringLiteral("&amp;"); break;
        case '<': out += QStringLiteral("&lt;"); break;
        case '>': out += QStringLiteral("&gt;"); break;
        case '"': out += QStringLiteral("&quot;"); break;
        default: out += ch; break;
        }
    }
    return out;
}

const QHash<QString, QString>& greekAndSymbolMap() {
    static const QHash<QString, QString> kMap = {
        // Letras griegas minúsculas
        {QStringLiteral("alpha"), QStringLiteral("&#x03B1;")},
        {QStringLiteral("beta"), QStringLiteral("&#x03B2;")},
        {QStringLiteral("gamma"), QStringLiteral("&#x03B3;")},
        {QStringLiteral("delta"), QStringLiteral("&#x03B4;")},
        {QStringLiteral("epsilon"), QStringLiteral("&#x03B5;")},
        {QStringLiteral("varepsilon"), QStringLiteral("&#x03B5;")},
        {QStringLiteral("zeta"), QStringLiteral("&#x03B6;")},
        {QStringLiteral("eta"), QStringLiteral("&#x03B7;")},
        {QStringLiteral("theta"), QStringLiteral("&#x03B8;")},
        {QStringLiteral("vartheta"), QStringLiteral("&#x03D1;")},
        {QStringLiteral("iota"), QStringLiteral("&#x03B9;")},
        {QStringLiteral("kappa"), QStringLiteral("&#x03BA;")},
        {QStringLiteral("lambda"), QStringLiteral("&#x03BB;")},
        {QStringLiteral("mu"), QStringLiteral("&#x03BC;")},
        {QStringLiteral("nu"), QStringLiteral("&#x03BD;")},
        {QStringLiteral("xi"), QStringLiteral("&#x03BE;")},
        {QStringLiteral("pi"), QStringLiteral("&#x03C0;")},
        {QStringLiteral("varpi"), QStringLiteral("&#x03D6;")},
        {QStringLiteral("rho"), QStringLiteral("&#x03C1;")},
        {QStringLiteral("varrho"), QStringLiteral("&#x03F1;")},
        {QStringLiteral("sigma"), QStringLiteral("&#x03C3;")},
        {QStringLiteral("varsigma"), QStringLiteral("&#x03C2;")},
        {QStringLiteral("tau"), QStringLiteral("&#x03C4;")},
        {QStringLiteral("upsilon"), QStringLiteral("&#x03C5;")},
        {QStringLiteral("phi"), QStringLiteral("&#x03C6;")},
        {QStringLiteral("varphi"), QStringLiteral("&#x03D5;")},
        {QStringLiteral("chi"), QStringLiteral("&#x03C7;")},
        {QStringLiteral("psi"), QStringLiteral("&#x03C8;")},
        {QStringLiteral("omega"), QStringLiteral("&#x03C9;")},
        // Letras griegas mayúsculas
        {QStringLiteral("Gamma"), QStringLiteral("&#x0393;")},
        {QStringLiteral("Delta"), QStringLiteral("&#x0394;")},
        {QStringLiteral("Theta"), QStringLiteral("&#x0398;")},
        {QStringLiteral("Lambda"), QStringLiteral("&#x039B;")},
        {QStringLiteral("Xi"), QStringLiteral("&#x039E;")},
        {QStringLiteral("Pi"), QStringLiteral("&#x03A0;")},
        {QStringLiteral("Sigma"), QStringLiteral("&#x03A3;")},
        {QStringLiteral("Upsilon"), QStringLiteral("&#x03A5;")},
        {QStringLiteral("Phi"), QStringLiteral("&#x03A6;")},
        {QStringLiteral("Psi"), QStringLiteral("&#x03A8;")},
        {QStringLiteral("Omega"), QStringLiteral("&#x03A9;")},
        // Constantes / símbolos especiales en <mi>
        {QStringLiteral("infty"), QStringLiteral("&#x221E;")},
        {QStringLiteral("partial"), QStringLiteral("&#x2202;")},
        {QStringLiteral("nabla"), QStringLiteral("&#x2207;")},
        {QStringLiteral("hbar"), QStringLiteral("&#x210F;")},
        {QStringLiteral("ell"), QStringLiteral("&#x2113;")},
        {QStringLiteral("Re"), QStringLiteral("&#x211C;")},
        {QStringLiteral("Im"), QStringLiteral("&#x2111;")},
        {QStringLiteral("emptyset"), QStringLiteral("&#x2205;")},
        {QStringLiteral("varnothing"), QStringLiteral("&#x2205;")},
    };
    return kMap;
}

const QHash<QString, QString>& operatorMap() {
    static const QHash<QString, QString> kMap = {
        {QStringLiteral("int"), QStringLiteral("&#x222B;")},
        {QStringLiteral("iint"), QStringLiteral("&#x222C;")},
        {QStringLiteral("iiint"), QStringLiteral("&#x222D;")},
        {QStringLiteral("oint"), QStringLiteral("&#x222E;")},
        {QStringLiteral("sum"), QStringLiteral("&#x2211;")},
        {QStringLiteral("prod"), QStringLiteral("&#x220F;")},
        {QStringLiteral("bigcup"), QStringLiteral("&#x22C3;")},
        {QStringLiteral("bigcap"), QStringLiteral("&#x22C2;")},
        {QStringLiteral("pm"), QStringLiteral("&#x00B1;")},
        {QStringLiteral("mp"), QStringLiteral("&#x2213;")},
        {QStringLiteral("times"), QStringLiteral("&#x00D7;")},
        {QStringLiteral("cdot"), QStringLiteral("&#x22C5;")},
        {QStringLiteral("div"), QStringLiteral("&#x00F7;")},
        {QStringLiteral("ast"), QStringLiteral("*")},
        {QStringLiteral("star"), QStringLiteral("&#x22C6;")},
        {QStringLiteral("circ"), QStringLiteral("&#x2218;")},
        {QStringLiteral("degree"), QStringLiteral("&#x00B0;")},
        {QStringLiteral("leq"), QStringLiteral("&#x2264;")},
        {QStringLiteral("le"), QStringLiteral("&#x2264;")},
        {QStringLiteral("geq"), QStringLiteral("&#x2265;")},
        {QStringLiteral("ge"), QStringLiteral("&#x2265;")},
        {QStringLiteral("neq"), QStringLiteral("&#x2260;")},
        {QStringLiteral("ne"), QStringLiteral("&#x2260;")},
        {QStringLiteral("approx"), QStringLiteral("&#x2248;")},
        {QStringLiteral("equiv"), QStringLiteral("&#x2261;")},
        {QStringLiteral("sim"), QStringLiteral("&#x223C;")},
        {QStringLiteral("simeq"), QStringLiteral("&#x2243;")},
        {QStringLiteral("cong"), QStringLiteral("&#x2245;")},
        {QStringLiteral("propto"), QStringLiteral("&#x221D;")},
        {QStringLiteral("to"), QStringLiteral("&#x2192;")},
        {QStringLiteral("rightarrow"), QStringLiteral("&#x2192;")},
        {QStringLiteral("leftarrow"), QStringLiteral("&#x2190;")},
        {QStringLiteral("leftrightarrow"), QStringLiteral("&#x2194;")},
        {QStringLiteral("Rightarrow"), QStringLiteral("&#x21D2;")},
        {QStringLiteral("Leftarrow"), QStringLiteral("&#x21D0;")},
        {QStringLiteral("Leftrightarrow"), QStringLiteral("&#x21D4;")},
        {QStringLiteral("mapsto"), QStringLiteral("&#x21A6;")},
        {QStringLiteral("in"), QStringLiteral("&#x2208;")},
        {QStringLiteral("notin"), QStringLiteral("&#x2209;")},
        {QStringLiteral("subset"), QStringLiteral("&#x2282;")},
        {QStringLiteral("subseteq"), QStringLiteral("&#x2286;")},
        {QStringLiteral("supset"), QStringLiteral("&#x2283;")},
        {QStringLiteral("supseteq"), QStringLiteral("&#x2287;")},
        {QStringLiteral("cup"), QStringLiteral("&#x222A;")},
        {QStringLiteral("cap"), QStringLiteral("&#x2229;")},
        {QStringLiteral("setminus"), QStringLiteral("&#x2216;")},
        {QStringLiteral("forall"), QStringLiteral("&#x2200;")},
        {QStringLiteral("exists"), QStringLiteral("&#x2203;")},
        {QStringLiteral("neg"), QStringLiteral("&#x00AC;")},
        {QStringLiteral("land"), QStringLiteral("&#x2227;")},
        {QStringLiteral("lor"), QStringLiteral("&#x2228;")},
        {QStringLiteral("angle"), QStringLiteral("&#x2220;")},
        {QStringLiteral("perp"), QStringLiteral("&#x22A5;")},
        {QStringLiteral("parallel"), QStringLiteral("&#x2225;")},
        {QStringLiteral("triangle"), QStringLiteral("&#x25B3;")},
        {QStringLiteral("dots"), QStringLiteral("&#x2026;")},
        {QStringLiteral("ldots"), QStringLiteral("&#x2026;")},
        {QStringLiteral("cdots"), QStringLiteral("&#x22EF;")},
        {QStringLiteral("vdots"), QStringLiteral("&#x22EE;")},
        {QStringLiteral("ddots"), QStringLiteral("&#x22F1;")},
        {QStringLiteral("prime"), QStringLiteral("&#x2032;")},
        {QStringLiteral("langle"), QStringLiteral("&#x27E8;")},
        {QStringLiteral("rangle"), QStringLiteral("&#x27E9;")},
        {QStringLiteral("lvert"), QStringLiteral("|")},
        {QStringLiteral("rvert"), QStringLiteral("|")},
        {QStringLiteral("lVert"), QStringLiteral("&#x2016;")},
        {QStringLiteral("rVert"), QStringLiteral("&#x2016;")},
    };
    return kMap;
}

bool isNamedFunction(const QString& cmd) {
    static const QStringList kFuncs = {
        QStringLiteral("sin"), QStringLiteral("cos"), QStringLiteral("tan"),
        QStringLiteral("cot"), QStringLiteral("sec"), QStringLiteral("csc"),
        QStringLiteral("arcsin"), QStringLiteral("arccos"), QStringLiteral("arctan"),
        QStringLiteral("sinh"), QStringLiteral("cosh"), QStringLiteral("tanh"),
        QStringLiteral("ln"), QStringLiteral("log"), QStringLiteral("exp"),
        QStringLiteral("lim"), QStringLiteral("sup"), QStringLiteral("inf"),
        QStringLiteral("max"), QStringLiteral("min"), QStringLiteral("arg"),
        QStringLiteral("det"), QStringLiteral("dim"), QStringLiteral("gcd"),
        QStringLiteral("ker"), QStringLiteral("deg"), QStringLiteral("mod"),
    };
    return kFuncs.contains(cmd);
}

bool isUnderOverBase(const QString& xml) {
    return xml.contains(QStringLiteral("&#x2211;"))      // sum
        || xml.contains(QStringLiteral("&#x220F;"))      // prod
        || xml.contains(QStringLiteral("&#x22C3;"))      // bigcup
        || xml.contains(QStringLiteral("&#x22C2;"))      // bigcap
        || xml == QStringLiteral("<mi>lim</mi>")
        || xml == QStringLiteral("<mi>sup</mi>")
        || xml == QStringLiteral("<mi>inf</mi>")
        || xml == QStringLiteral("<mi>max</mi>")
        || xml == QStringLiteral("<mi>min</mi>");
}

class Parser {
public:
    explicit Parser(const QString& src)
        : m_s(src.trimmed()) {}

    QString parseDocument() {
        stripOuterMathDelimiters();
        const QString body = parseSequence(0, QChar(), {});
        return body;
    }

private:
    void stripOuterMathDelimiters() {
        if (m_s.startsWith(QStringLiteral("$$")) && m_s.endsWith(QStringLiteral("$$")) && m_s.size() >= 4) {
            m_s = m_s.mid(2, m_s.size() - 4).trimmed();
        } else if (m_s.startsWith(QLatin1Char('$')) && m_s.endsWith(QLatin1Char('$')) && m_s.size() >= 2) {
            m_s = m_s.mid(1, m_s.size() - 2).trimmed();
        } else if (m_s.startsWith(QStringLiteral("\\[")) && m_s.endsWith(QStringLiteral("\\]")) && m_s.size() >= 4) {
            m_s = m_s.mid(2, m_s.size() - 4).trimmed();
        } else if (m_s.startsWith(QStringLiteral("\\(")) && m_s.endsWith(QStringLiteral("\\)")) && m_s.size() >= 4) {
            m_s = m_s.mid(2, m_s.size() - 4).trimmed();
        }
    }

    bool atEnd() const { return m_pos >= m_s.size(); }
    QChar peek() const { return atEnd() ? QChar() : m_s.at(m_pos); }

    void skipSpaces() {
        while (!atEnd() && m_s.at(m_pos).isSpace())
            ++m_pos;
    }

    QString readCommandName() {
        if (atEnd() || m_s.at(m_pos) != QLatin1Char('\\'))
            return {};
        ++m_pos;
        if (atEnd())
            return {};
        if (!m_s.at(m_pos).isLetter()) {
            return QString(m_s.at(m_pos++));
        }
        const int start = m_pos;
        while (!atEnd() && m_s.at(m_pos).isLetter())
            ++m_pos;
        return m_s.mid(start, m_pos - start);
    }

    QString readRawGroup() {
        skipSpaces();
        if (atEnd())
            return {};
        if (m_s.at(m_pos) != QLatin1Char('{'))
            return QString(m_s.at(m_pos++));
        ++m_pos;
        int depth = 1;
        const int start = m_pos;
        while (!atEnd() && depth > 0) {
            const QChar c = m_s.at(m_pos++);
            if (c == QLatin1Char('\\') && !atEnd()) {
                ++m_pos;
                continue;
            }
            if (c == QLatin1Char('{'))
                ++depth;
            else if (c == QLatin1Char('}'))
                --depth;
        }
        const int end = (depth == 0) ? (m_pos - 1) : m_pos;
        return m_s.mid(start, std::max(0, end - start));
    }

    QString readOptionalBracketArg(int depth) {
        skipSpaces();
        if (atEnd() || m_s.at(m_pos) != QLatin1Char('['))
            return {};
        ++m_pos;
        return parseSequence(depth + 1, QLatin1Char(']'), {});
    }

    QString parseRequiredArg(int depth) {
        if (depth >= kMaxRecursionDepth)
            return QStringLiteral("<mrow/>");
        skipSpaces();
        if (atEnd())
            return QStringLiteral("<mrow/>");
        if (m_s.at(m_pos) == QLatin1Char('{')) {
            ++m_pos;
            return parseSequence(depth + 1, QLatin1Char('}'), {});
        }
        return parseAtomWithScripts(depth + 1);
    }

    QString parseSequence(int depth, QChar stopChar, const QString& stopCommand) {
        if (depth >= kMaxRecursionDepth)
            return {};
        QStringList items;
        while (!atEnd()) {
            skipSpaces();
            if (atEnd())
                break;
            if (!stopChar.isNull() && m_s.at(m_pos) == stopChar) {
                ++m_pos;
                break;
            }
            if (!stopCommand.isEmpty() && m_s.mid(m_pos).startsWith(stopCommand)) {
                m_pos += stopCommand.size();
                break;
            }
            const int prevPos = m_pos;
            const QString elem = parseAtomWithScripts(depth);
            if (!elem.isEmpty())
                items.append(elem);
            if (m_pos == prevPos)
                ++m_pos;
        }
        if (items.isEmpty())
            return QStringLiteral("<mrow/>");
        if (items.size() == 1)
            return items.first();
        return QStringLiteral("<mrow>%1</mrow>").arg(items.join(QString()));
    }

    QString parseAtomWithScripts(int depth) {
        QString base = parseAtom(depth);
        if (base.isEmpty() || depth >= kMaxRecursionDepth)
            return base;

        // Primas consecutivas (' o '') -> exponente primo, y sub/superíndices (_ y ^)
        QString sub;
        QString sup;
        int primes = 0;

        while (!atEnd()) {
            skipSpaces();
            if (atEnd())
                break;
            const QChar c = peek();
            if (c == QLatin1Char('\'')) {
                ++m_pos;
                ++primes;
                continue;
            }
            if (c == QLatin1Char('_') && sub.isEmpty()) {
                ++m_pos;
                sub = parseRequiredArg(depth + 1);
                continue;
            }
            if (c == QLatin1Char('^') && sup.isEmpty()) {
                ++m_pos;
                sup = parseRequiredArg(depth + 1);
                continue;
            }
            break;
        }

        if (primes > 0) {
            QString primeChars;
            for (int i = 0; i < primes; ++i)
                primeChars += QStringLiteral("&#x2032;");
            const QString primeXml = QStringLiteral("<mo>%1</mo>").arg(primeChars);
            sup = sup.isEmpty() ? primeXml : QStringLiteral("<mrow>%1%2</mrow>").arg(primeXml, sup);
        }

        if (!sub.isEmpty() && !sup.isEmpty()) {
            if (isUnderOverBase(base))
                return QStringLiteral("<munderover>%1%2%3</munderover>").arg(base, sub, sup);
            return QStringLiteral("<msubsup>%1%2%3</msubsup>").arg(base, sub, sup);
        }
        if (!sub.isEmpty()) {
            if (isUnderOverBase(base))
                return QStringLiteral("<munder>%1%2</munder>").arg(base, sub);
            return QStringLiteral("<msub>%1%2</msub>").arg(base, sub);
        }
        if (!sup.isEmpty()) {
            if (isUnderOverBase(base))
                return QStringLiteral("<mover>%1%2</mover>").arg(base, sup);
            return QStringLiteral("<msup>%1%2</msup>").arg(base, sup);
        }
        return base;
    }

    QString parseDelimiterToken() {
        skipSpaces();
        if (atEnd())
            return {};
        if (m_s.at(m_pos) == QLatin1Char('\\')) {
            const QString cmd = readCommandName();
            if (cmd == QLatin1String("."))
                return {};
            if (cmd == QLatin1String("{") || cmd == QLatin1String("}"))
                return cmd;
            if (cmd == QLatin1String("|"))
                return QStringLiteral("&#x2016;");
            if (const auto it = operatorMap().constFind(cmd); it != operatorMap().constEnd())
                return it.value();
            return xmlEscape(cmd);
        }
        const QChar c = m_s.at(m_pos++);
        if (c == QLatin1Char('.'))
            return {};
        return xmlEscape(QString(c));
    }

    QString parseEnvironment(const QString& envName, int depth) {
        const QString endTag = QStringLiteral("\\end{%1}").arg(envName);
        QStringList rows;
        QStringList currentCells;
        QStringList currentCellItems;

        auto flushCell = [&]() {
            if (currentCellItems.isEmpty())
                currentCells.append(QStringLiteral("<mtd><mrow/></mtd>"));
            else if (currentCellItems.size() == 1)
                currentCells.append(QStringLiteral("<mtd>%1</mtd>").arg(currentCellItems.first()));
            else
                currentCells.append(QStringLiteral("<mtd><mrow>%1</mrow></mtd>").arg(currentCellItems.join(QString())));
            currentCellItems.clear();
        };
        auto flushRow = [&]() {
            flushCell();
            rows.append(QStringLiteral("<mtr>%1</mtr>").arg(currentCells.join(QString())));
            currentCells.clear();
        };

        while (!atEnd()) {
            skipSpaces();
            if (atEnd())
                break;
            if (m_s.mid(m_pos).startsWith(endTag)) {
                m_pos += endTag.size();
                break;
            }
            if (m_s.mid(m_pos).startsWith(QStringLiteral("\\\\"))) {
                m_pos += 2;
                flushRow();
                continue;
            }
            if (m_s.at(m_pos) == QLatin1Char('&')) {
                ++m_pos;
                flushCell();
                continue;
            }
            const int prevPos = m_pos;
            const QString item = parseAtomWithScripts(depth + 1);
            if (!item.isEmpty())
                currentCellItems.append(item);
            if (m_pos == prevPos)
                ++m_pos;
        }
        if (!currentCellItems.isEmpty() || !currentCells.isEmpty())
            flushRow();

        const QString table = QStringLiteral("<mtable>%1</mtable>").arg(rows.join(QString()));
        if (envName == QLatin1String("pmatrix"))
            return QStringLiteral("<mrow><mo>(</mo>%1<mo>)</mo></mrow>").arg(table);
        if (envName == QLatin1String("bmatrix"))
            return QStringLiteral("<mrow><mo>[</mo>%1<mo>]</mo></mrow>").arg(table);
        if (envName == QLatin1String("Bmatrix"))
            return QStringLiteral("<mrow><mo>{</mo>%1<mo>}</mo></mrow>").arg(table);
        if (envName == QLatin1String("vmatrix"))
            return QStringLiteral("<mrow><mo>|</mo>%1<mo>|</mo></mrow>").arg(table);
        if (envName == QLatin1String("Vmatrix"))
            return QStringLiteral("<mrow><mo>&#x2016;</mo>%1<mo>&#x2016;</mo></mrow>").arg(table);
        if (envName == QLatin1String("cases"))
            return QStringLiteral("<mrow><mo>{</mo>%1</mrow>").arg(table);
        return table;
    }

    QString parseAtom(int depth) {
        if (depth >= kMaxRecursionDepth)
            return {};
        skipSpaces();
        if (atEnd())
            return {};

        const QChar c = m_s.at(m_pos);

        if (c == QLatin1Char('{')) {
            ++m_pos;
            return parseSequence(depth + 1, QLatin1Char('}'), {});
        }

        if (c == QLatin1Char('\\')) {
            const QString cmd = readCommandName();
            if (cmd.isEmpty())
                return {};
            if (cmd == QLatin1String(",") || cmd == QLatin1String(";")
                || cmd == QLatin1String(":") || cmd == QLatin1String("quad")
                || cmd == QLatin1String("qquad") || cmd == QLatin1String(" ")) {
                return QStringLiteral("<mspace width=\"0.167em\"/>");
            }
            if (cmd == QLatin1String("!"))
                return {};
            if (cmd == QLatin1String("{") || cmd == QLatin1String("}")
                || cmd == QLatin1String("%") || cmd == QLatin1String("&")) {
                return QStringLiteral("<mo>%1</mo>").arg(xmlEscape(cmd));
            }
            if (cmd == QLatin1String("\\")) {
                return QStringLiteral("<mspace linebreak=\"newline\"/>");
            }
            if (cmd == QLatin1String("frac") || cmd == QLatin1String("dfrac") || cmd == QLatin1String("tfrac")) {
                const QString num = parseRequiredArg(depth + 1);
                const QString den = parseRequiredArg(depth + 1);
                return QStringLiteral("<mfrac>%1%2</mfrac>").arg(num, den);
            }
            if (cmd == QLatin1String("binom")) {
                const QString top = parseRequiredArg(depth + 1);
                const QString bot = parseRequiredArg(depth + 1);
                return QStringLiteral("<mrow><mo>(</mo><mfrac linethickness=\"0\">%1%2</mfrac><mo>)</mo></mrow>")
                    .arg(top, bot);
            }
            if (cmd == QLatin1String("sqrt")) {
                const QString idx = readOptionalBracketArg(depth);
                const QString body = parseRequiredArg(depth + 1);
                if (!idx.isEmpty())
                    return QStringLiteral("<mroot>%1%2</mroot>").arg(body, idx);
                return QStringLiteral("<msqrt>%1</msqrt>").arg(body);
            }
            if (cmd == QLatin1String("left")) {
                const QString openDelim = parseDelimiterToken();
                const QString inner = parseSequence(depth + 1, QChar(), QStringLiteral("\\right"));
                const QString closeDelim = parseDelimiterToken();
                QString res = QStringLiteral("<mrow>");
                if (!openDelim.isEmpty())
                    res += QStringLiteral("<mo>%1</mo>").arg(openDelim);
                res += inner;
                if (!closeDelim.isEmpty())
                    res += QStringLiteral("<mo>%1</mo>").arg(closeDelim);
                res += QStringLiteral("</mrow>");
                return res;
            }
            if (cmd == QLatin1String("right")) {
                // \right suelto fuera de \left
                const QString closeDelim = parseDelimiterToken();
                return closeDelim.isEmpty() ? QString() : QStringLiteral("<mo>%1</mo>").arg(closeDelim);
            }
            if (cmd == QLatin1String("begin")) {
                const QString env = readRawGroup().trimmed();
                return parseEnvironment(env, depth + 1);
            }
            if (cmd == QLatin1String("text") || cmd == QLatin1String("textrm")
                || cmd == QLatin1String("mathrm") || cmd == QLatin1String("operatorname")) {
                const QString txt = readRawGroup();
                return cmd == QLatin1String("text") || cmd == QLatin1String("textrm")
                    ? QStringLiteral("<mtext>%1</mtext>").arg(xmlEscape(txt))
                    : QStringLiteral("<mi>%1</mi>").arg(xmlEscape(txt));
            }
            if (cmd == QLatin1String("mathbf") || cmd == QLatin1String("mathbb")) {
                const QString inner = readRawGroup();
                return QStringLiteral("<mi mathvariant=\"bold\">%1</mi>").arg(xmlEscape(inner));
            }
            if (cmd == QLatin1String("vec")) {
                return QStringLiteral("<mover accent=\"true\">%1<mo>&#x2192;</mo></mover>")
                    .arg(parseRequiredArg(depth + 1));
            }
            if (cmd == QLatin1String("hat") || cmd == QLatin1String("widehat")) {
                return QStringLiteral("<mover accent=\"true\">%1<mo>&#x005E;</mo></mover>")
                    .arg(parseRequiredArg(depth + 1));
            }
            if (cmd == QLatin1String("bar") || cmd == QLatin1String("overline")) {
                return QStringLiteral("<mover accent=\"true\">%1<mo>&#x00AF;</mo></mover>")
                    .arg(parseRequiredArg(depth + 1));
            }
            if (cmd == QLatin1String("tilde") || cmd == QLatin1String("widetilde")) {
                return QStringLiteral("<mover accent=\"true\">%1<mo>&#x02DC;</mo></mover>")
                    .arg(parseRequiredArg(depth + 1));
            }
            if (cmd == QLatin1String("dot")) {
                return QStringLiteral("<mover accent=\"true\">%1<mo>&#x02D9;</mo></mover>")
                    .arg(parseRequiredArg(depth + 1));
            }
            if (cmd == QLatin1String("ddot")) {
                return QStringLiteral("<mover accent=\"true\">%1<mo>&#x00A8;</mo></mover>")
                    .arg(parseRequiredArg(depth + 1));
            }
            if (cmd == QLatin1String("underline")) {
                return QStringLiteral("<munder accentunder=\"true\">%1<mo>&#x005F;</mo></munder>")
                    .arg(parseRequiredArg(depth + 1));
            }
            if (isNamedFunction(cmd)) {
                return QStringLiteral("<mi>%1</mi>").arg(xmlEscape(cmd));
            }
            if (const auto it = greekAndSymbolMap().constFind(cmd); it != greekAndSymbolMap().constEnd()) {
                return QStringLiteral("<mi>%1</mi>").arg(it.value());
            }
            if (const auto it = operatorMap().constFind(cmd); it != operatorMap().constEnd()) {
                return QStringLiteral("<mo>%1</mo>").arg(it.value());
            }
            return QStringLiteral("<mi>%1</mi>").arg(xmlEscape(cmd));
        }

        if (c.isDigit()) {
            const int start = m_pos;
            while (!atEnd() && (m_s.at(m_pos).isDigit() || m_s.at(m_pos) == QLatin1Char('.')))
                ++m_pos;
            return QStringLiteral("<mn>%1</mn>").arg(xmlEscape(m_s.mid(start, m_pos - start)));
        }

        if (c.isLetter()) {
            ++m_pos;
            return QStringLiteral("<mi>%1</mi>").arg(xmlEscape(QString(c)));
        }

        ++m_pos;
        if (c == QLatin1Char('-'))
            return QStringLiteral("<mo>&#x2212;</mo>");
        return QStringLiteral("<mo>%1</mo>").arg(xmlEscape(QString(c)));
    }

    QString m_s;
    int m_pos = 0;
};

} // namespace

QString latexToMathMl(const QString& latex, bool displayBlock) {
    Parser parser(latex);
    const QString inner = parser.parseDocument();
    const QString displayAttr = displayBlock ? QStringLiteral(" display=\"block\"") : QStringLiteral(" display=\"inline\"");
    return QStringLiteral("<math xmlns=\"http://www.w3.org/1998/Math/MathML\"%1>%2</math>")
        .arg(displayAttr, inner);
}

QString wrapMathMlForWordHtml(const QString& mathMl) {
    return QStringLiteral(
               "<!DOCTYPE html><html><head><meta charset=\"utf-8\"></head>"
               "<body><!--StartFragment-->%1<!--EndFragment--></body></html>")
        .arg(mathMl);
}

} // namespace finily
