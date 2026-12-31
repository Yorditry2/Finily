#include "engine/MathEvaluator.h"

#include <QChar>
#include <QRegularExpression>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace finily {
namespace {

constexpr double kPi = 3.1415926535897932384626433832795;
constexpr double kE = 2.7182818284590452353602874713527;

enum class TokenType {
    Number,
    Constant,
    Function,
    Fraction,
    Sqrt,
    Plus,
    Minus,
    Multiply,
    Divide,
    Power,
    LParen,
    RParen,
    LBracket,
    RBracket,
    LBrace,
    RBrace,
    Percent,
    Factorial,
    Underscore,
    Equal,
    Pipe,
    End,
    Invalid
};

enum FunctionId {
    FnSin = 0,
    FnCos = 1,
    FnTan = 2,
    FnSec = 3,
    FnCsc = 4,
    FnCot = 5,
    FnLn = 6,
    FnLog = 7,
    FnAsin = 8,
    FnAcos = 9,
    FnAtan = 10,
    FnExp = 11
};

struct Token {
    TokenType type = TokenType::Invalid;
    double number = 0.0;
    int functionId = -1;
};

Token makeToken(TokenType type, double number = 0.0, int functionId = -1) {
    Token token;
    token.type = type;
    token.number = number;
    token.functionId = functionId;
    return token;
}

TokenType openDelimiter(TokenType type) {
    switch (type) {
    case TokenType::RParen:
        return TokenType::LParen;
    case TokenType::RBracket:
        return TokenType::LBracket;
    case TokenType::RBrace:
        return TokenType::LBrace;
    default:
        return type;
    }
}

TokenType delimiterType(QChar c) {
    switch (c.unicode()) {
    case '(':
        return TokenType::LParen;
    case ')':
        return TokenType::RParen;
    case '[':
        return TokenType::LBracket;
    case ']':
        return TokenType::RBracket;
    case '{':
        return TokenType::LBrace;
    case '}':
        return TokenType::RBrace;
    default:
        return TokenType::Invalid;
    }
}

bool isGroupStart(TokenType type) {
    return type == TokenType::LParen || type == TokenType::LBracket || type == TokenType::LBrace;
}

bool isPrimaryStart(TokenType type) {
    switch (type) {
    case TokenType::Number:
    case TokenType::Constant:
    case TokenType::Function:
    case TokenType::Fraction:
    case TokenType::Sqrt:
    case TokenType::LParen:
    case TokenType::LBracket:
    case TokenType::LBrace:
    case TokenType::Pipe:
        return true;
    default:
        return false;
    }
}

// El OCR (pix2text) separa los tokens con espacios: "1 0", "4 \times \sqrt { 1 6 }".
// Estos espaciadores no deben romper un número; solo separan números distintos
// cuando hay un operador en medio.
bool isLatexSpacingEscape(QChar c) {
    return c == ',' || c == ';' || c == '!' || c == ' ' || c == ':';
}

qsizetype spacingRunLength(const QString& text, qsizetype i) {
    const qsizetype n = text.size();
    qsizetype j = i;
    while (j < n) {
        if (text.at(j).isSpace()) {
            ++j;
            continue;
        }
        if (text.at(j) == '\\' && j + 1 < n) {
            const QChar escaped = text.at(j + 1);
            if (isLatexSpacingEscape(escaped)) {
                j += 2;
                continue;
            }
            if (escaped == 'q') {
                qsizetype k = j + 2;
                while (k < n && text.at(k).isLetter())
                    ++k;
                const QString command = text.mid(j + 1, k - j - 1);
                if (command == QStringLiteral("quad") || command == QStringLiteral("qquad")) {
                    j = k;
                    continue;
                }
            }
        }
        break;
    }
    return j - i;
}

int functionFromName(const QString& name) {
    const QString lowered = name.trimmed().toLower();
    if (lowered == QStringLiteral("sen") || lowered == QStringLiteral("sin"))
        return FnSin;
    if (lowered == QStringLiteral("cos"))
        return FnCos;
    if (lowered == QStringLiteral("tg") || lowered == QStringLiteral("tan"))
        return FnTan;
    if (lowered == QStringLiteral("sec"))
        return FnSec;
    if (lowered == QStringLiteral("csc") || lowered == QStringLiteral("cosec"))
        return FnCsc;
    if (lowered == QStringLiteral("cot") || lowered == QStringLiteral("ctg"))
        return FnCot;
    if (lowered == QStringLiteral("asin") || lowered == QStringLiteral("arcsin"))
        return FnAsin;
    if (lowered == QStringLiteral("acos") || lowered == QStringLiteral("arccos"))
        return FnAcos;
    if (lowered == QStringLiteral("atan") || lowered == QStringLiteral("arctan"))
        return FnAtan;
    if (lowered == QStringLiteral("ln"))
        return FnLn;
    if (lowered == QStringLiteral("log"))
        return FnLog;
    if (lowered == QStringLiteral("exp"))
        return FnExp;
    return -1;
}

bool isTrigFunction(int functionId) {
    return functionId == FnSin || functionId == FnCos || functionId == FnTan
        || functionId == FnSec || functionId == FnCsc || functionId == FnCot;
}

QString tokenName(const Token& token) {
    switch (token.type) {
    case TokenType::Number:
        return QStringLiteral("número");
    case TokenType::Constant:
        return QStringLiteral("constante");
    case TokenType::Function:
        return QStringLiteral("función");
    case TokenType::Fraction:
        return QStringLiteral("\\frac");
    case TokenType::Sqrt:
        return QStringLiteral("\\sqrt");
    case TokenType::Plus:
        return QStringLiteral("+");
    case TokenType::Minus:
        return QStringLiteral("-");
    case TokenType::Multiply:
        return QStringLiteral("×");
    case TokenType::Divide:
        return QStringLiteral("÷");
    case TokenType::Power:
        return QStringLiteral("^");
    case TokenType::LParen:
        return QStringLiteral("(");
    case TokenType::RParen:
        return QStringLiteral(")");
    case TokenType::LBracket:
        return QStringLiteral("[");
    case TokenType::RBracket:
        return QStringLiteral("]");
    case TokenType::LBrace:
        return QStringLiteral("{");
    case TokenType::RBrace:
        return QStringLiteral("}");
    case TokenType::Percent:
        return QStringLiteral("%");
    case TokenType::Factorial:
        return QStringLiteral("!");
    case TokenType::Underscore:
        return QStringLiteral("_");
    case TokenType::Equal:
        return QStringLiteral("=");
    case TokenType::Pipe:
        return QStringLiteral("|");
    case TokenType::End:
        return QStringLiteral("fin de la expresión");
    case TokenType::Invalid:
        break;
    }
    return QStringLiteral("token desconocido");
}

bool lexLatex(const QString& text, QVector<Token>& out, QString& error) {
    const qsizetype n = text.size();
    qsizetype i = 0;
    QVector<TokenType> leftDelimStack;

    while (i < n) {
        const QChar c = text.at(i);
        if (c.isSpace()) {
            ++i;
            continue;
        }

        if (c == '\\') {
            qsizetype j = i + 1;
            while (j < n && text.at(j).isLetter()) {
                ++j;
            }
            const QString command = text.mid(i + 1, j - i - 1);
            i = j;

            if (command.isEmpty()) {
                if (i >= n) {
                    error = QStringLiteral("comando LaTeX incompleto");
                    return false;
                }
                const QChar escaped = text.at(i);
                ++i;
                if (escaped == ',' || escaped == ';' || escaped == '!' || escaped == ' ' ||
                    escaped == ':' || escaped == 'q') {
                    continue; // spacing commands such as \, \; \! \ and \quad
                }
                if (escaped == '%') {
                    out.append(makeToken(TokenType::Percent));
                    continue;
                }
                const TokenType delim = delimiterType(escaped);
                if (delim != TokenType::Invalid) {
                    out.append(makeToken(delim));
                    continue;
                }
                error = QStringLiteral("comando LaTeX desconocido: \\%1").arg(escaped);
                return false;
            }

            while (i < n && text.at(i).isSpace()) {
                ++i;
            }

            if (command == QStringLiteral("left") || command == QStringLiteral("right")) {
                if (i >= n) {
                    error = QStringLiteral("delimitador ausente tras \\%1").arg(command);
                    return false;
                }
                QChar d = text.at(i);
                if (d == '\\' && i + 1 < n) {
                    d = text.at(i + 1);
                    ++i;
                }
                ++i;
                if (d == '.') {
                    if (command == QStringLiteral("right") && !leftDelimStack.isEmpty()) {
                        const TokenType opened = leftDelimStack.takeLast();
                        if (opened == TokenType::LParen)
                            out.append(makeToken(TokenType::RParen));
                        else if (opened == TokenType::LBracket)
                            out.append(makeToken(TokenType::RBracket));
                        else if (opened == TokenType::LBrace)
                            out.append(makeToken(TokenType::RBrace));
                    }
                    continue; // delimitador invisible \left. / \right.
                }
                TokenType delim = delimiterType(d);
                if (delim == TokenType::Invalid) {
                    error = QStringLiteral("delimitador no soportado en \\%1").arg(command);
                    return false;
                }
                if (command == QStringLiteral("left")) {
                    delim = openDelimiter(delim);
                    leftDelimStack.append(delim);
                } else if (!leftDelimStack.isEmpty()) {
                    leftDelimStack.removeLast();
                }
                out.append(makeToken(delim));
                continue;
            }

            if (command == QStringLiteral("times") || command == QStringLiteral("cdot") ||
                command == QStringLiteral("ast") || command == QStringLiteral("star")) {
                out.append(makeToken(TokenType::Multiply));
                continue;
            }
            if (command == QStringLiteral("div") || command == QStringLiteral("slash")) {
                out.append(makeToken(TokenType::Divide));
                continue;
            }
            if (command == QStringLiteral("sin") || command == QStringLiteral("sen")) {
                out.append(makeToken(TokenType::Function, 0.0, FnSin));
                continue;
            }
            if (command == QStringLiteral("cos")) {
                out.append(makeToken(TokenType::Function, 0.0, FnCos));
                continue;
            }
            if (command == QStringLiteral("tan") || command == QStringLiteral("tg")) {
                out.append(makeToken(TokenType::Function, 0.0, FnTan));
                continue;
            }
            if (command == QStringLiteral("sec")) {
                out.append(makeToken(TokenType::Function, 0.0, FnSec));
                continue;
            }
            if (command == QStringLiteral("csc") || command == QStringLiteral("cosec")) {
                out.append(makeToken(TokenType::Function, 0.0, FnCsc));
                continue;
            }
            if (command == QStringLiteral("cot") || command == QStringLiteral("ctg")) {
                out.append(makeToken(TokenType::Function, 0.0, FnCot));
                continue;
            }
            if (command == QStringLiteral("arcsin") || command == QStringLiteral("asin")) {
                out.append(makeToken(TokenType::Function, 0.0, FnAsin));
                continue;
            }
            if (command == QStringLiteral("arccos") || command == QStringLiteral("acos")) {
                out.append(makeToken(TokenType::Function, 0.0, FnAcos));
                continue;
            }
            if (command == QStringLiteral("arctan") || command == QStringLiteral("atan")) {
                out.append(makeToken(TokenType::Function, 0.0, FnAtan));
                continue;
            }
            if (command == QStringLiteral("ln")) {
                out.append(makeToken(TokenType::Function, 0.0, FnLn));
                continue;
            }
            if (command == QStringLiteral("log")) {
                out.append(makeToken(TokenType::Function, 0.0, FnLog));
                continue;
            }
            if (command == QStringLiteral("exp")) {
                out.append(makeToken(TokenType::Function, 0.0, FnExp));
                continue;
            }
            if (command == QStringLiteral("pi")) {
                out.append(makeToken(TokenType::Constant, kPi));
                continue;
            }
            if (command == QStringLiteral("frac") || command == QStringLiteral("dfrac") ||
                command == QStringLiteral("tfrac")) {
                out.append(makeToken(TokenType::Fraction));
                continue;
            }
            if (command == QStringLiteral("sqrt")) {
                out.append(makeToken(TokenType::Sqrt));
                continue;
            }
            if (command == QStringLiteral("mathrm") || command == QStringLiteral("text") ||
                command == QStringLiteral("mathbf") || command == QStringLiteral("mathit") ||
                command == QStringLiteral("mathsf") || command == QStringLiteral("mathtt") ||
                command == QStringLiteral("mathcal") || command == QStringLiteral("textbf") ||
                command == QStringLiteral("textit") || command == QStringLiteral("textrm") ||
                command == QStringLiteral("boldsymbol") || command == QStringLiteral("bm") ||
                command == QStringLiteral("operatorname") ||
                command == QStringLiteral("bar") || command == QStringLiteral("overline")) {
                // \operatorname{sen}, \mathrm{sen}, \text{sen}, \operatorname{sin}…
                qsizetype k = i;
                while (k < n && text.at(k).isSpace())
                    ++k;
                if (k < n && text.at(k) == '{') {
                    const qsizetype close = text.indexOf('}', k + 1);
                    if (close > k) {
                        const int function = functionFromName(text.mid(k + 1, close - k - 1));
                        if (function >= 0) {
                            out.append(makeToken(TokenType::Function, 0.0, function));
                            i = close + 1;
                            continue;
                        }
                    }
                }
                continue; // envolturas transparentes (\mathrm{2}, \text{3}, \bar{0}, …)
            }
            if (command == QStringLiteral("quad") || command == QStringLiteral("qquad") ||
                command == QStringLiteral("circ") || command == QStringLiteral("displaystyle") ||
                command == QStringLiteral("textstyle") || command == QStringLiteral("scriptstyle") ||
                command == QStringLiteral("scriptscriptstyle") || command == QStringLiteral("limits") ||
                command == QStringLiteral("nolimits") || command == QStringLiteral("bigl") ||
                command == QStringLiteral("bigr") || command == QStringLiteral("Bigl") ||
                command == QStringLiteral("Bigr") || command == QStringLiteral("biggl") ||
                command == QStringLiteral("biggr") || command == QStringLiteral("big") ||
                command == QStringLiteral("Big") || command == QStringLiteral("bigg") ||
                command == QStringLiteral("Bigg")) {
                continue; // spacing / degree marks / sizing decorators
            }

            error = QStringLiteral("función o comando desconocido: \\%1").arg(command);
            return false;
        }

        const bool startsWithSeparator = (c == '.' || c == ',');
        const qsizetype afterSeparator = startsWithSeparator
            ? i + 1 + spacingRunLength(text, i + 1)
            : i;
        const bool startsNumber = c.isDigit()
            || (startsWithSeparator && afterSeparator < n && text.at(afterSeparator).isDigit());
        if (startsNumber) {
            QString number;
            bool hasSeparator = false;
            qsizetype j = i;
            while (j < n) {
                const QChar d = text.at(j);
                if (d.isDigit()) {
                    number.append(d);
                    ++j;
                    continue;
                }
                if (!hasSeparator && (d == '.' || d == ',')) {
                    const qsizetype next = j + 1 + spacingRunLength(text, j + 1);
                    if (next < n && text.at(next).isDigit()) {
                        hasSeparator = true;
                        number.append('.');
                        j = next;
                        continue;
                    }
                }
                // Dígitos separados solo por espacios / espaciadores LaTeX forman
                // un único número ("1 0 0" = 100, "1 2 . 5" = 12.5), salvo justo tras `_` ("\log_2 8").
                const bool afterSubscript = !out.isEmpty() && out.last().type == TokenType::Underscore;
                const qsizetype spaces = afterSubscript ? 0 : spacingRunLength(text, j);
                if (spaces > 0) {
                    const qsizetype next = j + spaces;
                    if (next < n && (text.at(next).isDigit()
                                     || ((text.at(next) == '.' || text.at(next) == ',')
                                         && !hasSeparator))) {
                        j = next;
                        continue;
                    }
                }
                break;
            }
            i = j;
            number.replace(',', '.');
            bool ok = false;
            const double value = number.toDouble(&ok);
            if (!ok) {
                error = QStringLiteral("número inválido: %1").arg(number);
                return false;
            }
            out.append(makeToken(TokenType::Number, value));
            continue;
        }

        if (c.isLetter()) {
            if ((c == 'x' || c == 'X') && !(i + 1 < n && text.at(i + 1).isLetter())) {
                const bool prevIsOperand = !out.isEmpty()
                    && (out.last().type == TokenType::Number
                        || out.last().type == TokenType::Constant
                        || out.last().type == TokenType::RParen
                        || out.last().type == TokenType::RBracket
                        || out.last().type == TokenType::RBrace
                        || out.last().type == TokenType::Pipe
                        || out.last().type == TokenType::Factorial
                        || out.last().type == TokenType::Percent);
                qsizetype next = i + 1;
                while (next < n && text.at(next).isSpace())
                    ++next;
                const QChar nc = (next < n) ? text.at(next) : QChar();
                const bool nextIsOperand = (next < n)
                    && (nc.isDigit() || nc == '\\' || nc == '(' || nc == '{' || nc == '['
                        || nc == '|' || nc.unicode() == 0x03C0 || nc.unicode() == 0x221A);
                if (prevIsOperand && nextIsOperand) {
                    out.append(makeToken(TokenType::Multiply));
                    ++i;
                    continue;
                }
            }
            qsizetype j = i + 1;
            while (j < n && text.at(j).isLetter()) {
                ++j;
            }
            const QString word = text.mid(i, j - i);
            const int function = functionFromName(word);
            if (function >= 0) {
                // Funciones en español / sin barra: "sen 30", "sen30", "tg45"…
                out.append(makeToken(TokenType::Function, 0.0, function));
                i = j;
                continue;
            }
            if (word.compare(QStringLiteral("e"), Qt::CaseInsensitive) != 0) {
                error = QStringLiteral("variable no soportada: %1").arg(word);
                return false;
            }
            out.append(makeToken(TokenType::Constant, kE));
            i = j;
            continue;
        }

        ++i;
        switch (c.unicode()) {
        case '+':
            out.append(makeToken(TokenType::Plus));
            break;
        case '-':
        case 0x2212: // Unicode minus −
            out.append(makeToken(TokenType::Minus));
            break;
        case '*':
        case 0x00D7: // ×
        case 0x00B7: // ·
            out.append(makeToken(TokenType::Multiply));
            break;
        case '/':
        case ':':
        case 0x00F7: // ÷
            out.append(makeToken(TokenType::Divide));
            break;
        case 0x03C0: // π
            out.append(makeToken(TokenType::Constant, kPi));
            break;
        case '^':
            out.append(makeToken(TokenType::Power));
            break;
        case '(':
            out.append(makeToken(TokenType::LParen));
            break;
        case ')':
            out.append(makeToken(TokenType::RParen));
            break;
        case '[':
            out.append(makeToken(TokenType::LBracket));
            break;
        case ']':
            out.append(makeToken(TokenType::RBracket));
            break;
        case '{':
            out.append(makeToken(TokenType::LBrace));
            break;
        case '}':
            out.append(makeToken(TokenType::RBrace));
            break;
        case '%':
            out.append(makeToken(TokenType::Percent));
            break;
        case '!':
            out.append(makeToken(TokenType::Factorial));
            break;
        case '_':
            out.append(makeToken(TokenType::Underscore));
            break;
        case '=':
            out.append(makeToken(TokenType::Equal));
            break;
        case '|':
            out.append(makeToken(TokenType::Pipe));
            break;
        case '?':
            if (out.isEmpty() || out.last().type != TokenType::Equal) {
                error = QStringLiteral("carácter desconocido: ?");
                return false;
            }
            break; // trailing "=?" from the OCR
        default:
            error = QStringLiteral("carácter desconocido: %1").arg(c);
            return false;
        }
    }

    out.append(makeToken(TokenType::End));
    return true;
}

class Parser {
public:
    explicit Parser(const QVector<Token>& tokens) : m_tokens(tokens) {}

