# EDITOR_SPEC.md — Verdad Oficial Funcional del Editor (Finily)

Este documento fija las decisiones funcionales aprobadas por el usuario tras auditar una por una todas las herramientas del editor (`2026-11-27`). Es la **fuente de verdad funcional** para rediseñar e implementar el editor: no reintroducir ningún elemento descartado ni controles duplicados.

> **Nota:** Este documento define **qué existe, cómo funciona y qué se elimina**. El acabado visual final (layout, estilo de sliders/iconos) se diseña sobre estas reglas, nunca añadiendo controles fuera de aquí.

---

## 1. Reglas Globales Transversales

1. **Cero controles duplicados:**
   - Los colores viven en un solo lugar (la barra). **Ningún panel de herramienta repite la fila de colores.**
   - El grosor usa **slider con guía visual de tamaño** (fuera los 3 slots grandes en barra y fuera las 5 bolitas + doble clic oculto en los paneles).
2. **Fuera `Shift` en todo el lienzo:**
   - Se elimina cualquier modificador con `Shift` al dibujar trazos, figuras o borrar entre cruces.
3. **Tableta real (referencia: Wacom Intuos Small, sin pantalla):**
   - Solo existen: **punta del lápiz**, **botones laterales del lápiz** (lápiz / borrador / rueda) y **botones físicos de la tableta**.
   - Se eliminan opciones de **goma trasera** y **rechazo de palma / táctil**.
4. **Atajos limpios (un atajo por herramienta):**
   - `P` = Pinceles *(doble toque `P` / botón del lápiz = rueda rápida de **herramientas**, no de colores)*.
   - `1`–`5` = colores rápidos.
   - `H` = Resaltador · `E` = Borrador · `F` = Relleno · `L` = Lazo · `S` = Figuras · `T` = Texto · `K` = Láser · `V` = Seleccionar · `Espacio` / clic derecho = Mano · `M` = Auto-embellecer.
   - **Atajos eliminados:** `B` (Ballpoint), `G` (duplicado de Relleno), `A` (duplicado de Lazo), `U` (duplicado de Seleccionar), `Shift+L` (Polilínea), `R` (Radical).
5. **Cursor acorde a cada herramienta (uno solo, nativo, sin doble cursor):**
   - Eliminar el selector de 3 estilos de cursor (`0, 1, 2`).
   - Usar cursor nativo propio (sin flecha del mouse encimada): **lápiz bonito** en Pinceles, **resaltador** en Resaltador, **círculo de tamaño real** en Borrador, **bote/punta de relleno** en Relleno.
6. **Edición directa de cualquier selección:**
   - Al seleccionar trazos, figuras o texto (con Seleccionar, Lazo o tras Hold-to-Shape), **siempre debe poderse cambiar Color y Grosor** (y estilo si es Texto).
7. **Limpieza global de cápsulas contextuales:**
   - **Eliminar `Guardar elemento`** de todas las cápsulas (Lazo, Figuras, Texto).
   - **Eliminar `Pasar a fórmula / texto`** de la cápsula de trazos.
   - **Eliminar `Abrir espacio debajo`** del menú `⋯ Más`.
   - **Arreglar `Grosor exacto…`** (hoy bugueado) o integrarlo limpiamente en los controles directos de grosor.

---

## 2. Especificación por Herramienta

### 2.1 Pinceles (`P`)
- **Concepto:** Se llama **Pinceles** (no "Pluma"). Un solo botón que retoma el último pincel usado con su configuración. Se elimina `ToolType::Ballpoint` como herramienta separada.
- **Las 4 puntas:** `Pluma`, `Bolígrafo`, `Grafito`, `Tiza`.
  - **Identidad real en el trazo:** cada punta debe diferenciarse claramente al escribir (Pluma caligráfica; Bolígrafo fino, sólido y parejo; Grafito con textura real de lápiz; Tiza porosa/seca de pizarra).
  - **En el panel:** mostrar literalmente la herramienta física (estilográfica, bolígrafo, lápiz, tiza), **nunca 4 ondas iguales**.
  - **Memoria automática por punta:** cada una de las 4 puntas recuerda su propio grosor (sin slots de favoritos).
