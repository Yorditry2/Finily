# Panel de Elementos — Especificación (`Ctrl+K`)

Documento exclusivo del apartado **Elementos** del editor. Complementa `EDITOR_SPEC.md` §2.8 (que ordena rehacer el panel desde cero) y sigue los tokens de `DESIGN.md`.

**Estado (2026-11-27):** dirección de diseño **elegida: Opción A — Columna de cursos**. El usuario la pulirá más adelante; aún no implementar en C++.

**Prototipos de referencia** (estáticos, no funcionales):
- `mockups/editor/06-elementos-opciones.html` — las 3 opciones comparadas. **La elegida es la A.**
- `mockups/editor/05-panel-elementos.html` — versión anterior de la A (navegable: Recientes, General/tablas, curso, ver todo, búsqueda, paquetes).

---

## 1. Idea central

1. **Regla Figuras vs Elementos:** si se dibuja arrastrando → **Figuras (`S`)**; si se elige ya hecho → **Elementos**.
   - Figuras queda solo con básicas: línea, flecha, triángulo, cuadrilátero, círculo/sector, polígonos.
   - Notables, propiedades, sólidos 3D, plano cartesiano, recta numérica y transportador pasan a Elementos › Geometría.
2. **Dos clases de contenido:**
   - **Objetos:** cosas del mundo real, sin curso, ordenadas **por tema** (personas, árboles, dados, envases…).
   - **Herramientas de curso:** solo tienen sentido en una materia (poleas, notables, matraces…), ordenadas **por curso**.
3. **Cada elemento existe una sola vez** y lleva **etiquetas de curso**. Ej.: el dado vive en Objetos › Juegos y azar con etiquetas Aritmética/RM; los notables viven en Geometría con etiqueta Trigonometría. Sin duplicados.
4. **No hay «escenas de problemas» armadas:** el profe compone (persona + edificio por separado).
5. **Todo es un paquete:** lo que trae Finily también es un paquete («Finily Básico — Física»). La futura Comunidad instala paquetes con el mismo formato y aparecen en los mismos cursos/temas; el panel no cambia. Metadatos por elemento: curso(s), tema, tipo, etiquetas, autor, versión (datos en tablas, nunca incrustados en el código de pintado — `DESIGN.md`).

## 2. Layout (Opción A)

- **Barra grande a la derecha**, a todo el alto bajo la barra de herramientas (~500 px de ancho, margen 10 px, radio 18 px, `EditorGlassCard`).
- **Columna izquierda (~84 px):** iconos con nombre debajo.
  - Arriba: `Recientes` · `Objetos` · `Tablas`
  - Divisor · cursos con cuadro de color: Geometría, Trigonometría, Álgebra, Aritmética, RM, Física, Química, Biología… (desplazable)
  - Divisor · `Paquetes`
- **Columna derecha:** título del apartado + subtítulo, buscador del apartado, y secciones.
  - Cada sección: título + «Ver los N ›»; muestra **3 elementos grandes** en cuadrícula (mucho aire, nada apachurrado).
  - Al final de cada curso: recuadro **«Objetos que se usan en <curso>»** (filtrado por etiquetas).
- **Descartado del panel:** fila «Crear» (Tabla/Imagen/Nota), tarjetas de cursos en cuadrícula, chips de filtro amontonados, filas con scroll horizontal, selector `Limpio / Ficha / Solo dibujo`.
- **Formularios (aprobado para Matemática):** viven como sección propia al final de cada curso en formato de **fichas resumen compactas** por tema (4–6 por curso, pensadas para dejar fijas en una esquina de la pizarra).

## 3. Miniaturas

- Pintadas sobre **papel claro** (`#fbf8ee`), como quedarán en la hoja; el dibujo llena la tarjeta.
- Nombre corto bajo la tarjeta; nombre completo al pasar el cursor.
- **Estilo pizarra obligatorio** para todo (también comunidad): línea + color plano, grosor uniforme, recoloreable con la paleta, legible sobre hoja clara y oscura, vectorial (SVG) salvo fotos/afiches.

## 3b. Tarjeta de elemento con fórmula — formato aprobado (2026-11-29)

Referencia visual: `mockups/editor/12-formulas-tipografia.html`, variante **B** (sin filete). Descartadas: sombra/caja pesada, trazo grueso tipo marcador, fórmula sin tipografía matemática, filete sobre la fórmula, fórmula grande.