    bool parse(double& out) {
        double value = 0.0;
        if (!parseExpression(value)) {
            return false;
        }
        if (current().type == TokenType::Equal) {
            advance(); // tolerate a single trailing "=" (or "=?")
        }
        if (current().type != TokenType::End) {
            return fail(QStringLiteral("token inesperado al final: %1").arg(tokenName(current())));
        }
        if (!std::isfinite(value)) {
            return fail(QStringLiteral("resultado no finito (NaN o infinito)"));
        }
        out = value;
        return true;
    }

    QString error() const { return m_error; }

private:
    const Token& current() const { return m_tokens[m_pos]; }

    void advance() {
        if (current().type != TokenType::End) {
            ++m_pos;
        }
    }

    bool match(TokenType type) {
        if (current().type == type) {
            advance();
            return true;
        }
        return false;
    }

    bool fail(const QString& message) {
        if (m_error.isEmpty()) {
            m_error = message;
        }
        return false;
    }

    bool parseExpression(double& out) {
        if (!parseTerm(out)) {
            return false;
        }
        for (;;) {
            if (current().type == TokenType::Plus) {
                advance();
                double rhs = 0.0;
                if (!parseTerm(rhs)) {
                    return false;
                }
                out += rhs;
            } else if (current().type == TokenType::Minus) {
                advance();
                double rhs = 0.0;
                if (!parseTerm(rhs)) {
                    return false;
                }
                out -= rhs;
            } else {
                return true;
            }
        }
    }

