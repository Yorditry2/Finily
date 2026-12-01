# Plan Maestro: Escritura Natural, Vectorizador Geométrico y Motores Offline (Texto + LaTeX → Word)

> **Propósito de este documento:** Hoja de ruta técnica y quirúrgica para mejorar los motores de **Finily** siendo 100% offline, rápidos y fáciles de usar para un profesor real.  
> Está estructurado en **fases independientes con especificaciones exactas** para que puedan ejecutarse paso a paso (incluso delegando tareas mecánicas/medianas a modelos gratuitos como **HY4 Flash** en OpenCode Go sin gastar tokens caros, reservando modelos grandes solo para revisión o algoritmos delicados).

---

## 0. Reglas Inquebrantables (Para cualquier Agente / Modelo)

Antes de tocar cualquier línea de código, respetar **siempre**:
1. **Compilación, tests e instalación obligatoria al cerrar cada subtarea:**
   ```bash
   cmake -B build -G Ninja -DFINILY_BUILD_TESTS=ON && cmake --build build && QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure && install -m 755 build/finily "$HOME/.local/bin/finily"
   ```
2. **Wayland + Wacom (`AGENTS.md` §3):** `CanvasWidget` y `FloatingToolbar` siguen siendo hermanos; cero `Qt::Popup`, `QMenu` o `QComboBox`; toda tarjeta flotante hereda de `EditorGlassCard` y se registra en `updateOverlayMask()`.
3. **Ajustes unificados:** usar siempre `readAppSetting` / `writeAppSetting` / `appSettings()` de `src/core/Utils.h`.
4. **Coherencia con `DESIGN.md` y `EDITOR_SPEC.md`:** cero números técnicos innecesarios (`ms`, `sigma`, `0..9`), cero emojis, cero controles duplicados.

---

## Resumen de Dificultad y Reparto Recomendado (HY4 Flash vs Modelo Grande)

| Fase | Qué resuelve | Dificultad | ¿Quién lo hace mejor? |
| :--- | :--- | :---: | :--- |
| **Fase 1A** | Limpieza de `VisionExtractor` (quitar IA en nube y su UI de API Key) | Baja | **HY4 Flash** (ideal, tarea mecánica y segura) |
| **Fase 1B** | Simplificar Ajustes de Escritura (de 7 controles confusos a 3 claros) | Baja–Media | **HY4 Flash** (siguiendo el mapa exacto abajo) |
| **Fase 2** | Motor de Tinta: diferenciar Pluma vs Bolígrafo en PC, "colita" real al soltar, textura Grafito/Tiza | Media | **Híbrido** (HY4 Flash con las fórmulas exactas de abajo, o revisión rápida con modelo grande) |
| **Fase 3** | Reconstrucción de `ImageVectorizer`: grafo planar sin "telarañas", cero falsos círculos y soporte de líneas punteadas | Media–Alta | **Modelo Grande** para el algoritmo geométrico (o HY4 Flash dividido en 3 micro-pasos con tests) |
| **Fase 4** | Embellecimiento de escritura fiable (enderezar/limpiar sin deformar + reentreno opcional de mini-CNN) | Media | **HY4 Flash** (limpieza de trazos + script Python Colab) |
| **Fase 5** | Motor 100% Offline de Ecuaciones (`ONNX Runtime` + `PP-FormulaNet` / `PP-OCR`) + **Pegar directo en Word (`MathML`)** | Alta | **Arquitectura base con Modelo Grande**, cableado UI y portapapeles con **HY4 Flash** |

---

## FASE 1: Limpieza de IA en Nube y Simplificación Radical de Ajustes de Escritura

### Diagnóstico del problema actual
1. **IA en nube innecesaria:** `VisionExtractor` (`src/engine/VisionExtractor.{h,cpp}`) depende de internet y API key de Gemini. Queremos que Finily sea **100% local y autónomo**.
2. **Caos de configuraciones de escritura:**
   - Hoy existen **dos estabilizadores compitiendo**: `VelocityGaussianStabilizer` (`m_stabilizer`, que mete retraso en la punta) e `InkSmoother` (`LiveStroke.cpp`, suavizado centrado sin retraso).
   - Existen **dos ajustes de presión desconectados**: `SettingsView.cpp` cambia `PressureProfile (Suave/Normal/Firme)` —que `liquidShapeRange` en `InkEngine.cpp` ni siquiera lee—, mientras `EditorModals.cpp` tiene un switch `Sensible a la presión` (`pressureSensitivity`), un selector `Bajo/Medio/Alto/Pers.` + slider `0..9`, `Predicción de punta`, `Remate afilado` y `Tiempo de pausa (ms)`. Un profesor no tiene por qué entender nada de eso.