- **Estructura (de arriba abajo):** título pequeño en mayúsculas, gris, serif · dibujo con vértices rotulados (A, B, C, M, N…) · fórmula. Marco: un filete fino (0.8 px), sin sombra, esquinas casi rectas. Sin línea separadora.
- **Dibujo:** trazo fino uniforme (~1.9 px), arcos de ángulo con relleno muy suave (14 %), letras en cursiva serif. Marcas de lados iguales en rojo.
- **Colores:** tinta `#262a33` para el trazo; **azul `#1f5fa6` = dato conocido; rojo ladrillo `#c2452d` = incógnita**. La fórmula usa los mismos colores que el dibujo.
- **Fórmula:** LaTeX (`$...$`) con tipografía matemática (Computer Modern / KaTeX), fracciones apiladas, sin filete encima. Contenido: la **relación general** del teorema, no un ejemplo numérico. Tamaño ≈ 22 px sobre una tarjeta de 300 px de ancho.
- **Datos:** el contenido se guarda como texto LaTeX editable + figura vectorial (no imagen).

## 4. Inserción

- Tocar = inserta al centro de la vista · arrastrar = soltar donde se quiera · con lápiz: tocar elemento y luego tocar la hoja.
- Tras insertar: escalar, recolorear y, si aplica, editar datos (ángulos/lados de un notable, celdas de tabla, regiones de un mapa).
- Tablas: al insertar se abre su propio editor (filas, columnas, texto).

## 5. Catálogo inicial propuesto

### Objetos (por tema)
| Tema | Ejemplos |
|---|---|
| Personas | de pie, caminando, sentada, observador, niño, grupo |
| Naturaleza | árbol, pino, montaña, río, sol, nube, animales |
| Ciudad | edificio, casa, torre, poste, faro, puente, escalera |
| Transporte | auto, bus, bicicleta, tren, barco, avión |
| Juegos y azar | dados, monedas, cartas, urna con bolitas, dominó, ruleta |
| Envases | botella, tanque, caño/grifo, vaso, caja, balde |
| Medición | reloj, calendario, balanza, regla, cronómetro |
| Perú | mapas, andenes incas, Machu Picchu, chakana… |

### Tablas (generales)
Tabla libre · tabla de valores x/y · tabla de verdad.

### Cursos de Matemática *(decidido — 5 cursos separados)*

En Matemática cada curso se organiza en 3 familias: **Construcciones / Esquemas** (lo que cuesta dibujar bien a pulso), **Plantillas mudas** (esqueletos vacíos para rellenar a lápiz en vivo) y **Formularios** (fichas resumen por tema). Los elementos compartidos viven en un solo curso y aparecen en otros por etiqueta.

#### 1. Geometría
- **Triángulos notables (10):** `30°–60°`, `45°–45°`, `37°–53°`, `16°–74°`, `37°/2`, `53°/2`, `15°–75°`, `14°–76°`, `8°–82°`, isósceles `30°–120°–30°`.
- **Sólidos 3D y Espacio (14):** cubo, paralelepípedo, prisma triangular, prisma hexagonal, pirámide cuadrangular, tetraedro regular, octaedro regular, cilindro recto, cono recto, tronco de cono, esfera, semiesfera, ángulo diedro (2 planos), recta perpendicular a un plano (3 perpendiculares).
- **Propiedades y teoremas (21):**
  - *Paralelas:* alternos (Z), serrucho (M).
  - *Triángulos:* ángulo exterior, boomerang, corbatita, pescadito, base media, mediana a hipotenusa, ángulo entre bisectrices.
  - *Congruencia / Proporcionalidad:* T. de la bisectriz, T. de la mediatriz, T. de Tales, bisectriz interior (`a/b = m/n`).
  - *Circunferencia:* ángulo inscrito/central, interior, exterior, cuadrilátero inscriptible, Poncelet, Pitot, tangentes exteriores.
  - *Métricas:* Pitágoras, métricas en triángulo rectángulo, cuerdas, tangente, secantes.
- **Plantillas:** plano cartesiano (4 cuadrantes y 1.er cuadrante).
- **Formularios (6):** Triángulos · Polígonos y Cuadriláteros · Circunferencia y Métricas · Áreas Planas · Sólidos 3D · Geometría Analítica.
- **Objetos por etiqueta:** edificio, poste, árbol, escalera, torre, persona, casa.
- *(En pausa / por evaluar como herramienta de dibujo: transportador, recta de segmentos, circunferencia inscrita/circunscrita a un triángulo).*

#### 2. Trigonometría
- **Construcciones:** circunferencia trigonométrica (CT limpia, CT seno/coseno, CT tangente), ángulo en posición normal, signos por cuadrante, sector y trapecio circular rotulados, ruedas tangentes y concéntricas (n.º de vueltas), esquema de ángulos verticales (elevación y depresión).
- **Gráficas y plantillas:** ejes graduados en radianes (`−π` a `2π`), curvas base `sen(x)`, `cos(x)`, `tan(x)` (con asíntotas).
- **Compartidos por etiqueta:** triángulos notables y plano cartesiano (de Geometría).
- **Formularios (6):** Sistemas angulares y Sector · Razones y Tabla de notables · Identidades fundamentales y auxiliares · Ángulo compuesto, doble, mitad y triple · Transformaciones · Triángulos oblicuángulos (Ley de senos y cosenos).
- **Objetos por etiqueta:** edificio, torre, faro, montaña, árbol, observador, avión, barco.