- **Trazado y ajustes:**
  - Eliminar `Perfil de presión (Ligera / Normal / Firme)` (además estaba desconectado en `InkEngine`).
  - Revisar recorte de colitas (`trimPenHooks`) para que funcione de forma confiable en los 4 pinceles.
  - Mantener `M` (*auto-embellecer*, a mejorar más adelante).
- **Gestos automáticos al soltar:**
  - ❌ Eliminar: *punto divisor*, *flecha de un solo trazo*, *punta de flecha `>` al final*, *marcas de congruencia (rayitas)* y el menú de marcas al mantener sobre un lado.
  - ✅ Mantener: *arquito de ángulo* en esquina, arreglando su tamaño para que sea visible y configurable.
- **Hold-to-Shape (mantener presionado para figura perfecta):**
  - Arreglar que el primer toque fuera de la figura recién creada **no se pierda** solo para deseleccionar.
  - **Cápsula inferior al soltar:**
    - ❌ Quitar botón `Relleno` (ya existe la herramienta Relleno).
    - ✅ Agregar controles de **Color** y **Grosor**.
    - **Figuras abiertas:** patrón (`Sólida / Guiones / Puntos`) + terminaciones (`Flecha / Doble flecha / Cota`).
    - **Figuras cerradas:** patrón (`Sólida / Guiones / Puntos`) + variantes por familia + `Ángulos` (con tamaño configurable):
      - *Triángulos:* renombrar `"Libre"` + `Isósceles`, `Rectángulo`, `Equilátero`.
      - *Cuadriláteros:* `Rectángulo`, `Cuadrado`, `Rombo`, `Paralelogramo` + agregar **`Trapecio`** y **`Trapezoide`**.
      - *Círculo:* quitar `"Arco"` suelto → `Círc. | Elipse` + **slider continuo de "Pizza" (`15°–360°`)** y **puntito del centro siempre marcado** en cada circunferencia/sector.

### 2.2 Resaltador (`H`)
- **Puntas:** eliminar las 3 variantes (*Biselado, Redondo, Recto*). Queda una sola punta limpia; mantener presionado endereza a línea recta.
- **Controles:** slider de grosor con guía + slider de opacidad. Sin fila de colores duplicada.
- **Ajustes eliminados:** eliminar la sección/switches avanzados de Resaltador (`Pintar detrás de la escritura`, `Enderezar al soltar`, `Punta redonda`) y corregir el bug donde `m_hlRoundTip` pisaba la punta.
- **Cursor:** cursor propio con forma de **resaltador** (no lápiz).

### 2.3 Borrador (`E`)
- **Modos:** `Trazo completo` / `Solo lo que toco`.
- **Controles:** slider de tamaño con guía visual + filtros (`Tinta`, `Resaltador`, `Figuras`) + botón `Borrar anotaciones de la página`.
- **Correcciones obligatorias:**
  - El filtro `Tinta` **no debe borrar cuadros de Texto** sin avisar.
  - Revisar que `Figuras` pueda borrarse sin la confusión actual de venir apagado por defecto.
  - Eliminar la ayuda/función de `Shift` para recortar entre cruces.
  - **Imágenes:** no se borran con borrador (se eliminan seleccionándolas / clic derecho).

### 2.4 Relleno (`F`)
- **Sub-modos:** eliminar `Tramo / Arco`. Queda únicamente rellenar **regiones cerradas** con sus tramas.
- **Controles:** tramas + **slider de opacidad/intensidad funcional** (arreglar el bug actual donde el slider está desconectado de `CanvasWidget`). Sin fila de colores duplicada.
- **Cursor:** cursor propio de herramienta de relleno.

### 2.5 Lazo (`L`)
- **Modo:** eliminar el modo `Rectángulo` (esa función ya pertenece a Seleccionar). Lazo es exclusivamente **selección libre**.
- **Filtros (`Escritura / Figuras / Texto e imágenes`):** replantearlos para que sean claros y no fallen al agarrar trazos.
- **Cápsula inferior:**
  - ✅ Mantener `Embellecer y ordenar` (para trazos).
  - ✅ Agregar **Color** y **Grosor** para lo seleccionado.
  - ❌ Eliminar `Pasar a fórmula / texto`, `Guardar elemento` y `Abrir espacio debajo`.

