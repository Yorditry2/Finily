# Subir Finily a la Microsoft Store

## Ya preparado
- Paquete MSIX: `windows/store/` (manifiesto, iconos y `Build-Msix.ps1`).
- GitHub lo arma junto al instalador: artefacto `windows-store-package`.
- Dentro de la tienda, Finily no busca actualizaciones por su cuenta.
- `PRIVACY.md` declara todas las conexiones a internet.
- Logo de la ficha (300×300): `windows/store/ficha-logo-300.png`.

## Falta antes de subir
1. Terminar los arreglos del programa.
2. Cuenta individual en https://storedeveloper.microsoft.com (documento y selfie).
3. Reservar «Finily» y copiar de «Identidad del producto»: Name, Publisher y PublisherDisplayName.
4. Armar el paquete: `gh workflow run release.yml --ref <rama>` (la rama debe estar en GitHub).
   Para el definitivo, poner los tres datos en los valores por defecto de `Build-Msix.ps1`.
5. Subir el número de versión en `CMakeLists.txt` en cada envío.
6. Probar en un Windows real (ver abajo).
7. Publicar `PRIVACY.md` en `main`.
8. Capturas nuevas (1366×768 o más), ya con los arreglos.

## Prueba en Windows
Instalar sin firma de tienda: activar «Modo de desarrollador», descomprimir el `.msix`
y ejecutar `Add-AppxPackage -Register .\AppxManifest.xml` en esa carpeta.

- Abre y escribe con la tableta (presión y botones).
- Doble clic en un `.finily` lo abre.
- Los cuadernos ya guardados aparecen.
- La Tienda de Finily y el reconocimiento de escritura descargan.
- No aparece el aviso de actualización.
- Desinstalar: los cuadernos siguen en `Documentos\Finily`. Los ajustes, sellos y
  plantillas nuevos creados dentro del paquete sí se borran.

## Ficha (borrador)
- Categoría: Productividad (o Educación). Precio: gratis.
- Privacidad: https://github.com/Yorditry2/Finily/blob/main/PRIVACY.md
- Soporte: https://github.com/Yorditry2/Finily/issues
- Descripción corta: Pizarra y cuadernos para escribir a mano y dar clase.
- Descripción:
  > Finily es una pizarra y cuaderno para escribir a mano con tableta o lápiz.
  > Escribe, dibuja figuras, resalta, anota PDF y exporta tu trabajo a PDF.
  > Tus cuadernos se guardan en tu computadora. Sin cuentas ni publicidad.
  > Es software libre (GPL-3.0).
- Justificación de `runFullTrust`: Finily es una aplicación de escritorio Win32 (Qt)
  empaquetada como MSIX; necesita confianza total para ejecutarse.