### 1A. Eliminar `VisionExtractor` (100% Offline)
- **Archivos a eliminar:** `src/engine/VisionExtractor.h`, `src/engine/VisionExtractor.cpp`.
- **Archivos a editar:**
  - `CMakeLists.txt`: quitar `src/engine/VisionExtractor.cpp` de `finily_engine`.
  - `src/ui/MainWindow.{h,cpp}` y `src/ui/FloatingToolbar.{h,cpp}` / `src/ui/CanvasWidget.{h,cpp}`: quitar `m_visionExtractor` y cualquier acción de *"Extraer con IA"*, dejando únicamente la vectorización local instantánea sobre imágenes pegadas/seleccionadas.
  - `src/ui/editor/EditorModals.cpp` (~líneas 705–780): eliminar el bloque de configuración de `Gemini API Key` y selector de modelo.
  - `tests/test_vision_and_updates.cpp`: eliminar los tests de `parseVisionExtraction` / `buildVisionRequest` y conservar intactos todos los tests de `UpdateManager`.

### 1B. Reducir Ajustes de Escritura a 3 Controles Humanos con un Default Excelente
Tanto en `src/ui/home/SettingsView.cpp` (sección *Lápiz y tableta*) como en `src/ui/editor/EditorModals.cpp` (sección *Escritura*), dejar **únicamente estos 3 ajustes sincronizados** en `appSettings()`:

1. **`Ayuda de pulso`** — Segmentado de 3 opciones: `Natural` · **`Equilibrada` (Default)** · `Firme`
   - Clave: `ink/steadiness` (`0`, `1`, `2`, default `1`).
   - Qué hace por dentro: controla **solo `InkSmoother`** (`sigmaWorld = 0.6` en Natural, `1.6` en Equilibrada, `3.0` en Firme) y deja `VelocityGaussianStabilizer` en un filtro mínimo fijo anti-ruido eléctrico (`0.08`) para que **jamás haya lag** entre el lápiz físico y la tinta.
   - `predictTip` queda **siempre encendido** internamente (se elimina el switch técnico *"Predicción de punta"*).
2. **`Sensibilidad al presionar`** — Segmentado de 4 opciones: `Fija` · `Suave` · **`Normal` (Default)** · `Marcada`
   - Clave: `ink/pressureMode` (`0=Fija`, `1=Suave`, `2=Normal`, `3=Marcada`, default `2`).
   - Unifica y reemplaza `PressureProfile` y `pressureSensitivity` (`0.0`, `0.45`, `0.78`, `1.0`).
3. **`Colita al soltar rápido`** — Interruptor `Sí / No` (**`Sí` por defecto**)
   - Clave: `ink/flickTail` (`true` por defecto).
   - Afecta sobre todo a la punta **Pluma** (y sutilmente a Grafito) para ese acabado fino caligráfico al levantar el lápiz en movimiento.

*(Nota: si se mantiene el modo experimental `M` de auto-embellecer símbolos, dejar solo el switch sin el slider técnico de milisegundos, fijando la pausa óptima en `550 ms`).*

---

## FASE 2: Motor de Tinta — Diferenciación Real en PC (Pluma vs Bolígrafo) y "Colita" Fina

### Por qué hoy no se siente diferencia en PC (Wacom Intuos) y sí en Tablet
En `src/engine/InkEngine.cpp` (`liquidShapeRange`, líneas 157–241) y `src/engine/LiveStroke.cpp` (`taperPenFlick`, líneas 219–272) ocurren **3 problemas matemáticos exactos**:
1. **Rango dinámico aplastado:** Con `pressureSensitivity = 0.5`, `Pluma` calcula `lerp(0.95, 0.20 + 1.18 * p, 0.5)`. Incluso acariciando la tableta (`p = 0`), el factor da **`0.575`** (casi igual al `0.84` del Bolígrafo). En una Wacom Intuos de escritorio, un profe de mano ligera escribe entre `p = 0.12` y `p = 0.45`, así que la Pluma nunca hace trazos finos.
2. **`InkEngine` destruye la colita de `taperPenFlick`:** `taperPenFlick` baja `pts[i].pressure` al final del trazo hasta `0.03 * median`, ¡pero luego `InkEngine.cpp:203` pasa esa presión por `pressureMix(0.95, ...)` y además en la línea 240 aplica `r = std::max(r, minRadius)` (`~0.8 px`)! Resultado: la colita nunca termina en punta de aguja.
3. **Al levantar rápido en Wacom de escritorio faltan puntos en el aire:** Cuando el profesor hace un "latigazo" final (colita), el sensor deja de emitir eventos apenas despega unos milímetros. Si solo reescalamos puntos viejos, la colita queda mocha.