    bool parseTerm(double& out) {
        if (!parseUnary(out)) {
            return false;
        }
        for (;;) {
            const TokenType type = current().type;
            if (type == TokenType::Multiply || type == TokenType::Divide) {
                advance();
                if (type == TokenType::Multiply && current().type == TokenType::Plus)
                    return fail(QStringLiteral("operador + inesperado tras multiplicación"));
                double rhs = 0.0;
                if (!parseUnary(rhs)) {
                    return false;
                }
                if (type == TokenType::Divide && rhs == 0.0) {
                    return fail(QStringLiteral("división por cero"));
                }
                out = (type == TokenType::Multiply) ? out * rhs : out / rhs;
            } else if (isPrimaryStart(type) && !(type == TokenType::Pipe && m_pipeDepth > 0)) {
                double rhs = 0.0;
                if (!parseUnary(rhs)) {
                    return false;
                }
                out *= rhs; // implicit multiplication: 2(3+1), 2\pi, )(, 3x4
            } else {
                return true;
            }
        }
    }

    bool parseUnary(double& out) {
        if (match(TokenType::Plus)) {
            return parseUnary(out);
        }
        if (match(TokenType::Minus)) {
            double value = 0.0;
            if (!parseUnary(value)) {
                return false;
            }
            out = -value;
            return true;
        }
        return parsePower(out);
    }

