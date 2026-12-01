# Finily

**Pizarra digital nativa y anotador de PDF para Linux, Windows y Android** (C++20 + Qt 6), diseñada para clases, apuntes y resolución de ejercicios con **tableta gráfica** (Wacom, Huion, XP-Pen, etc.), **lápiz digital**, **pantalla táctil** o **mouse**. En Linux es compatible con **Wayland** y **X11**.

## Capturas de pantalla

| Pizarra infinita (tema oscuro) | Cuaderno A4 (escritura real con tableta) |
| --- | --- |
| ![Editor en pizarra oscura](assets/screenshots/editor-dark.png) | ![Editor en hoja A4 con escritura real](assets/screenshots/editor-light.png) |

<details>
<summary>Biblioteca de cuadernos y pizarras (Pantalla de inicio)</summary>

![Biblioteca de cuadernos en Finily](assets/screenshots/home-library.png)

</details>

## Características principales

- **Tinta líquida a 200 Hz:** soporte nativo de presión e inclinación por hardware (`QTabletEvent`), estabilizador gaussiano por velocidad con protección de esquinas, sensibilidad configurable y **4 puntas reales** (*Bolígrafo*, *Pluma fuente*, *Lápiz grafito* y *Tiza*), además de escritura fluida con mouse.
- **Biblioteca de cuadernos:** pantalla de inicio con modo claro/oscuro, miniaturas reales, búsqueda en vivo, formatos **Infinita**, **Hoja A4** y **Diapo 16:9**, temas de pizarra y papel, y autoguardado automático.
- **Herramientas completas:** Pluma fuente, Bolígrafo gel, Resaltador (2 modos minimalistas, mezcla *Multiply* sobre fondos claros/PDF y trazo recto al mantener), Borrador (**Por trazo** o **Parcial** con corte limpio en trazos/figuras y recorte exacto hasta intersecciones con `Shift`), Balde/relleno con **capas de profundidad** en sólidos 3D y regiones cerradas, Figuras geométricas + *Hold-to-Shape* + marcas de congruencia, Polilínea, Lazo (mover fluido, escalar, rotar, duplicar, nivelar letras y pasar a texto), Texto inline y Puntero láser.
- **Auto-embellecer al pausar (tecla `M`):** opcional y desactivado por defecto. Al pausar el lápiz, nivela y ordena la escritura recién hecha con la pluma o el bolígrafo; el primer `Ctrl+Z` devuelve el trazo original. Además, el lazo puede pasar lo escrito a texto con un reconocedor matemático embebido en C++ (100 % offline).
- **PDF e imágenes:** importa PDF multipágina o imágenes desde disco/portapapeles (`Ctrl+V`) y exporta tu clase completa en PDF vectorial (`Ctrl+E`).

## Descarga directa (Windows y Linux)

Desde [Releases](../../releases) puedes descargar los binarios listos para usar:

- **Windows x64 (`Finily-Setup-x64.exe`):** instalador por usuario (sin permisos de administrador) que incluye Qt y añade Finily al menú Inicio.
- **Ubuntu / Debian x64 (`Finily-Linux-x64.deb`):** paquete instalable con `sudo apt install ./Finily-Linux-x64.deb`.
- **Linux x64 portable (`Finily-Linux-x64.tar.gz`):** paquete autocontenido con Qt 6 incluido; descomprímelo y ejecuta `./Finily/finily`, o instala los accesos de escritorio locales con `./Finily/install.sh`.

## Compilar el APK de Android

Android se compila como un destino independiente, sin cambiar los binarios de Windows o Linux:

```bash
./android/build-apk.sh
```

Consulta [`android/README.md`](android/README.md) para instalar Qt para Android, el NDK y el JDK, firmar el APK e instalarlo en una tablet. El resultado queda en `dist-android/Finily-Android.apk`.

## Compilar desde el código fuente (Linux)

- **Arch / EndeavourOS / Manjaro:**
  ```bash
  sudo pacman -S cmake ninja gcc qt6-base qt6-svg qt6-webengine # o qt6-pdf si está separado
  ```
  *(Nota: en Arch Linux `Qt6::Pdf` viene incluido en el paquete `qt6-webengine`.)*
- **Ubuntu / Debian (24.04+):**
  ```bash
  sudo apt install cmake ninja-build g++ qt6-base-dev qt6-svg-dev qt6-pdf-dev qt6-wayland
  ```
- **Fedora:**
  ```bash
  sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel qt6-qtsvg-devel qt6-qtwebengine-devel
  ```

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/finily
```

Para ejecutar las pruebas unitarias (`ctest`):
```bash
ctest --test-dir build --output-on-failure
```

Instalación opcional para tu usuario (binario, lanzador de escritorio, icono y asociación `.finily`):
```bash
cmake --install build --prefix "$HOME/.local"
```

## Compilar instalador en Windows x64

La integración directa de los botones físicos del pad Wacom usa el controlador de Linux.

En Windows, los cuadernos nuevos se guardan en `Documentos\Finily`. Si esa carpeta no admite escritura, Finily guarda los nuevos cuadernos en la biblioteca local de tu perfil. Las dos ubicaciones aparecen en la misma biblioteca de la aplicación.

Para compilar el instalador desde el código fuente, instala las dependencias en la terminal de [MSYS2 UCRT64](https://www.msys2.org/docs/environments/):

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,nsis,qt6-base,qt6-svg,qt6-pdf}
```

Desde el símbolo del sistema de Windows, ejecuta en la raíz del proyecto:

```bat
windows\Build-Installer.cmd C:\msys64\ucrt64
```

El instalador se genera en `build-windows\Finily-Setup-x64.exe`.

## Atajos de teclado

| Atajo | Acción |
| --- | --- |
| `P` / `B` / `H` / `E` | Pluma / Bolígrafo / Resaltador / Borrador |
| `S` / `L` / `A` / `T` / `K` | Figuras / Polilínea / Lazo / Texto / Láser |
| `M` | Activar / desactivar **Auto-embellecer al pausar** |
| `Tab` | Ocultar / mostrar interfaz (modo presentación) |
| `Espacio` (mantener) | Mover lienzo (mano) |
| `Ctrl+Z` / `Ctrl+Shift+Z` | Deshacer / Rehacer |
| `Ctrl+S` / `Ctrl+O` / `Ctrl+E` | Guardar cuaderno / Importar PDF / Exportar PDF |
| `Ctrl+0` | Restablecer zoom |
| `Re Pág` / `Av Pág` | Página anterior / siguiente |

## Contribuir

¿Quieres ayudar a mejorar Finily? Consulta [CONTRIBUTING.md](CONTRIBUTING.md) para ver la arquitectura, el estilo de código y cómo compilar y correr los tests.

## Licencia

Finily es software libre publicado bajo la licencia **GNU General Public License v3.0** (GPL-3.0). Consulta el archivo [LICENSE](LICENSE) para más detalles.