### Solución exacta a implementar en `LiveStroke.cpp` e `InkEngine.cpp`

1. **Curva de presión calibrada para tableta de escritorio (gamma suave):**
   - Mapear la presión cruda `p` con zona muerta baja y curva expresiva:
     $$p_{\text{cal}} = \text{clamp}\left(\frac{p - 0.02}{0.85},\ 0.0,\ 1.0\right)^{0.75}$$
2. **Identidad clara de las 4 puntas (`EDITOR_SPEC.md` §2.1):**
   - **`0 = Bolígrafo`:** Monolínea sólida, limpia y uniforme (`factor = 0.90 + 0.06 * p_cal`). Cero adelgazamiento por velocidad, sin colita larga (solo remate redondo limpio de `2 px`). Ideal para escribir ecuaciones pequeñas y tablas sin que cambie el grosor.
   - **`1 = Pluma (Estilográfica / Fina de profesor)`:**
     - Con presión `Normal` (`s = 0.78`), el factor va desde **`0.18` (trazo cabello muy fino al apoyar suave o subir)** hasta **`1.35` (apoyo firme)**, más adelgazamiento por velocidad (`1.0 - 0.28 * fast`) y contraste direccional suave de plumilla.
     - **Colita real (`taperPenFlick` mejorado):**
       - Cuando `ink/flickTail == true` y la velocidad de salida en los últimos `28 ms` supera `0.42 px/ms` de pantalla:
         1. Proyectar **2 a 4 puntos sintéticos cortos** siguiendo el vector tangente de salida (longitud total `std::clamp(speed * 5.5, 2.5, 11.0) / zoom` en mundo) con presión cayendo suavemente a `0.0`.
         2. Marcar o detectar en `liquidShapeRange` el tramo final de salida para que el radio caiga hasta **`0.12 px` de pantalla** (permitiendo bajar de `minRadius` exclusivamente en la rampa de la colita para que quede afilada y elegante sin verse gris el cuerpo de la letra).
         3. Asegurar en `trimPenHooks` que **solo recorte ganchos con quiebre brusco (`> 55°`)**, jamás colitas rectas o curvas suaves en la misma dirección del trazo.
   - **`2 = Grafito`:** Modular tanto radio (`0.55..1.15` + ensanchamiento por `tilt`) como **textura de grano** usando un patrón procedural `64×64` en escala de alfa cacheado estáticamente (`QBrush` anclado a coordenadas del mundo para que no "nade" al hacer zoom/pan).
   - **`3 = Tiza`:** Borde irregular + textura porosa seca (`64×64` de alta frecuencia) que deje respirar el color de la pizarra oscura/verde debajo.

---

## FASE 3: Nuevo `ImageVectorizer` — Grafo Planar Limpio (Cero "Telarañas", Cero Falsos Círculos, Sí a Punteados)

### Diagnóstico de los 3 fallos actuales en `src/engine/ImageVectorizer.cpp`
1. **No ve segmentos punteados (`- - - -`):** `filterGeometryComponents` (línea 150) borra cualquier componente conexo pequeño creyendo que son letras. Los guiones de una altura o proyección punteada miden pocos píxeles y son eliminados antes de esqueletizar.
2. **Triángulos que se vuelven círculos:** `fitCircleKasa` (línea 1448) evalúa el error RMS radial sin comprobar si el polígono simplificado tiene **esquinas agudas**. Un triángulo equilátero pequeño inscrito en una circunferencia tiene bajo error RMS respecto a ese círculo y se cuela como `ShapeKind::Circle`.
3. **La "telaraña" y segmentos duplicados:** El esqueleto de Zhang-Suen en cruces (`X` o `T`) deforma los nodos y parte una recta continua en varios trozos; luego `cleanAndSnapSegments` imanta puntas pero deja segmentos casi paralelos uno encima de otro y no usa `ShapeAttachment` para conectar líneas interiores a los lados de la figura principal.

