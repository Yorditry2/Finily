#include "engine/FormulaCatalog.h"

#include "engine/StickerLibrary.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>

namespace finily {

namespace {

QString foldSearch(const QString& text) {
    QString out;
    const QString split = text.toLower().normalized(QString::NormalizationForm_D);
    out.reserve(split.size());
    for (const QChar c : split)
        if (c.category() != QChar::Mark_NonSpacing)
            out.append(c);
    return out;
}

bool isWideLatex(const QString& latex) {
    // Igual que v6/app.js: la.replace(/\\[a-z]+/g,'x').replace(/[{}^_ ]/g,'').length > 13
    QString s = latex;
    static const QRegularExpression kCmd(QStringLiteral(R"(\\[a-zA-Z]+)"));
    static const QRegularExpression kMeta(QStringLiteral(R"([{}^_ ])"));
    s.replace(kCmd, QStringLiteral("x"));
    s.remove(kMeta);
    return s.size() > 13;
}

QString slugify(const QString& courseId, const QString& name) {
    QString out = courseId + QLatin1Char(':');
    const QString folded = foldSearch(name);
    for (const QChar c : folded) {
        if (c.isLetterOrNumber())
            out.append(c);
        else if (!out.endsWith(QLatin1Char('-')) && !out.endsWith(QLatin1Char(':')))
            out.append(QLatin1Char('-'));
    }
    return out;
}

QVector<FormulaEntry> builtinLatexFormulas() {
    QVector<FormulaEntry> out;
    auto add = [&](const char* course, const char* topic, const char* name, const char* latex,
                   QStringList kw = {}) {
        FormulaEntry e;
        e.courseId = QString::fromLatin1(course);
        e.topic = QString::fromUtf8(topic);
        e.name = QString::fromUtf8(name);
        e.latex = QString::fromUtf8(latex);
        e.id = slugify(e.courseId, e.name);
        e.keywords = std::move(kw);
        e.wide = isWideLatex(e.latex);
        out.append(std::move(e));
    };

    // ---- Álgebra (13) ----
    add("algebra", "Productos notables", "Binomio al cuadrado", R"((a \pm b)^2 = a^2 \pm 2ab + b^2)");
    add("algebra", "Productos notables", "Diferencia de cuadrados", R"(a^2 - b^2 = (a+b)(a-b))");
    add("algebra", "Productos notables", "Binomio al cubo", R"((a + b)^3 = a^3 + 3a^2b + 3ab^2 + b^3)");
    add("algebra", "Productos notables", "Suma de cubos", R"(a^3 + b^3 = (a+b)(a^2 - ab + b^2))");
    add("algebra", "Productos notables", "Trinomio al cuadrado", R"((a+b+c)^2 = a^2+b^2+c^2+2(ab+bc+ca))");

    add("algebra", "Ecuaciones", "Fórmula general", R"(x = \frac{-b \pm \sqrt{b^2 - 4ac}}{2a})",
        {QStringLiteral("cuadratica"), QStringLiteral("segundo grado")});
    add("algebra", "Ecuaciones", "Suma de raíces", R"(x_1 + x_2 = -\frac{b}{a})", {QStringLiteral("cardano"), QStringLiteral("vieta")});
    add("algebra", "Ecuaciones", "Producto de raíces", R"(x_1 \cdot x_2 = \frac{c}{a})", {QStringLiteral("cardano"), QStringLiteral("vieta")});

    add("algebra", "Exponentes y logaritmos", "Potencia de potencia", R"((a^m)^n = a^{mn})");
    add("algebra", "Exponentes y logaritmos", "Exponente negativo", R"(a^{-n} = \frac{1}{a^n})");
    add("algebra", "Exponentes y logaritmos", "Exponente fraccionario", R"(a^{\frac{m}{n}} = \sqrt[n]{a^m})");
    add("algebra", "Exponentes y logaritmos", "Logaritmo de un producto", R"(\log_b (xy) = \log_b x + \log_b y)");
    add("algebra", "Exponentes y logaritmos", "Cambio de base", R"(\log_b a = \frac{\log_c a}{\log_c b})");

    // ---- Aritmética (6) ----
    add("aritmetica", "Razones y porcentajes", "Proporción", R"(\frac{a}{b} = \frac{c}{d})");
    add("aritmetica", "Razones y porcentajes", "Interés simple", R"(I = \frac{C \cdot r \cdot t}{100})");
    add("aritmetica", "Razones y porcentajes", "Aumentos sucesivos", R"(A_u = \left(a + b + \frac{ab}{100}\right)\%)");

    add("aritmetica", "Promedios", "Media aritmética", R"(MA = \frac{a + b}{2})");
    add("aritmetica", "Promedios", "Media geométrica", R"(MG = \sqrt{ab})");
    add("aritmetica", "Promedios", "Media armónica", R"(MH = \frac{2ab}{a + b})");

    // ---- Geometría (13 LaTeX + fichas vectoriales existentes) ----
    add("geometria", "Áreas y volúmenes", "Fórmula de Herón", R"(S = \sqrt{p(p-a)(p-b)(p-c)})");
    add("geometria", "Áreas y volúmenes", "Área del círculo", R"(A = \pi r^2)");
    add("geometria", "Áreas y volúmenes", "Volumen del cono", R"(V = \frac{1}{3}\pi r^2 h)");
    add("geometria", "Áreas y volúmenes", "Volumen de la esfera", R"(V = \frac{4}{3}\pi r^3)");

    add("geometria", "Puntos notables", "Baricentro", R"(BG = 2\,GM)");
    add("geometria", "Puntos notables", "Incentro", R"(\angle BIC = 90^{\circ} + \frac{A}{2})");
    add("geometria", "Puntos notables", "Ortocentro", R"(\angle BHC = 180^{\circ} - A)");
    add("geometria", "Puntos notables", "Circuncentro", R"(\angle BOC = 2A)");
    add("geometria", "Puntos notables", "Excentro", R"(\angle BEC = 90^{\circ} - \frac{A}{2})");

    add("geometria", "Cuadriláteros", "Suma de ángulos", R"(\alpha + \beta + \gamma + \delta = 360^{\circ})");
    add("geometria", "Cuadriláteros", "Área del paralelogramo", R"(A = b \cdot h)");
    add("geometria", "Cuadriláteros", "Área del rombo", R"(A = \frac{D \cdot d}{2})");
    add("geometria", "Cuadriláteros", "Área del trapecio", R"(A = \frac{(B + b)\,h}{2})");

    // ---- Trigonometría (9) ----
    add("trigonometria", "Identidades", "Pitagórica", R"(\sin^2\theta + \cos^2\theta = 1)", {QStringLiteral("seno"), QStringLiteral("coseno")});
    add("trigonometria", "Identidades", "Tangente", R"(\tan\theta = \frac{\sin\theta}{\cos\theta})");
    add("trigonometria", "Identidades", "Con secante", R"(1 + \tan^2\theta = \sec^2\theta)");

    add("trigonometria", "Ángulos compuestos y dobles", "Seno de la suma", R"(\sin(\alpha + \beta) = \sin\alpha\cos\beta + \cos\alpha\sin\beta)");
    add("trigonometria", "Ángulos compuestos y dobles", "Coseno de la suma", R"(\cos(\alpha + \beta) = \cos\alpha\cos\beta - \sin\alpha\sin\beta)");
    add("trigonometria", "Ángulos compuestos y dobles", "Seno del doble", R"(\sin 2\theta = 2\sin\theta\cos\theta)");
    add("trigonometria", "Ángulos compuestos y dobles", "Coseno del doble", R"(\cos 2\theta = \cos^2\theta - \sin^2\theta)");

    add("trigonometria", "Triángulos", "Ley de senos", R"(\frac{a}{\sin A} = \frac{b}{\sin B} = \frac{c}{\sin C})");
    add("trigonometria", "Triángulos", "Ley de cosenos", R"(a^2 = b^2 + c^2 - 2bc\cos A)");

    // ---- Física (10 LaTeX + fichas vectoriales existentes) ----
    add("fisica", "Movimiento", "Velocidad final", R"(v_f = v_0 + at)", {QStringLiteral("mruv"), QStringLiteral("cinematica")});
    add("fisica", "Movimiento", "Distancia", R"(d = v_0 t + \frac{1}{2}at^2)", {QStringLiteral("mruv"), QStringLiteral("cinematica")});
    add("fisica", "Movimiento", "Sin tiempo", R"(v_f^2 = v_0^2 + 2ad)", {QStringLiteral("mruv"), QStringLiteral("torricelli")});

    add("fisica", "Fuerza y energía", "Segunda ley de Newton", R"(F = m \cdot a)", {QStringLiteral("dinamica")});
    add("fisica", "Fuerza y energía", "Trabajo", R"(W = F d \cos\theta)");
    add("fisica", "Fuerza y energía", "Energía cinética", R"(E_c = \frac{1}{2}mv^2)");
    add("fisica", "Fuerza y energía", "Energía potencial", R"(E_p = mgh)");
    add("fisica", "Fuerza y energía", "Potencia", R"(P = \frac{W}{t})");

    add("fisica", "Electricidad", "Ley de Ohm", R"(V = I \cdot R)");
    add("fisica", "Electricidad", "Ley de Coulomb", R"(F = k\frac{|q_1 q_2|}{d^2})");

    // ---- Química (7) ----
    add("quimica", "Cantidad de sustancia", "Moles", R"(n = \frac{m}{M})");
    add("quimica", "Cantidad de sustancia", "Molaridad", R"(M = \frac{n}{V})");
    add("quimica", "Cantidad de sustancia", "Densidad", R"(\rho = \frac{m}{V})");

    add("quimica", "Gases y soluciones", "Gases ideales", R"(PV = nRT)");
    add("quimica", "Gases y soluciones", "Ley combinada", R"(\frac{P_1V_1}{T_1} = \frac{P_2V_2}{T_2})");
    add("quimica", "Gases y soluciones", "Potencial de hidrógeno", R"(pH = -\log[H^+])", {QStringLiteral("acidez")});
    add("quimica", "Gases y soluciones", "Dilución", R"(C_1V_1 = C_2V_2)");

    // ---- Biología (3) ----
    add("biologia", "Procesos", "Fotosíntesis", R"(6CO_2 + 6H_2O \rightarrow C_6H_{12}O_6 + 6O_2)");
    add("biologia", "Procesos", "Respiración celular", R"(C_6H_{12}O_6 + 6O_2 \rightarrow 6CO_2 + 6H_2O)");
    add("biologia", "Procesos", "Hardy y Weinberg", R"(p^2 + 2pq + q^2 = 1)", {QStringLiteral("genetica"), QStringLiteral("equilibrio")});

    // ---- Los que esperan en la Tienda ----
    add("analitica", "Puntos y rectas", "Distancia entre puntos", R"(d = \sqrt{(x_2-x_1)^2 + (y_2-y_1)^2})");
    add("analitica", "Puntos y rectas", "Punto medio", R"(M = \left(\frac{x_1+x_2}{2}, \frac{y_1+y_2}{2}\right))");
    add("analitica", "Puntos y rectas", "Pendiente", R"(m = \frac{y_2-y_1}{x_2-x_1})");
    add("analitica", "Puntos y rectas", "Recta por un punto", R"(y - y_1 = m(x - x_1))");
    add("analitica", "Cónicas", "Circunferencia", R"((x-h)^2 + (y-k)^2 = r^2)");
    add("analitica", "Cónicas", "Parábola", R"((x-h)^2 = 4p(y-k))");

    add("estadistica", "Medidas", "Media", R"(\bar{x} = \frac{\sum x_i}{n})", {QStringLiteral("promedio")});
    add("estadistica", "Medidas", "Varianza", R"(\sigma^2 = \frac{\sum (x_i - \bar{x})^2}{n})");
    add("estadistica", "Conteo y probabilidad", "Combinación", R"(C^n_k = \frac{n!}{k!(n-k)!})");
    add("estadistica", "Conteo y probabilidad", "Variación", R"(V^n_k = \frac{n!}{(n-k)!})");
    add("estadistica", "Conteo y probabilidad", "Probabilidad", R"(P(A) = \frac{n(A)}{n(\Omega)})");

    add("razonamiento", "Sumas notables", "Primeros n números", R"(S = \frac{n(n+1)}{2})");
    add("razonamiento", "Sumas notables", "Primeros n impares", R"(S = n^2)");
    add("razonamiento", "Sumas notables", "Primeros n cuadrados", R"(S = \frac{n(n+1)(2n+1)}{6})");
    add("razonamiento", "Móviles", "Tiempo de encuentro", R"(t_e = \frac{d}{v_a + v_b})");
    add("razonamiento", "Móviles", "Tiempo de alcance", R"(t_a = \frac{d}{v_a - v_b})");

    add("calculo", "Derivadas", "Derivada de una potencia", R"(\frac{d}{dx}x^n = nx^{n-1})");
    add("calculo", "Derivadas", "Derivada de un producto", R"((uv)' = u'v + uv')");
    add("calculo", "Integrales", "Integral de una potencia", R"(\int x^n dx = \frac{x^{n+1}}{n+1} + C)");
    add("calculo", "Integrales", "Integral definida", R"(\int_a^b f(x)dx = F(b) - F(a))");

    add("economia", "Básicas", "PBI por gasto", R"(PBI = C + I + G + (X - M))");
    add("economia", "Básicas", "Interés compuesto", R"(M = C(1 + r)^n)");
    add("economia", "Básicas", "Utilidad", R"(U = I - C)");

    return out;
}

QString courseIdForTemplateCategory(const QString& category, QString& outTopic) {
    static const QStringList kGeo = {
        QStringLiteral("Triángulos"), QStringLiteral("Notables"), QStringLiteral("Congruencia"),
        QStringLiteral("Circunferencia"), QStringLiteral("Métricas"), QStringLiteral("Áreas")
    };
    if (kGeo.contains(category)) {
        outTopic = category;
        return QStringLiteral("geometria");
    }
    if (category == QStringLiteral("Física")) {
        outTopic = QStringLiteral("Dibujos");
        return QStringLiteral("fisica");
    }
    return {};
}

FormulaEntry entryForTemplate(const StickerTemplate& tpl, const QString& courseId, const QString& topic) {
    FormulaEntry e;
    e.id = QStringLiteral("tpl:") + tpl.id;
    e.courseId = courseId;
    e.topic = topic;
    e.name = tpl.title;
    e.templateId = tpl.id;
    e.keywords = tpl.keywords;
    if (!tpl.formula.isEmpty())
        e.keywords.append(tpl.formula);
    return e;
}

} // namespace

const QVector<FormulaCourse>& allFormulaCourses() {
    static const QVector<FormulaCourse> kCourses = {
        {QStringLiteral("algebra"), QStringLiteral("Álgebra"), QStringLiteral("x²"), QColor("#3347D6")},
        {QStringLiteral("aritmetica"), QStringLiteral("Aritmética"), QStringLiteral("%"), QColor("#EA8A00")},
        {QStringLiteral("geometria"), QStringLiteral("Geometría"), QStringLiteral("△"), QColor("#16A34A")},
        {QStringLiteral("trigonometria"), QStringLiteral("Trigonometría"), QStringLiteral("sen"), QColor("#DB2777")},
        {QStringLiteral("fisica"), QStringLiteral("Física"), QStringLiteral("F"), QColor("#0284C7")},
        {QStringLiteral("quimica"), QStringLiteral("Química"), QStringLiteral("H₂O"), QColor("#9333EA")},
        {QStringLiteral("biologia"), QStringLiteral("Biología"), QStringLiteral("ADN"), QColor("#15803D")},
        {QStringLiteral("analitica"), QStringLiteral("Geometría analítica"), QStringLiteral("xy"), QColor("#2563EB")},
        {QStringLiteral("estadistica"), QStringLiteral("Estadística"), QStringLiteral("x̄"), QColor("#0D9488")},
        {QStringLiteral("razonamiento"), QStringLiteral("Razonamiento matemático"), QStringLiteral("1+2"), QColor("#CA8A04")},
        {QStringLiteral("calculo"), QStringLiteral("Cálculo"), QStringLiteral("∫"), QColor("#DC2626")},
        {QStringLiteral("economia"), QStringLiteral("Economía"), QStringLiteral("S/"), QColor("#7C3AED")},
    };
    return kCourses;
}

QVector<FormulaEntry> allFormulaEntries() {
    static const QVector<FormulaEntry> kLatex = builtinLatexFormulas();
    QVector<FormulaEntry> all = kLatex;

    // Reutiliza todas las fichas vectoriales ya existentes en StickerLibrary sin redibujarlas.
    for (const StickerTemplate& tpl : allStickerTemplates()) {
        if (tpl.isCustom)
            continue;
        QString topic;
        const QString cid = courseIdForTemplateCategory(tpl.category, topic);
        if (!cid.isEmpty())
            all.append(entryForTemplate(tpl, cid, topic));
    }
    return all;
}

QVector<QPair<QString, QVector<FormulaEntry>>> drawingPacks() {
    QVector<QPair<QString, QVector<FormulaEntry>>> packs = {{QStringLiteral("Biología"), {}}, {QStringLiteral("Laboratorio"), {}}};
    for (const StickerTemplate& tpl : allStickerTemplates()) {
        const int pack = tpl.category == QStringLiteral("Biología") ? 0 : tpl.category == QStringLiteral("Química") ? 1 : -1;
        if (pack >= 0 && !tpl.isCustom)
            packs[pack].second.append(entryForTemplate(tpl, {}, packs.at(pack).first));
    }
    return packs;
}

QVector<QPair<QString, QVector<FormulaEntry>>> formulaTopicsForCourse(const QString& courseId) {
    QStringList order;
    QHash<QString, QVector<FormulaEntry>> grouped;
    for (const FormulaEntry& e : allFormulaEntries()) {
        if (e.courseId != courseId)
            continue;
        if (!grouped.contains(e.topic))
            order.append(e.topic);
        grouped[e.topic].append(e);
    }
    QVector<QPair<QString, QVector<FormulaEntry>>> result;
    result.reserve(order.size());
    for (const QString& t : std::as_const(order))
        result.append({t, grouped.value(t)});
    return result;
}

int formulaCountForCourse(const QString& courseId) {
    int count = 0;
    for (const FormulaEntry& e : allFormulaEntries())
        if (e.courseId == courseId)
            ++count;
    return count;
}

QVector<QPair<FormulaCourse, QVector<FormulaEntry>>> searchFormulaEntries(const QString& query) {
    const QString needle = foldSearch(query.trimmed());
    if (needle.isEmpty())
        return {};
    const auto& courses = allFormulaCourses();
    QHash<QString, QString> courseNames;
    for (const auto& c : courses)
        courseNames.insert(c.id, c.name);

    QHash<QString, QVector<FormulaEntry>> byCourse;
    for (const FormulaEntry& e : allFormulaEntries()) {
        const QString hay = foldSearch(e.name + QLatin1Char(' ') + e.topic + QLatin1Char(' ')
                                       + courseNames.value(e.courseId) + QLatin1Char(' ')
                                       + e.keywords.join(QLatin1Char(' ')));
        if (hay.contains(needle))
            byCourse[e.courseId].append(e);
    }

    QVector<QPair<FormulaCourse, QVector<FormulaEntry>>> result;
    for (const auto& c : courses) {
        auto it = byCourse.constFind(c.id);
        if (it != byCourse.constEnd() && !it->isEmpty())
            result.append({c, *it});
    }
    return result;
}

bool formulaMatches(const FormulaEntry& e, const QString& query) {
    return foldSearch(e.name + QLatin1Char(' ') + e.topic + QLatin1Char(' ') + e.keywords.join(QLatin1Char(' ')))
        .contains(foldSearch(query.trimmed()));
}

std::optional<FormulaEntry> findFormulaEntry(const QString& id) {
    if (id.isEmpty())
        return std::nullopt;
    for (const FormulaEntry& e : allFormulaEntries())
        if (e.id == id)
            return e;
    for (const auto& pack : drawingPacks())
        for (const FormulaEntry& e : pack.second)
            if (e.id == id)
                return e;
    return std::nullopt;
}

} // namespace finily
