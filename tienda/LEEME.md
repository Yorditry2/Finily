# Tienda

Catálogo y paquetes descargables para **Inicio > Tienda** y **Elementos > Tienda**. No van dentro del instalador: se sirven desde el release `tienda-v1` de GitHub con verificación HTTPS y SHA-256.

## Estructura
- `catalog.json`: índice ligero (`version: 1`) con metadatos, URL, tamaño en bytes y `sha256` de cada paquete.
- `dibujos/geometria.json`: 31 dibujos vectoriales de Geometría (`courseId: "geometria"`).
- `dibujos/biologia.json`: 3 dibujos vectoriales de Biología (`courseId: "biologia"`).
- `dibujos/quimica.json`: 3 dibujos vectoriales de Química (`courseId: "quimica"`).
- `plantillas/*.svg`: 4 plantillas de hoja A4 (`plano-cartesiano.svg`, `papel-polar.svg`, `quimica-organica.svg`, `pentagrama.svg`).

Los dibujos siguen el mismo formato de `stickers.json` (`StickerLibrary.cpp`). Sus colores son los del tema oscuro y se adaptan al insertarlos porque se cargan con `isCustom = false`.

## Publicar o actualizar `tienda-v1`

Importante: usar siempre `--latest=false` para no alterar el enlace `releases/latest/download/update-manifest.json` que usan las actualizaciones de PC.

```bash
gh release create tienda-v1 --repo Yorditry2/Finily --latest=false \
  --title "Finily Tienda v1" \
  --notes "Catálogo y paquetes descargables para la Tienda de Finily (dibujos vectoriales y plantillas)." \
  tienda/catalog.json \
  tienda/dibujos/*.json \
  tienda/plantillas/*.svg
```

Si `tienda-v1` ya existe, reemplazar archivos con:

```bash
gh release upload tienda-v1 --repo Yorditry2/Finily --clobber \
  tienda/catalog.json \
  tienda/dibujos/*.json \
  tienda/plantillas/*.svg
```