### Solución algorítmica exacta (100% C++, `< 40 ms`)

1. **Paso 1 — Detector de líneas discontinuas/punteadas (`extractDashedSegmentsFromBlobs`):**
   - Dentro de `filterGeometryComponents`, guardar aparte los componentes pequeños candidatos a guion/punto (área entre `4` y `180 px`, elongación `1.0..9.0` que NO formen renglones densos de texto horizontal con altura de letra uniforme).
   - Buscar grupos colineales de **al menos 4 componentes** cuyos centroides estén alineados (desviación perpendicular `< 2.8 px`), con pasos regulares (`gap` entre `0.4×` y `3.5×` la longitud media del guion) y orientaciones consistentes.
   - Si se detecta una cadena válida:
     - Borrar esos píxeles de la máscara.
     - Emitir un único segmento limpio de extremo a extremo con `LinePattern::Dashed` (si elongación media `>= 2.0`) o `LinePattern::Dotted` (si elongación `< 2.0`).

2. **Paso 2 — Guardia anti-falso-círculo (`hasPolygonCorners`):**
   - Antes de aceptar `fitCircleKasa` como `Circle` o `Arc`:
     - Simplificar la cadena con Douglas–Peucker (`eps = 0.035 * chordOrDiameter`).
     - Si es cerrada y se simplifica en **3, 4, 5 o 6 lados** cuyo ajuste poligonal (distancia punto-a-segmento media) es **mejor o comparable (`<= 1.15 * circleFit.rmsError`)** al ajuste circular, o si presenta `>= 2` vértices con giro concentrado `> 42°` entre tramos rectos largos → **prohibido clasificar como círculo/arco**; pasa directo al grafo de segmentos.

3. **Paso 3 — Construcción de Grafo Planar sin "Telarañas" (`buildCleanPlanarGraph`):**
   - Reemplazar el post-proceso suelto por 4 sub-etapas deterministas:
     1. **Fusión colineal agresiva (`mergeCollinearAndOverlapping`):** iterar hasta convergencia: si dos segmentos del mismo `LinePattern` tienen ángulo entre sí `< 7.5°`, distancia perpendicular entre rectas `< 4.5 px`, y sus proyecciones longitudinales se solapan o están separadas por `< 10 px` (sobre todo si hay tinta en `inkMask` en el hueco), **fundirlos en un solo segmento** entre los dos puntos más lejanos. Esto elimina de raíz los segmentos montados uno sobre otro.
     2. **Soldadura de vértices (`weldGraphVertices`):** agrupar todos los extremos a radio `snapR` (`~7–10 px` en imagen de trabajo) usando intersección exacta de las rectas incidentes cuando dos segmentos convergen en esquina (para recuperar el pico exacto que el adelgazamiento redondeó).
     3. **Uniones en `T` limpias (sin romper lados):** si el extremo de un segmento interior (ej. una altura, mediana o ceviana) cae a `< snapR` del interior de un lado largo `AB`, proyectarlo exactamente sobre `AB` **sin partir `AB` en dos segmentos sueltos**, registrando esa relación para crear un `ShapeAttachment` al exportar a `ShapeItem`.
     4. **Extracción jerárquica de `ShapeItem`:**
        - Encontrar el ciclo cerrado simple dominante de 3 lados (`ShapeKind::Triangle`) o 4 lados (`ShapeKind::Rectangle` / `Quad`) → crear **1 sola figura cerrada editable**.
        - Exportar las líneas internas restantes como `ShapeKind::Line` únicos (sólidos o punteados) con `ShapeAttachment` apuntando a los vértices/aristas de la figura cerrada (`updateShapeLinks`), de modo que **mover un vértice mueva toda la construcción como si la hubieras dibujado en Finily**.

---

## FASE 4: Embellecimiento de Escritura (`HandwritingEngine` + `LassoEngine`)

### Qué cambiar para que deje de sentirse "raro"
1. **Al pulsar «Embellecer y ordenar» en la cápsula del Lazo (`LassoEngine`):**
   - En vez de sustituir letras por plantillas robóticas que cambian tu letra, hacer un **embellecimiento caligráfico respetuoso** sobre los propios trazos seleccionados:
     1. Detectar líneas base de escritura (regresión lineal robusta Theil-Sen / mediana por renglón) y **enderezar la inclinación del renglón** a horizontal (`0°`).
     2. Normalizar suavemente la altura media y el espaciado entre palabras si están amontonadas.
     3. Aplicar una pasada de suavizado de contorno + regularización de presión para quitar temblores sin cambiar qué letras escribiste.
