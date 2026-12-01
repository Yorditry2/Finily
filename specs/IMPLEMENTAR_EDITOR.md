# Implementar el rediseño del editor (aprobado 2026-11-27)

Este archivo es la **orden de trabajo** para el agente que va a programar el rediseño. Contiene **solo lo que el usuario aprobó**. Todo lo demás (variantes descartadas, ideas no elegidas) **no se implementa**.

## Reglas para el agente
1. **Lee antes de tocar código:** `AGENTS.md` (arquitectura y comando de compilación), `EDITOR_SPEC.md` (qué hace cada herramienta) y `DESIGN.md` §7 (cómo se ve y cómo se mueve).
2. **Copia exactamente.** Las medidas, textos, colores y tiempos de `DESIGN.md` §7 son el diseño aprobado. No reinterpretes, no "mejores" y no agregues opciones.
3. **Cada mockup HTML trae varias variantes. Mira solo la indicada en la tabla** e ignora el resto de la página: esas variantes fueron descartadas.
4. **Si una medida o un comportamiento no está escrito, mira el mockup** (son interactivos; tienen el botón «Lento ×4» para ver las animaciones). Si aun así no queda claro, **pregunta al usuario; no inventes.**
5. **Arquitectura obligatoria** (AGENTS.md §3): todo panel, burbuja, popover o menú es hijo directo de `FloatingToolbar`, se pinta con `EditorGlassCard` y se registra en `updateOverlayMask()`. Nunca uses `Qt::Popup` ni `QComboBox`.
6. **Las animaciones** se hacen con `QVariantAnimation`. No uses `QGraphicsOpacityEffect`. Usa los tokens de §7: 120, 200 y 320 ms, out `cubic-bezier(.22,1,.36,1)`, in `(.4,0,1,1)` y spring `(.34,1.45,.64,1)`.
7. **Al terminar cada paso:** compila, pasa los tests e instala en `~/.local/bin/finily` (comando en `AGENTS.md` §1). Después marca el paso como hecho en la tabla de abajo.

## Qué implementar (en este orden)

Mockups en `mockups/editor/` (abrir con el navegador).

| # | Pieza | Especificación | Mockup → **variante aprobada** | Código actual | Hecho |
|---|---|---|---|---|---|
| 1 | Barra superior: iconos Phosphor duotone y proporciones | DESIGN §7.1, §7.2 | `01-barra-pulida.html` (solo tamaños; ignora sus iconos) · `02-iconos-phosphor.html` | `src/ui/editor/EditorChrome.cpp` | ☑ |
| 2 | Grosor y color solo en la barra (slider-cuña + fila de colores + arcoíris) | EDITOR_SPEC §1, §2.1 y §3.1 | barra de `04c-panel-pinceles-punta.html` | `EditorChrome.cpp`, `EditorToolPanels.cpp` | ☑ |
| 3 | Panel **Pinceles** | DESIGN §7.3 | `04c-panel-pinceles-punta.html` → **D1** | `EditorPenPanel` (`EditorToolPanels.h:91`) | ☑ |
| 4 | Panel **Resaltador** | DESIGN §7.3b | `05-panel-resaltador.html` → **R1** | `EditorHighlighterPanel` (`:125`) | ☑ |
| 5 | Panel **Borrador** | DESIGN §7.3c | `06-panel-borrador.html` → **B3** | `EditorEraserPanel` (`:160`) | ☑ |
| 6 | Panel **Relleno** | DESIGN §7.3d | `07-panel-relleno.html` → **F3** | `EditorFillPanel` (`:188`) | ☑ |
| 7 | Panel **Lazo** | DESIGN §7.3e | `08-panel-lazo-laser.html` → **L1** | `EditorLassoPanel` (`:222`) | ☑ |
| 8 | **Láser** sin panel | DESIGN §7.3f | — | `EditorLaserPanel` (`:289`): eliminar | ☑ |
| 9 | Panel **Figuras** (fila de 6 + burbuja) | DESIGN §7.3g | `10e-panel-figuras-submenus.html` → **M1** | `EditorShapesPanel` (`:242`) | ☑ |
| 10 | **Cápsula de selección** «dos pisos» | DESIGN §7.5 (completo) | `09-capsula-seleccion.html` → **C3** | `src/ui/editor/EditorContextCapsules.cpp` | ☑ |
| 11 | Menú **⋯ Más** | DESIGN §7.6 | `11-menu-mas.html` → **P1** | `addMoreButton()` en `EditorContextCapsules.cpp` | ☑ |
| 12 | Cápsula de **Texto** | DESIGN §7.7 | `12-capsula-texto.html` → **T1** | rama `isText` + `EditorInlineTextBar` | ☑ |

Nota sobre la tabla: los números de línea entre paréntesis (`:125`, `:160`…) son de `src/ui/editor/EditorToolPanels.h`.

## Qué NO hacer
- **Rueda radial (§7.8): no se cambia.** Sigue mostrando colores. No implementes la rueda de herramientas de `13-rueda-radial.html`.
- **No uses estos mockups:**
  - `03-menu-pluma.html`
  - `04-panel-pinceles.html`
  - `04b-panel-pinceles-lista.html`
  - `04d-panel-pinceles-estuche.html`
  - `10-panel-figuras.html`
  - `10b-panel-figuras-compacto.html`
  - `10c-panel-figuras-minimo.html`
  - `10d-panel-figuras-desplegable.html`
  - `13-rueda-radial.html`
  - `05-panel-elementos.html` y `06-elementos-opciones.html`: son de otra etapa (Elementos, ver `ELEMENTOS_SPEC.md`) y no forman parte de esta orden.
- **No muestres milímetros ni números de grosor** en ningún panel.
- **No repitas colores dentro de los paneles:** el color solo está en la barra y en la cápsula.
- **No agregues «Guardar elemento», «Pasar a fórmula / texto» ni «Abrir espacio debajo»** (EDITOR_SPEC lo prohíbe).

## Pendiente de decidir (no implementar todavía)
- **Cursores propios de cada herramienta** (EDITOR_SPEC §3.1, punto 1): todavía no tienen diseño aprobado.
- **Rueda radial:** decidir si se mejora (un solo gesto, qué colores muestra) o se queda igual. Hasta entonces, no se toca.