#### 3. Álgebra
- **Plantillas mudas:** esquema de **Horner**, esquema de **Ruffini**, **recta de puntos críticos** (intervalos `+ / −` con arquitos), **recta numérica** (intervalos abiertos/cerrados), **diagrama sagital** (dominio → rango), **matrices vacías** (`2×2` y `3×3`, determinante).
- **Gráficas base (para desplazamientos):** parábola ($x^2$), valor absoluto ($|x|$), raíz cuadrada ($\sqrt{x}$), exponencial ($a^x$), logarítmica ($\log_a x$), hipérbola ($1/x$).
- **Compartidos por etiqueta:** plano cartesiano (de Geometría), tabla de valores `x/y` (de Tablas).
- **Formularios (6):** Leyes de exponentes y Radicación · Productos notables y Factorización · Ecuaciones (cuadrática, discriminante, Cardano) · Desigualdades y Valor absoluto · Funciones y Logaritmos · Matrices, Determinantes y Sucesiones/Series.
- **Objetos por etiqueta:** balanza, cajas/envases.

#### 4. Aritmética
- **Plantillas mudas:** **diagrama de Venn** (2 y 3 conjuntos), **cuadro de Carroll** (doble entrada), **galera de división euclidiana** (`D | d`), **descomposición canónica / MCM–MCD**, **esquema de regla de tres / magnitudes** (DP/IP), **regla del aspa / mezclas**, **gráfico de barras y sector circular** base.
- **Compartidos por etiqueta:** tabla de verdad y tabla de frecuencias (de Tablas), recta numérica (de Álgebra).
- **Formularios (6):** Lógica proposicional y Conjuntos · Numeración y Cuatro operaciones · Divisibilidad, Primos y MCM/MCD · Razones, Proporciones y Magnitudes · Regla de tres, Tanto por ciento y Mezclas · Interés, Estadística y Probabilidades.
- **Objetos por etiqueta:** dados, monedas, cartas, urna con bolitas, balanza, tanques/caños, botellas, personas.

#### 5. Razonamiento Matemático (RM)
- **Plantillas mudas:** **cuadro de decisiones** (tabla lógica ✓/✗), **línea de edades** (`Pasado | Presente | Futuro`), **cuadrado mágico** (`3×3` y `4×4`), **pirámide numérica**, **árbol de rutas / combinatoria**, **orden de información** (lineal y mesa circular de 4/6/8 asientos).
- **Esquemas propios de RM:** arreglos de cerillos, cubos apilados (conteo/vistas), engranajes en cadena (giros), cortes y estacas (abierto/cerrado), reloj con ángulo `θ` entre manecillas.
- **Compartidos por etiqueta:** recta numérica (de Álgebra), diagramas de Venn (de Aritmética).
- **Formularios (5):** Inducción y Conteo de figuras · Sumatorias y Sucesiones notables · Cronometría (relojes y calendarios) · Móviles (encuentro y alcance) · Combinatoria y Probabilidades.
- **Objetos por etiqueta:** reloj, calendario, dados, monedas, cartas, dominó, urna, ruleta, autos/buses/trenes, escalera, balanza, personas, caños/tanques.

### Otros cursos *(borrador inicial)*
| Curso | Contenido propio |
|---|---|
| Física | poleas (fija, móvil, polipasto), resortes, cuerdas/tensiones, bloque, plano inclinado, cuerpo libre/vectores, péndulo, palanca, dinamómetro, circuitos, espejos y lentes, recipientes con líquido |
| Química | matraz, vaso de precipitado, probeta, tubo de ensayo, mechero, átomo, molécula, tabla periódica |
| Biología | célula, órganos, cadena alimenticia… |

## 6. Pendiente / por decidir

- Pulido visual de la Opción A (lo hará el usuario).
- Si se incorporan las tarjetas de tema a color (Opción B) dentro de «Objetos».
- Lista definitiva de cursos para el público objetivo (academia preuniversitaria).
- Crear elementos/paquetes propios: `EDITOR_SPEC.md` eliminó «Guardar elemento» y «Mis elementos»; para la Comunidad hará falta un flujo de «crear paquete» bien pensado (más adelante).
- Formato técnico del paquete (manifiesto + SVG + datos editables).