2. **Si se usa `M` (Auto-embellecer símbolos sueltos):**
   - Subir umbral de rechazo para **nunca** tocar letras cursivas ni variables dudosas.
   - Si queremos ampliar la mini-CNN embebida (`MathCnnWeights.h`), crear en `tools/train_math_cnn.py` un entrenamiento con **HASYv2 + CROHME** (~60 clases: dígitos, operadores, letras matemáticas `x, y, z, a, b, n, f`, griegas `α, β, θ, π`, `∫, ∑, √, ∞`) que corre en **3 minutos en Google Colab gratis** y exporta directo el nuevo `MathCnnWeights.h` cuantizado (~180 KB).

---

## FASE 5: Motor 100% Offline de Fórmulas → LaTeX → Word y Texto Normal

### 1. Arquitectura elegida (Sin entrenar nada, 100% Offline, Binario ligero)
- **Motor de ejecución en C++:** **`ONNX Runtime` (`libonnxruntime`)** enlazado de forma opcional/modular en `finily_engine` (`-DFINILY_ENABLE_ONNX=ON`).
- **Modelos preentrenados abiertos (descargables bajo demanda a `~/.local/share/finily/models/`):**
  1. **Ecuaciones multi-curso → LaTeX:** **`PP-FormulaNet-S` (ONNX cuantizado)** o **`RapidLaTeXOCR` / `UniMERNet-Tiny` (ONNX)** (~85–140 MB).
     - Reconoce: raíces simples y con índice (`\sqrt[n]{...}`), exponentes y subíndices anidados, fracciones verticales, derivadas (`f'(x)`, `y''`, `\frac{dy}{dx}`, `\frac{\partial f}{\partial x}`), integrales definidas/indefinidas, límites, sumatorias, funciones trigonométricas/logarítmicas, vectores y matrices.
  2. **Letra escrita → Texto normal:** **`PP-OCRv4` / `PP-OCRv5` (ONNX)** (~15 MB total: detector + reconocedor con diccionario español/latino).
- **Por qué bajo demanda:** Así `finily` sigue instalándose al instante y solo quien use conversión de ecuaciones/texto descarga una única vez el paquete de modelos (~100–150 MB) desde Ajustes con barra de progreso y verificación `SHA-256` (reutilizando `UpdateManager`).

### 2. Pipeline exacto desde los trazos del Lazo hasta Microsoft Word
Cuando el usuario selecciona una fórmula escrita a mano con el **Lazo** y elige **«Copiar ecuación (Word / LaTeX)»** o **«Convertir a ecuación / texto»**:

1. **Renderizado limpio aislante (`renderSelectionForOcr`):**
   - Pintar **únicamente los trazos seleccionados** sobre un `QImage` blanco puro (`#FFFFFF`) con tinta negra (`#000000`), grosor normalizado (`~3.2 px` a altura estándar de modelo) y margen blanco de `16 px` alrededor.
   - *Ventaja enorme frente a sacar foto:* ¡No hay cuadrícula de fondo, ni sombras, ni figuras cercanas que confundan a la red neuronal! La precisión sube drásticamente.
2. **Inferencia local ONNX (`MathOcrEngine` en hilo secundario `QtConcurrent` / `QThread`):**
   - Tarda ~150–450 ms en CPU moderna (sin congelar la UI a 200 Hz).
   - Devuelve el string LaTeX limpio, p. ej.:
     ```latex
     \int_{0}^{+\infty} e^{-x^2}\,dx = \frac{\sqrt{\pi}}{2}
     ```
3. **El truco clave para pegar directo en Microsoft Word (`Ctrl+V` nativo):**
   - Microsoft Word (y LibreOffice Writer) acepta ecuaciones nativas desde el portapapeles si le entregas **MathML** (`application/mathml+xml` y fragmento HTML con `<math xmlns="http://www.w3.org/1998/Math/MathML">...</math>`). Al hacer `Ctrl+V` en Word, **Word transforma automáticamente el MathML en una ecuación OMML nativa editable** (con sus cajas de fracción, raíz, integral y exponentes reales de Word).
   - Implementaremos un convertidor ligero C++ sin dependencias externas: `src/engine/LatexToMathMl.{h,cpp}` (~500–700 líneas C++ recursivas cubriendo toda la gramática matemática de cálculo, álgebra, física y matrices).
   - Al copiar al `QClipboard`, pondremos en el mismo `QMimeData`:
     - `text/html` + `application/mathml+xml` → **para que `Ctrl+V` en Word / Writer pegue la ecuación armada y editable**.
     - `text/plain` → el código **LaTeX puro** (para Overleaf, Notion, GeoGebra, Markdown o `Alt + =` en Word).