### 2.6 Figuras (`S`)
- **Panel:** reducir la sobrecarga actual (21 botones + sub-variantes escondidas en doble clic + enlace `Más figuras…`), ordenar categorías con criterio lógico (ej. polígonos 5–8 lados en básicas, no en matemáticas).
- **Consistencia total:** las variantes de Triángulo, Cuadrilátero y Círculo deben ser **idénticas** entre el panel de Figuras y la cápsula inferior.
- **Correcciones puntuales:**
  - Revisar **Ángulo** (evitar que salga fijo en 45° sin sentido y hacerlo fácilmente editable).
  - Revisar **Cota / distancia** para poder editar/ajustar su abertura y medidas cómodamente.
  - Eliminar `Shift` para proporciones y atajos `Shift+L` / `R`.

### 2.7 Texto (`T`)
- **Multilínea real:** sustituir `QLineEdit` por editor multilínea (`Enter` = salto de línea, no cierra el cuadro).
- **Memoria de tamaño:** recordar el último tamaño de fuente usado (no calcularlo a partir del grosor del lápiz).
- **Redimensionable:** permitir redimensionar el cuadro/texto directamente sobre el lienzo.
- **Color y edición completa:** poder cambiar el color tanto al escribir como al seleccionar un texto existente.
- **Cápsula al seleccionar texto existente:** mostrar controles propios de texto (color, tamaño, negrita, cursiva, fuente — en el futuro con selector de fuentes reales en lugar de `Inter / Manuscrita / Mono`), sin `Guardar elemento`.

### 2.8 Elementos / Stickers (`Ctrl+K`)
> Especificación detallada y dirección elegida: ver [`ELEMENTOS_SPEC.md`](ELEMENTOS_SPEC.md).
- **Limpieza total del panel actual:** descartar el cajón de sastre actual (quitar `PDF` de ahí, quitar fórmulas viejas apachurradas, quitar `Limpio / Ficha / Solo dibujo`, quitar `Mis elementos` y el modal duplicado `+ Explorar biblioteca`).
- **Visión para rehacer desde cero:** dejarlo como espacio limpio para elementos bien diseñados por categoría/curso:
  - Ilustraciones/imágenes didácticas por curso (biología, geometría, física, etc.).
  - **Tablas** como elemento con su propio editor limpio.
  - **Fórmulas** estructuradas por curso.
  - Stickers y notas.

### 2.9 Láser (`K`)
- Se mantiene como herramienta separada, **solo modo `Estela`** (se elimina `Punto` y su panel desplegable).
- **Comportamiento corregido:** la estela **dura mientras se mantenga presionado**, se desvanece al soltar y al iniciar una nueva estela limpia la anterior (sin revivir trazos previos).

### 2.10 Seleccionar (`V`) y Mano (`Espacio` / clic derecho)
- **Seleccionar (`V`):** absorbe oficialmente la selección rectangular arrastrando en vacío (se quita `Lazo → Rectángulo` y el atajo `U`). Al seleccionar trazos, figuras o texto, habilita edición directa de **Color** y **Grosor** (y estilo en texto).
- **Mano:** se mantiene tal cual (botón en barra + `Espacio` / clic derecho temporal desde cualquier herramienta).

---

## 3. Inventario Visual para Diseño (Qué se ve vs Qué NO se ve)

Lista exacta de **todas las superficies y piezas visuales** que el diseñador debe cubrir (y las que quedan eliminadas para que no diseñe cosas de más).

### 3.1 Qué SÍ se ve y HAY que diseñar

#### A. Barra superior (siempre visible)
1. **Botones de herramientas:** Seleccionar, Mano · Pinceles *(cambia icono según punta activa + indicador de color)*, Resaltador *(indicador de color)*, Borrador, Relleno · Lazo · Figuras, Texto, Elementos, Láser.
2. **Controles contextuales en la barra (único lugar de color y grosor):**
   - **Slider de grosor con guía visual** (visible cuando aplica: Pinceles, Resaltador, Borrador, Figuras).
   - **Fila única de colores** (con atajos `1`–`5` + anillo arcoíris para color personalizado).
3. **Popover de Color Personalizado** (al tocar el anillo arcoíris): cuadro SV, barra de tono, campo `#HEX` y tonos rápidos.