    bool parsePower(double& out) {
        if (!parsePostfix(out)) {
            return false;
        }
        if (match(TokenType::Power)) {
            double exponent = 0.0;
            if (!parseUnary(exponent)) {
                return false;
            }
            const double value = std::pow(out, exponent);
            if (!std::isfinite(value)) {
                return fail(QStringLiteral("potencia no real o no finita"));
            }
            out = value;
        }
        return true;
    }

    bool parsePostfix(double& out) {
        if (!parsePrimary(out)) {
            return false;
        }
        for (;;) {
            if (match(TokenType::Factorial)) {
                const double n = out;
                if (!(n >= 0.0 && n <= 20.0) || std::fabs(n - std::round(n)) > 1e-9) {
                    return fail(QStringLiteral("factorial definido solo para enteros de 0 a 20"));
                }
                double value = 1.0;
                for (int k = 2; k <= static_cast<int>(std::round(n)); ++k) {
                    value *= static_cast<double>(k);
                }
                out = value;
            } else if (match(TokenType::Percent)) {
                out /= 100.0;
            } else {
                return true;
            }
        }
    }

    bool parsePrimary(double& out) {
        const Token token = current();
        switch (token.type) {
        case TokenType::Number:
        case TokenType::Constant:
            advance();
            out = token.number;
            return true;
        case TokenType::Function:
            return parseFunction(out);
        case TokenType::Fraction:
            return parseFraction(out);
        case TokenType::Sqrt:
            return parseSqrt(out);
        case TokenType::LParen:
        case TokenType::LBracket:
        case TokenType::LBrace:
            return parseGroup(out);
        case TokenType::Pipe: {
            advance();
            ++m_pipeDepth;
            const bool ok = parseExpression(out);
            --m_pipeDepth;
            if (!ok)
                return false;
            if (!match(TokenType::Pipe))
                return fail(QStringLiteral("valor absoluto sin cerrar"));
            out = std::fabs(out);
            return true;
        }
        case TokenType::End:
            return fail(QStringLiteral("expresión incompleta"));
        default:
            return fail(QStringLiteral("se esperaba un número, encontrado %1").arg(tokenName(token)));
        }
    }

    bool parseGroup(double& out) {
        TokenType closing = TokenType::Invalid;
        switch (current().type) {
        case TokenType::LParen:
            closing = TokenType::RParen;
            break;
        case TokenType::LBracket:
            closing = TokenType::RBracket;
            break;
        case TokenType::LBrace:
            closing = TokenType::RBrace;
            break;
        default:
            return fail(QStringLiteral("se esperaba un paréntesis de apertura"));
        }
        advance();
        double value = 0.0;
        if (!parseExpression(value)) {
            return false;
        }
        if (current().type != closing) {
            return fail(QStringLiteral("paréntesis o grupo sin cerrar"));
        }
        advance();
        out = value;
        return true;
    }

    bool parseAtomOrGroup(double& out) {
        if (isGroupStart(current().type)) {
            return parseGroup(out);
        }
        return parsePower(out);
    }

    bool parseFracArg(double& out) {
        if (isGroupStart(current().type))
            return parseGroup(out);
        if (current().type == TokenType::Number || current().type == TokenType::Constant) {
            out = current().number;
            advance();
            return true;
        }
        if (match(TokenType::Pipe)) {
            if (!parseExpression(out))
                return false;
            if (!match(TokenType::Pipe))
                return fail(QStringLiteral("valor absoluto sin cerrar"));
            out = std::fabs(out);
            return true;
        }
        return false;
    }

    bool parseFraction(double& out) {
        advance(); // \frac, \dfrac or \tfrac
        double numerator = 0.0;
        if (!parseFracArg(numerator)) {
            return fail(QStringLiteral("se esperaba el numerador de \\frac"));
        }
        double denominator = 0.0;
        if (!parseFracArg(denominator)) {
            return fail(QStringLiteral("se esperaba el denominador de \\frac"));
        }
        if (denominator == 0.0) {
            return fail(QStringLiteral("división por cero en \\frac"));
        }
        out = numerator / denominator;
        return true;
    }

