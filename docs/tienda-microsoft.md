# Subir Finily a la Microsoft Store

## Cómo funciona
- Paquete MSIX: `windows/store/` (manifiesto, iconos y `Build-Msix.ps1`).
- En cada subida a GitHub, el flujo CI lo arma, lo firma con un certificado de prueba y lo
  instala (`Probar-Msix.ps1`): abre, escribe, guarda, abre con doble clic y se desinstala.
- Dentro de la tienda, Finily no busca actualizaciones por su cuenta.

## Pasos
1. Cuenta gratis de desarrollador individual: https://storedeveloper.microsoft.com →
   «Get started for free» → «Individual developer». Pide documento de identidad y selfie.
2. En Partner Center, reservar el nombre «Finily» (producto nuevo → MSIX).
3. En «Identidad del producto», copiar Name, Publisher y PublisherDisplayName en los
   valores por defecto de `Build-Msix.ps1`.
4. Armar el paquete: `gh workflow run release.yml --ref <rama>` → artefacto `windows-store-package`.
   No hay que firmarlo: lo firma Microsoft.
5. Subir el `.msix`, rellenar la ficha (abajo) y enviar.

Para cada actualización: subir la versión en `CMakeLists.txt` y repetir 4 y 5.

Examen de Microsoft (Windows App Certification Kit, 2027-01-01): apto con dos avisos que vienen
de Qt y no bloquean: «Blocked executables» (Qt puede abrir otros programas; solo importa en
Windows en modo S) y «DPIAwareness» (Qt lo activa al arrancar, no en el manifiesto).

Lo que GitHub no puede probar: presión y botones de la tableta, y la descarga de Aa y Σ. Mirarlo
en un Windows real.

## Ficha
Límites: descripción 10 000 caracteres, corta 270 a la vista, hasta 20 características de 200,
hasta 10 capturas PNG de 1366×768 o más.

- **Categoría:** Productividad. **Precio:** gratis. **Idioma:** español. **Mercados:** todos.
- **Privacidad:** https://github.com/Yorditry2/Finily/blob/main/PRIVACY.md
- **Soporte:** https://github.com/Yorditry2/Finily/issues

**Descripción corta**

> Pizarra y cuadernos para escribir a mano y dar clase. Gratis, sin cuenta y sin publicidad.

**Descripción**

> Finily es una pizarra y un cuaderno para escribir a mano con tableta gráfica, lápiz o ratón.
>
> Escribe con tres lápices, resalta, dibuja figuras que se enderezan solas y pinta con el bote. Abre un PDF y escribe encima. Pon dos hojas lado a lado: el ejercicio en una y tu desarrollo en la otra.
>
> Para dar clase, tus alumnos ven la hoja limpia en la videollamada, sin tus barras ni tus menús.
>
> Tus cuadernos se guardan en tu computadora, en la carpeta Documentos. No hace falta cuenta ni internet para escribir, y no hay publicidad. Exporta a PDF cuando quieras compartir.
>
> Finily es software libre (GPL-3.0).

**Características**

- Pizarra sin bordes y cuadernos con páginas
- Lápices, resaltador, borrador y bote de pintura
- Escribe a mano y conviértelo en texto o en fórmula (descarga opcional)
- Abre PDF, escribe encima y exporta a PDF
- Figuras, cuerpos en 3D y gráficas de funciones
- Dos hojas lado a lado
- Ventana limpia para clases por videollamada
- Modo claro y oscuro

**Justificación de `runFullTrust`** (en inglés, la lee Microsoft)

> Finily is a classic Win32 desktop application built with Qt and packaged as MSIX. It needs runFullTrust to run as a desktop process and to open and save the user's notebooks in the Documents folder.

**Notas para quien revisa**

> No account is needed. Press Ctrl+N to open a new page and draw with the mouse, a pen or a graphics tablet. The Aa and Σ buttons ask before downloading an optional recognition model; everything else works offline.

**Clasificación por edad:** sin violencia, sin compras, sin chat, sin contenido de otros usuarios,
sin ubicación. **Datos personales:** no recoge ninguno.