#### B. Paneles desplegables de cada herramienta (2º clic en la herramienta)
1. **Panel de Pinceles:** 4 objetos físicos ilustrados reales (*Pluma fuente*, *Bolígrafo*, *Lápiz grafito*, *Tiza*) mostrando su grosor recordado. *(Sin fila de colores duplicada ni bolitas de grosor).*
2. **Panel de Resaltador:** slider de grosor con guía + slider de opacidad. *(Sin 3 puntas ni colores duplicados).*
3. **Panel de Borrador:** selector `Trazo completo | Solo lo que toco` + slider de tamaño con guía + filtros (`Tinta`, `Resaltador`, `Figuras`) + botón destructivo `Borrar anotaciones de la página`.
4. **Panel de Relleno:** grilla de 6 tramas (`Suave`, `Diagonal`, `Puntos`, `Sólido`, `Cruzado`, `Cuadrícula`) + slider de opacidad/intensidad. *(Sin `Tramo/Arco` ni colores duplicados).*
5. **Panel de Lazo:** filtros replanteados de qué selecciona. *(Sin selector `Libre | Rectángulo`).*
6. **Panel de Figuras:** catálogo limpio y reordenado (sin sobrecarga de 21 botones ni sub-variantes escondidas), con variantes consistentes con la cápsula inferior.
7. **Panel de Láser:** selector `Punto | Estela`.
8. **Panel de Elementos (rehacer desde cero):** espacio estructurado para ilustraciones por curso, Tablas (con su propio editor), Fórmulas por curso y stickers/notas.
9. **Texto, Seleccionar y Mano:** **no tienen panel desplegable** desde la barra.

#### C. Elementos que solo aparecen al interactuar (fáciles de olvidar al diseñar)
1. **Cursores nativos sobre el lienzo (1 por herramienta, sin doble cursor):**
   - Pinceles: **lápiz bonito** bien proporcionado con la punta en el punto exacto de tinta.
   - Resaltador: **punta de resaltador**.
   - Borrador: **círculo del diámetro real**.
   - Relleno: **bote/punta de relleno**.
   - Láser: **punto luminoso** (y estela brillante mientras se mantiene presionado).
2. **Rueda radial (`P+P` o botón del lápiz):** anillo flotante alrededor del cursor con **colores** (decisión 2026-11-27: se descarta la rueda de herramientas; ver `DESIGN.md` §7.8).
3. **Cápsula contextual inferior (aparece abajo centrada al seleccionar o tras Hold-to-Shape):** *(Diseño visual aprobado: «dos pisos» C3 → ver `DESIGN.md` §7.5. Los nombres de las variantes de allí mandan: p. ej. «Libre» en vez de «Normal/Escaleno».)*
   - **Selección de trazos (Lazo / Seleccionar):** `Color` · `Grosor` · `Embellecer y ordenar` · `Duplicar` · `Eliminar` · `⋯ Más`.
   - **Figura abierta:** `Color` · `Grosor` · `Sólida / Guiones / Puntos` · `Flecha / Doble flecha / Cota` · `Duplicar` · `Eliminar` · `⋯ Más`.
   - **Figura cerrada:** `Color` · `Grosor` · `Sólida / Guiones / Puntos` · **variantes de familia** (Triángulo: *Normal/Escaleno, Isósceles, Rectángulo, Equilátero*; Cuadrilátero: *Rectángulo, Cuadrado, Rombo, Paralelogramo, Trapecio, Trapezoide*; Círculo: *modo Pizza/Sector ajustable*; Polígono: *5, 6, 7, 8*) · `Ángulos` (con tamaño configurable) · `Duplicar` · `Eliminar` · `⋯ Más`.
   - **Texto (editando y seleccionado):** barra/cápsula con `Color`, `Fuente`, `Tamaño`, `Negrita`, `Cursiva`, y tiradores para **redimensionar** el cuadro multilínea.
   - **Imagen seleccionada:** `Recortar` · `Opacidad` · acciones de imagen · `Duplicar` · `Eliminar` · `⋯ Más`.
   - **Polilínea en curso:** `Terminar` · `Cerrar`.
   - **Ejes seleccionados:** campo `f(x) =`.