    bool parseSqrt(double& out) {
        advance(); // \sqrt
        double index = 2.0;
        if (match(TokenType::LBracket)) {
            double rootIndex = 0.0;
            if (!parseExpression(rootIndex)) {
                return false;
            }
            if (!match(TokenType::RBracket)) {
                return fail(QStringLiteral("corchete sin cerrar en \\sqrt"));
            }
            if (!(rootIndex > 0.0) || std::fabs(rootIndex - std::round(rootIndex)) > 1e-9) {
                return fail(QStringLiteral("índice de raíz inválido"));
            }
            index = std::round(rootIndex);
        }
        double value = 0.0;
        if (!parseAtomOrGroup(value)) {
            return false;
        }
        if (value < 0.0 && std::fmod(index, 2.0) == 0.0) {
            return fail(QStringLiteral("raíz cuadrada de un número negativo"));
        }
        const double result = std::pow(std::fabs(value), 1.0 / index);
        if (!std::isfinite(result)) {
            return fail(QStringLiteral("raíz no finita"));
        }
        out = (value < 0.0) ? -result : result;
        return true;
    }

    bool parseFunction(double& out) {
        const int function = current().functionId;
        advance();

        double base = 10.0;
        double x = 0.0;
        double trigPower = 1.0;
        bool hasTrigPower = false;
        bool argumentResolved = false;

        if (match(TokenType::Underscore)) {
            if (isTrigFunction(function)) {
                // El OCR baja el argumento ("sen_{30}", "\mathrm{sen}_{30}"):
                // un subíndice numérico tras una trigonométrica ES su argumento.
                if (isGroupStart(current().type)) {
                    if (!parseGroup(x))
                        return false;
                } else if (current().type == TokenType::Number) {
                    x = current().number;
                    advance();
                } else {
                    return fail(QStringLiteral("se esperaba el argumento tras el subíndice de la función"));
                }
                argumentResolved = true;
            } else if (function != FnLog) {
                return fail(QStringLiteral("subíndice solo válido en \\log o funciones trigonométricas"));
            } else {
                double logBase = 0.0;
                if (isGroupStart(current().type)) {
                    if (!parseGroup(logBase))
                        return false;
                } else if (current().type == TokenType::Number) {
                    logBase = current().number;
                    advance();
                } else {
                    return fail(QStringLiteral("se esperaba la base de \\log"));
                }
                if (!(logBase > 0.0) || std::fabs(logBase - 1.0) < 1e-15) {
                    return fail(QStringLiteral("base de logaritmo inválida"));
                }
                base = logBase;
            }
        } else if (isTrigFunction(function) && match(TokenType::Power)) {
            // Soporta tanto potencias reales ("\sin^{2}(30)") como argumentos
            // ligeramente elevados al escribir a mano ("\sin^{45}").
            double expVal = 0.0;
            if (isGroupStart(current().type)) {
                if (!parseGroup(expVal))
                    return false;
            } else if (current().type == TokenType::Number) {
                expVal = current().number;
                advance();
            } else {
                return fail(QStringLiteral("se esperaba el exponente de la función trigonométrica"));
            }
            if (isPrimaryStart(current().type)) {
                trigPower = expVal;
                hasTrigPower = true;
            } else {
                x = expVal;
                argumentResolved = true;
            }
        }

        const qsizetype argStart = m_pos;
        if (!argumentResolved) {
            if (match(TokenType::Plus)) {
                if (!parseAtomOrGroup(x))
                    return false;
            } else if (match(TokenType::Minus)) {
                if (!parseAtomOrGroup(x))
                    return false;
                x = -x;
            } else if (!parseAtomOrGroup(x)) {
                return false;
            }
        }
        bool argHasPi = false;
        for (qsizetype k = argStart; k < m_pos; ++k) {
            if (m_tokens[k].type == TokenType::Constant && std::fabs(m_tokens[k].number - kPi) < 1e-9) {
                argHasPi = true;
                break;
            }
        }
        int effectiveFn = function;
        if (hasTrigPower && std::fabs(trigPower + 1.0) < 1e-9) {
            if (function == FnSin) { effectiveFn = FnAsin; hasTrigPower = false; }
            else if (function == FnCos) { effectiveFn = FnAcos; hasTrigPower = false; }
            else if (function == FnTan) { effectiveFn = FnAtan; hasTrigPower = false; }
        }

        const double rad = argHasPi ? x : (x * kPi / 180.0);
        // cos 90°, sen 180°, tan 180°… son 0: el resto (6e-17) es error de redondeo.
        const auto exactZero = [](double v) { return std::fabs(v) < 1e-14 ? 0.0 : v; };
        switch (effectiveFn) {
        case FnAsin:
            if (x < -1.0 || x > 1.0)
                return fail(QStringLiteral("arcsin fuera de dominio [-1, 1]"));
            out = std::asin(x) * 180.0 / kPi;
            if (std::fabs(out) < 1e-12)
                out = 0.0;
            else if (std::fabs(out - std::round(out)) < 1e-12)
                out = std::round(out);
            return true;
        case FnAcos:
            if (x < -1.0 || x > 1.0)
                return fail(QStringLiteral("arccos fuera de dominio [-1, 1]"));
            out = std::acos(x) * 180.0 / kPi;
            if (std::fabs(out) < 1e-12)
                out = 0.0;
            else if (std::fabs(out - std::round(out)) < 1e-12)
                out = std::round(out);
            return true;
        case FnAtan:
            out = std::atan(x) * 180.0 / kPi;
            if (std::fabs(out) < 1e-12)
                out = 0.0;
            else if (std::fabs(out - std::round(out)) < 1e-12)
                out = std::round(out);
            return true;
        case FnSin:
            out = exactZero(std::sin(rad));
            break;
        case FnCos:
            out = exactZero(std::cos(rad));
            break;
        case FnTan:
            if (std::fabs(std::cos(rad)) < 1e-12)
                return fail(QStringLiteral("tangente indefinida"));
            out = exactZero(std::tan(rad));
            break;
        case FnSec: {
            const double c = std::cos(rad);
            if (std::fabs(c) < 1e-12)
                return fail(QStringLiteral("secante indefinida"));
            out = 1.0 / c;
            break;
        }
        case FnCsc: {
            const double s = std::sin(rad);
            if (std::fabs(s) < 1e-12)
                return fail(QStringLiteral("cosecante indefinida"));
            out = 1.0 / s;
            break;
        }
        case FnCot: {
            const double s = std::sin(rad);
            if (std::fabs(s) < 1e-12)
                return fail(QStringLiteral("cotangente indefinida"));
            out = exactZero(std::cos(rad) / s);
            break;
        }
        case FnLn:
            if (!(x > 0.0)) {
                return fail(QStringLiteral("ln definido solo para valores positivos"));
            }
            out = std::log(x);
            return true;
        case FnLog:
            if (!(x > 0.0)) {
                return fail(QStringLiteral("log definido solo para valores positivos"));
            }
            out = std::log(x) / std::log(base);
            return true;
        case FnExp:
            out = std::exp(x);
            if (!std::isfinite(out))
                return fail(QStringLiteral("exp no finita"));
            return true;
        default:
            return fail(QStringLiteral("función desconocida"));
        }

        if (hasTrigPower) {
            const double powered = std::pow(out, trigPower);
            if (!std::isfinite(powered))
                return fail(QStringLiteral("potencia trigonométrica no finita"));
            out = powered;
        }
        // Evitar residuos de coma flotante como cos(90°) = 6.12e-17 o sin(180°) = 1.22e-16.
        if (std::fabs(out) < 1e-12)
            out = 0.0;
        else if (std::fabs(out - std::round(out)) < 1e-12)
            out = std::round(out);
        return true;
    }