4. **En el propio lienzo de Finily (Opcional / Etapa 2 de Fase 5):**
   - Integrar **MicroTeX** (librería C++ ligera que pinta LaTeX con `QPainter`) para poder reemplazar los trazos por un objeto de ecuación nítido en la pizarra si el profesor también quiere dejarla bonita en su apunte además de copiarla a Word.

---

## Guía de Prompts Listos para Ejecutar con HY4 Flash (OpenCode Go)

Si quieres poner a trabajar a **HY4 Flash** gratis sin que se pierda ni rompa nada, pásale **una sola tarea a la vez** copiando estos prompts:

### Prompt 1 para HY4 Flash — Quitar `VisionExtractor` (Fase 1A)
> Lee `AGENTS.md` y la **Fase 1A** de `PLAN_MOTORES_Y_ESCRITURA.md`. Elimina por completo `VisionExtractor` (`src/engine/VisionExtractor.h` y `.cpp`), quítalo de `CMakeLists.txt`, limpia sus referencias en `MainWindow`, `FloatingToolbar`, `CanvasWidget` y la sección de Gemini API Key en `src/ui/editor/EditorModals.cpp`, dejando intacta la vectorización local offline (`ImageVectorizer`). En `tests/test_vision_and_updates.cpp` borra solo los tests de VisionExtractor y conserva todos los de `UpdateManager`. Al terminar ejecuta el comando completo de compilación, `ctest` e instalación de `AGENTS.md` §1 y verifica 0 fallos.

### Prompt 2 para HY4 Flash — Simplificar Ajustes de Escritura a 3 Controles (Fase 1B)
> Lee `AGENTS.md`, `EDITOR_SPEC.md` §2.1 y la **Fase 1B** de `PLAN_MOTORES_Y_ESCRITURA.md`. Unifica los ajustes de escritura en `CanvasWidget`, `SettingsView.cpp` y `EditorModals.cpp` dejando únicamente los 3 controles definidos en Fase 1B (`Ayuda de pulso`: Natural/Equilibrada/Firme sobre `InkSmoother`; `Sensibilidad al presionar`: Fija/Suave/Normal/Marcada; `Colita al soltar rápido`: Sí/No), con `predictTip` siempre activo y `VelocityGaussianStabilizer` fijo en `0.08` para cero lag. Sincroniza todo con `readAppSetting`/`writeAppSetting` y pasa todos los tests de `ctest` + instalación en `~/.local/bin/finily`.

### Prompt 3 para HY4 Flash — Mejorar Pluma, Bolígrafo y "Colita" al soltar (Fase 2)
> Lee `AGENTS.md` y la **Fase 2** de `PLAN_MOTORES_Y_ESCRITURA.md`. Edita `src/engine/LiveStroke.{h,cpp}` y `src/engine/InkEngine.{h,cpp}` para implementar: (1) la curva calibrada de presión $p_{\text{cal}}$, (2) diferenciación clara entre Bolígrafo (`tipStyle=0`, monolínea firme) y Pluma (`tipStyle=1`, rango `0.18..1.35`), y (3) `taperPenFlick` con micro-extensión inercial al levantar rápido y caída real del radio por debajo de `minRadius` en la punta final sin que `InkEngine` la aplaste ni `trimPenHooks` la recorte. Añade tests unitarios en `tests/test_ink_and_live.cpp` que comprueben que un trazo rápido de Pluma termina con radio mucho menor que uno lento y que Bolígrafo mantiene grosor estable. Compila, pasa `ctest` e instala en `~/.local/bin/finily`.

*(Para la **Fase 3** del grafo planar de `ImageVectorizer` y la **Fase 5** de `ONNX Runtime` + `LatexToMathMl`, te recomiendo hacerlas conmigo o que HY4 Flash haga el esqueleto y yo revise la matemática fina en pocos turnos para cuidar tus tokens).*