4. **Menú `⋯ Más` (desplegable desde la cápsula):** Cortar, Copiar, Pegar, Duplicar, Voltear H/V, Traer al frente, Enviar al fondo, Agrupar/Desagrupar, Bloquear/Desbloquear. *(Eliminados: `Abrir espacio debajo`, `Enviar a página nueva`, `Grosor exacto…`).*
5. **Feedback sobre el lienzo:**
   - **Pulso luminoso + toast superior** al convertir un trazo con Hold-to-Shape (ej. `Triángulo ✓`).
   - **Guías inteligentes e imantado** al mover vértices/figuras.
   - **Recuadro de selección** (4 esquinas para escalar + tirador superior para rotar + vértices editables en figuras).
   - **Toast superior con «Deshacer»** al borrar página o acciones recuperables.

### 3.2 Qué NO se ve (Eliminado — NO diseñar)
- ❌ 3 slots grandes de grosor en la barra superior.
- ❌ 5 bolitas de grosor + doble clic oculto en el número `mm` dentro de los paneles.
- ❌ Fila de colores duplicada dentro de Pinceles, Resaltador y Relleno.
- ❌ 4 ondas iguales como vista previa de puntas en Pinceles.
- ❌ Slots de "pinceles favoritos" (reemplazado por memoria automática por punta).
- ❌ 3 variantes de Resaltador (*Biselado, Redondo, Recto*) y sus ajustes avanzados.
- ❌ Selector de 3 estilos de cursor (`0, 1, 2`).
- ❌ Opciones de goma trasera y rechazo de palma / táctil en Ajustes de Tableta.
- ❌ `Perfil de presión (Ligera / Normal / Firme)` en Ajustes de Escritura.
- ❌ Mini-cápsula de marcas de arista/congruencia (`EditorEdgeMarkCapsule`) al mantener sobre un lado.
- ❌ Sub-modo `Tramo / Arco` en Relleno.
- ❌ Modo `Rectángulo` en Lazo.
- ❌ Botón `Relleno` en la cápsula de figura cerrada.
- ❌ Botones `Guardar elemento`, `Pasar a fórmula / texto` y `Abrir espacio debajo` en cápsulas y menú `⋯`.
- ❌ Enlace `Más figuras…` / modal duplicado de biblioteca de stickers (`+ Explorar biblioteca y paquetes`).
- ❌ Botón `PDF` y selector `Limpio / Ficha / Solo dibujo` dentro del panel de Elementos.
- ❌ Ayudas o indicaciones con tecla `Shift` en paneles o tooltips.

---

## 4. Backlog de Quejas, Bugs y Sugerencias Pendientes

> **Estado:** Lista de problemas reportados e ideas a tener en cuenta (aún **no** son especificación cerrada; se investigarán y definirán al abordar cada bloque).

### 4.1 Bugs reportados
- **Ángulos en figuras extraídas/pegadas:** al pegar o extraer una figura y querer reconfigurarla moviendo sus vértices, los ángulos se buguean.
- **Portada de cuadernos bugueada** (en biblioteca / vista previa).
- **Contrastes claro / oscuro:** en varios puntos se ven mal al cambiar entre tema claro y oscuro.
- **Ampliación / pantalla completa con borde amarillo:** aparece un bordecito amarillo en la ventana al ampliar / pantalla completa.
- **Importación de PDF:** al importar un PDF, las letras se ven borrosas y no se reconoce bien el contenido.
- **Gráficos SVG:** no reconoce líneas punteadas ni todos los elementos (por ejemplo, omite rectas).

### 4.2 Ventana y marco del sistema
- **Barra de título integrada (especialmente Windows):** eliminar la barra de título nativa del sistema encima del programa e integrar los botones de ventana (minimizar, maximizar/ampliar, cerrar `×`) dentro de la propia fila de pestañas de Finily.

### 4.3 Ideas y opciones avanzadas a diseñar más adelante
- **Punto divisor:** estudiar una forma limpia y controlada de colocarlo (sin el gesto automático molesto).
- **Centro y arco de circunferencia entre 2 puntos:** poder seleccionar dos puntos y configurar un arco de circunferencia que los una.
- **Resaltar vértices y puntos de intersección:** opción avanzada para marcar visualmente vértices o puntos donde se cruzan figuras.
- **Modo belleza (`M` / auto-embellecer):** mejorar la calidad del resultado (hoy queda feo).