    QVector<Token> m_tokens;
    qsizetype m_pos = 0;
    int m_pipeDepth = 0;
    QString m_error;
};

} // namespace

namespace {

// Quita comandos de formato/decoración del OCR (\mathrm, \text, \mathbf,
// \operatorname, \bar, \overline) junto con sus llaves para que no partan un
// número ("4 \bar{\mathrm{O \%}}" -> "4 0 \%") ni escondan nombres de función.
QString unwrapTransparentLatexCommands(QString s) {
    static const QRegularExpression cmdRe(
        QStringLiteral(R"(\\(?:mathrm|text|mathbf|mathit|mathsf|mathtt|mathcal|textbf|textit|textrm|boldsymbol|bm|operatorname\*?|bar|overline)\s*\{)"));
    for (int pass = 0; pass < 6; ++pass) {
        const QRegularExpressionMatch m = cmdRe.match(s);
        if (!m.hasMatch())
            break;
        const qsizetype start = m.capturedStart();
        const qsizetype braceOpen = m.capturedEnd() - 1;
        int depth = 1;
        qsizetype pos = braceOpen + 1;
        while (pos < s.size() && depth > 0) {
            if (s.at(pos) == '\\' && pos + 1 < s.size()) {
                pos += 2;
                continue;
            }
            if (s.at(pos) == '{')
                ++depth;
            else if (s.at(pos) == '}')
                --depth;
            ++pos;
        }
        if (depth != 0)
            break;
        const qsizetype braceClose = pos - 1;
        const QString inner = s.mid(braceOpen + 1, braceClose - braceOpen - 1);
        qsizetype prev = start - 1;
        while (prev >= 0 && s.at(prev).isSpace())
            --prev;
        const bool keepBraces = prev >= 0 && (s.at(prev) == '^' || s.at(prev) == '_');
        const QString replacement = keepBraces
            ? (QStringLiteral("{") + inner + QStringLiteral("}"))
            : (QStringLiteral(" ") + inner + QStringLiteral(" "));
        s.replace(start, braceClose - start + 1, replacement);
    }
    return s;
}

// Normaliza salidas típicas de pix2text-mfr-1.5 en escritura a mano en español:
// grados (30^\circ, 30°), funciones separadas por espacios ("S e n 3 0"),
// "S" manuscrita leída como \zeta/\varsigma/\varrho/\beta/3 delante de "e n"
// y dígitos confundidos con letras.
QString normalizeOcrLatex(QString s) {
    // Caracteres Unicode frecuentes cuando el respaldo de texto OCR reconoce la línea.
    s.replace(QChar(0x221A), QStringLiteral(" \\sqrt "));
    s.replace(QChar(0x00B2), QStringLiteral("^{2}"));
    s.replace(QChar(0x00B3), QStringLiteral("^{3}"));
    s.replace(QChar(0x2013), QLatin1Char('-'));
    s.replace(QChar(0x2014), QLatin1Char('-'));

    // Quitar signos de grado ("30^{\circ}", "30^\circ", "30^o", "30^{\bullet}", "30°") ANTES de o->0.
    static const QRegularExpression degreeBraced(QStringLiteral(R"(\^\s*\{\s*\\(?:circ|bullet)\s*\})"));
    static const QRegularExpression degreeBare(QStringLiteral(R"(\^\s*\\(?:circ|bullet)(?![A-Za-z]))"));
    static const QRegularExpression degreeLetterO(
        QStringLiteral(R"((?<=[0-9])\s*\^\s*(?:\{\s*[oO]\s*\}|[oO](?![A-Za-z0-9])))"));
    s.replace(degreeBraced, QStringLiteral(" "));
    s.replace(degreeBare, QStringLiteral(" "));
    s.replace(degreeLetterO, QStringLiteral(" "));
    s.replace(QChar(0x00B0), QLatin1Char(' '));

    s = unwrapTransparentLatexCommands(std::move(s));

    // Normalizar \frac sin llaves para evitar que el lexer fusione "1 2" en "12".
    static const QRegularExpression fracTwoDigitsRe(
        QStringLiteral(R"(\\(?:d|t)?frac\s+([0-9])\s+([0-9])(?![0-9.]))"));
    static const QRegularExpression fracNumUnbracedRe(
        QStringLiteral(R"(\\(?:d|t)?frac\s+(\\pi|[0-9]+)\s*\{)"));
    static const QRegularExpression fracDenUnbracedRe(
        QStringLiteral(R"(\\(?:d|t)?frac\s*\{([^{}]+)\}\s*([0-9]+|\\pi)(?![0-9.]))"));
    s.replace(fracTwoDigitsRe, QStringLiteral("\\frac{\\1}{\\2}"));
    s.replace(fracNumUnbracedRe, QStringLiteral("\\frac{\\1}{"));
    s.replace(fracDenUnbracedRe, QStringLiteral("\\frac{\\1}{\\2}"));

    // "Sen"/"Sin" leído con subíndice: "\zeta_{\mathrm{e n 3 0}}", "S_{\mathrm{in}} 4 S".
    static const QRegularExpression senSubRe(
        QStringLiteral(R"((?:(?<![\\0-9A-Za-z])[sS35]|\\(?:zeta|varsigma|varrho|beta|xi))\s*_\s*\{\s*[ei]\s*n\b([^}]*)\})"),
        QRegularExpression::CaseInsensitiveOption);
    s.replace(senSubRe, QStringLiteral(" \\sin \\1 "));

    // "Sen/Sin 45" donde el OCR lee S como 3/5/\zeta y eleva el primer dígito ("3 e n^{4} 5" -> "\sin 45").
    // Solo fusiona 1 dígito elevado + 1 dígito (evita "3 e n^{2} . 5" y "\zeta e n^{2} 1 S").
    static const QRegularExpression misreadSenLiftedDigit(
        QStringLiteral(R"((?:(?<![\\0-9A-Za-z])[35]|\\(?:zeta|varsigma|varrho|beta|xi))\s*[ei]\s*n\s*\^\s*\{\s*([0-9])\s*\}\s*([0-9sS])(?!\s*[0-9sS]))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression misreadSenLiftedGroup(
        QStringLiteral(R"((?:(?<![\\0-9A-Za-z])[35]|\\(?:zeta|varsigma|varrho|beta|xi))\s*[ei]\s*n\s*\^\s*\{\s*([0-9sS\s]+)\s*\}(?!\s*[0-9.(]))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression misreadSenPlain(
        QStringLiteral(R"((?:(?<![\\0-9A-Za-z])[35]|\\(?:zeta|varsigma|varrho|beta|xi))\s*[ei]\s*n(?![A-Za-z])(?!\s*\^))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression misreadTan(
        QStringLiteral(R"(\\tau\s*(?:a\s*n|g)(?![A-Za-z]))"),
        QRegularExpression::CaseInsensitiveOption);
    s.replace(misreadSenLiftedDigit, QStringLiteral(" \\sin \\1\\2"));
    s.replace(misreadSenLiftedGroup, QStringLiteral(" \\sin \\1 "));
    s.replace(misreadSenPlain, QStringLiteral(" \\sin "));
    s.replace(misreadTan, QStringLiteral(" \\tan "));

    // Funciones con letras separadas por espacios ("S e n", "s i n", "c o s", "t a n", "t g", "s e c", "c s c", "c o t", "c t g", "l o g", "l n").
    // Se aplican ANTES de fixDigitLookalikes para no convertir 'o' en '0' ni 'l' en '1' dentro de cos/cot/log/ln.
    static const QRegularExpression spacedAsin(
        QStringLiteral(R"((?<![\\A-Za-z])(?:[aA]\s*[rR]\s*[cC]\s*[sS]\s*[ieIE]\s*[nN]|[aA]\s*[sS]\s*[iI]\s*[nN])(?![A-Za-z]))"));
    static const QRegularExpression spacedAcos(
        QStringLiteral(R"((?<![\\A-Za-z])(?:[aA]\s*[rR]\s*[cC]\s*[cC]\s*[oO]\s*[sS]|[aA]\s*[cC]\s*[oO]\s*[sS])(?![A-Za-z]))"));
    static const QRegularExpression spacedAtan(
        QStringLiteral(R"((?<![\\A-Za-z])(?:[aA]\s*[rR]\s*[cC]\s*[tT]\s*[aA]\s*[nN]|[aA]\s*[tT]\s*[aA]\s*[nN])(?![A-Za-z]))"));
    static const QRegularExpression spacedSin(
        QStringLiteral(R"((?<![\\A-Za-z])(?:[sS]\s*[eE]\s*[nN]|[sS]\s*[iI]\s*[nN])(?![A-Za-z]))"));
    static const QRegularExpression spacedCos(
        QStringLiteral(R"((?<![\\A-Za-z])[cC]\s*[oO]\s*[sS](?![A-Za-z]))"));
    static const QRegularExpression spacedTan(
        QStringLiteral(R"((?<![\\A-Za-z])(?:[tT]\s*[aA]\s*[nN]|[tT]\s*[gG])(?![A-Za-z]))"));
    static const QRegularExpression spacedSec(
        QStringLiteral(R"((?<![\\A-Za-z])[sS]\s*[eE]\s*[cC](?![A-Za-z]))"));
    static const QRegularExpression spacedCsc(
        QStringLiteral(R"((?<![\\A-Za-z])(?:[cC]\s*[sS]\s*[cC]|[cC]\s*[oO]\s*[sS]\s*[eE]\s*[cC])(?![A-Za-z]))"));
    static const QRegularExpression spacedCot(
        QStringLiteral(R"((?<![\\A-Za-z])(?:[cC]\s*[oO]\s*[tT]|[cC]\s*[tT]\s*[gG])(?![A-Za-z]))"));
    static const QRegularExpression spacedLog(
        QStringLiteral(R"((?<![\\A-Za-z])[lL]\s*[oO]\s*[gG](?![A-Za-z]))"));
    static const QRegularExpression spacedLn(
        QStringLiteral(R"((?<![\\A-Za-z])[lL]\s*[nN](?![A-Za-z]))"));
    s.replace(spacedAsin, QStringLiteral("\\arcsin "));
    s.replace(spacedAcos, QStringLiteral("\\arccos "));
    s.replace(spacedAtan, QStringLiteral("\\arctan "));
    s.replace(spacedSin, QStringLiteral("\\sin "));
    s.replace(spacedCos, QStringLiteral("\\cos "));
    s.replace(spacedTan, QStringLiteral("\\tan "));
    s.replace(spacedSec, QStringLiteral("\\sec "));
    s.replace(spacedCsc, QStringLiteral("\\csc "));
    s.replace(spacedCot, QStringLiteral("\\cot "));
    s.replace(spacedLog, QStringLiteral("\\log "));
    s.replace(spacedLn, QStringLiteral("\\ln "));

    // Dígitos confundidos con letras sueltas (el evaluador no admite variables).
    static const QRegularExpression iota(QStringLiteral(R"(\\iota(?![A-Za-z]))"));
    static const QRegularExpression ellAfterDigit(QStringLiteral(R"((?<=[0-9])\s*\\ell(?![A-Za-z]))"));
    static const QRegularExpression ellBeforeDigit(QStringLiteral(R"(\\ell(?=\s*[0-9]))"));
    static const QRegularExpression one(QStringLiteral(R"((?<![\\A-Za-z])[lI](?![A-Za-z]))"));
    static const QRegularExpression zero(QStringLiteral(R"((?<![\\A-Za-z])[oO](?![A-Za-z]))"));
    static const QRegularExpression fiveAfterDigit(QStringLiteral(R"((?<=[0-9])\s*[sS](?![A-Za-z]))"));
    static const QRegularExpression fiveBeforeDigit(QStringLiteral(R"((?<![\\A-Za-z])[sS](?=\s*[0-9]))"));
    // "\sqrt{q_{0}}" o "q 0" cuando el OCR confunde un "9" manuscrito con "q".
    static const QRegularExpression nineSubDigits(QStringLiteral(R"((?<![\\A-Za-z])q\s*_\s*\{\s*([0-9oO\s]+)\s*\})"));
    static const QRegularExpression nineNearDigit(QStringLiteral(R"((?<![\\A-Za-z])q(?=\s*[0-9]))"));
    s.replace(iota, QStringLiteral("1"));
    s.replace(ellAfterDigit, QStringLiteral("1"));
    s.replace(ellBeforeDigit, QStringLiteral("1"));
    s.replace(one, QStringLiteral("1"));
    s.replace(zero, QStringLiteral("0"));
    s.replace(nineSubDigits, QStringLiteral("9\\1"));
    s.replace(nineNearDigit, QStringLiteral("9"));
    s.replace(fiveAfterDigit, QStringLiteral("5"));
    s.replace(fiveBeforeDigit, QStringLiteral("5"));
    return s;
}

} // namespace

MathEvalResult evaluateLatex(const QString& rawLatex) {
    MathEvalResult result;
    const QString latex = normalizeOcrLatex(rawLatex);
    if (latex.trimmed().isEmpty()) {
        result.error = QStringLiteral("expresión vacía");
        return result;
    }

    QVector<Token> tokens;
    QString error;
    if (!lexLatex(latex, tokens, error)) {
        result.error = error;
        return result;
    }

    Parser parser(tokens);
    double value = 0.0;
    if (!parser.parse(value)) {
        result.error = parser.error().isEmpty() ? QStringLiteral("expresión inválida") : parser.error();
        return result;
    }

    result.ok = true;
    result.value = value;
    return result;
}

QString formatMathResult(double value) {
    if (!std::isfinite(value)) {
        return QStringLiteral("?");
    }
    if (value == 0.0) {
        return QStringLiteral("0");
    }

    const double magnitude = std::fabs(value);
    if (magnitude >= 1e12 || magnitude < 1e-6) {
        QString scientific = QString::number(value, 'e', 6);
        const qsizetype exponentAt = scientific.indexOf('e');
        QString mantissa = scientific.left(exponentAt);
        const QString exponent = scientific.mid(exponentAt);
        while (mantissa.endsWith('0')) {
            mantissa.chop(1);
        }
        if (mantissa.endsWith('.')) {
            mantissa.chop(1);
        }
        return mantissa + exponent;
    }

    if (value == std::round(value)) {
        return QString::number(static_cast<long long>(value));
    }

    QString decimal = QString::number(value, 'f', 6);
    while (decimal.endsWith('0')) {
        decimal.chop(1);
    }
    if (decimal.endsWith('.')) {
        decimal.chop(1);
    }
    return decimal;
}

namespace {

bool bestRational(double value, long long maxDen, double tol, long long& outNum, long long& outDen) {
    if (!std::isfinite(value) || value < 0.0 || value >= 1e9)
        return false;
    long long h0 = 0, h1 = 1, k0 = 1, k1 = 0;
    double x = value;
    for (int i = 0; i < 32; ++i) {
        const double a = std::floor(x);
        if (a > 1e12)
            break;
        const long long ai = static_cast<long long>(a);
        const long long h2 = ai * h1 + h0;
        const long long k2 = ai * k1 + k0;
        if (k2 > maxDen)
            break;
        h0 = h1; h1 = h2;
        k0 = k1; k1 = k2;
        const double frac = x - a;
        if (std::fabs(value - double(h1) / double(k1)) <= tol || frac < 1e-12)
            break;
        x = 1.0 / frac;
    }
    if (k1 < 1 || std::fabs(value - double(h1) / double(k1)) > tol)
        return false;
    outNum = h1;
    outDen = k1;
    return true;
}

} // namespace

QString formatMathResultAsFraction(double value) {
    if (!std::isfinite(value))
        return formatMathResult(value);
    const double rounded = std::round(value);
    if (std::fabs(value - rounded) <= 1e-11 * std::max(1.0, std::fabs(value)))
        return formatMathResult(rounded == 0.0 ? 0.0 : rounded);
    const double magnitude = std::fabs(value);
    if (magnitude >= 1e9)
        return formatMathResult(value);
    const QString sign = value < 0.0 ? QStringLiteral("-") : QString();

    // 1) Fracción racional exacta a/b (p. ej. 0.5 -> 1/2, 0.75 -> 3/4).
    {
        long long num = 0, den = 1;
        const double tol = 1e-9 * std::max(1.0, magnitude);
        if (bestRational(magnitude, 1000, tol, num, den) && den > 1)
            return QStringLiteral("%1%2/%3").arg(sign).arg(num).arg(den);
    }

    // 2) Radical racionalizado exacto (a√r)/b (p. ej. sen 45° -> √2/2,
    //    cos 30° -> √3/2, tan 30° -> √3/3, tan 60° -> √3, √90 -> 3√10).
    {
        const double sq = magnitude * magnitude;
        if (std::isfinite(sq) && sq >= 1e-6 && sq <= 1e7) {
            long long p = 0, q = 1;
            const double tolSq = 1e-9 * std::max(1.0, sq);
            if (bestRational(sq, 144, tolSq, p, q) && p > 0 && p <= 10000 && q > 0) {
                long long k = 1;
                long long r = p * q;
                for (long long d = 2; d * d <= r; ++d) {
                    while (r % (d * d) == 0) {
                        r /= (d * d);
                        k *= d;
                    }
                }
                if (r > 1 && r <= 200) {
                    const long long g = std::gcd(k, q);
                    const long long num = k / g;
                    const long long den = q / g;
                    const double approx = (double(num) * std::sqrt(double(r))) / double(den);
                    if (std::fabs(magnitude - approx) <= 1e-9 * std::max(1.0, magnitude)) {
                        const QString radPart = (num == 1)
                            ? QStringLiteral("\u221A%1").arg(r)
                            : QStringLiteral("%1\u221A%2").arg(num).arg(r);
                        if (den == 1)
                            return sign + radPart;
                        return QStringLiteral("%1%2/%3").arg(sign, radPart).arg(den);
                    }
                }
            }
        }
    }

    // 3) Razones exactas de los ángulos notables de 15° y 75°.
    {
        const double s2 = std::sqrt(2.0);
        const double s3 = std::sqrt(3.0);
        const double s6 = std::sqrt(6.0);
        struct NotableForm { double val; const char* pos; const char* neg; };
        const NotableForm forms[] = {
            {(s6 - s2) / 4.0, "(\u221A6-\u221A2)/4", "-(\u221A6-\u221A2)/4"},
            {(s6 + s2) / 4.0, "(\u221A6+\u221A2)/4", "-(\u221A6+\u221A2)/4"},
            {2.0 - s3,        "2-\u221A3",           "\u221A3-2"},
            {2.0 + s3,        "2+\u221A3",           "-(2+\u221A3)"},
            {s6 - s2,         "\u221A6-\u221A2",     "\u221A2-\u221A6"},
            {s6 + s2,         "\u221A6+\u221A2",     "-(\u221A6+\u221A2)"},
        };
        for (const auto& f : forms) {
            if (std::fabs(magnitude - f.val) <= 1e-9 * std::max(1.0, f.val))
                return QString::fromUtf8(value < 0.0 ? f.neg : f.pos);
        }
    }

    // 4) Múltiplos y fracciones exactas de π (p. ej. π/2, 3π/4, 2π).
    {
        const double ratio = magnitude / kPi;
        long long num = 0, den = 1;
        const double tol = 1e-9 * std::max(1.0, ratio);
        if (bestRational(ratio, 60, tol, num, den) && num > 0 && num <= 1000) {
            const QString piPart = (num == 1)
                ? QStringLiteral("\u03C0")
                : QStringLiteral("%1\u03C0").arg(num);
            if (den == 1)
                return sign + piPart;
            return QStringLiteral("%1%2/%3").arg(sign, piPart).arg(den);
        }
    }

    return formatMathResult(value);
}

} // namespace finily
