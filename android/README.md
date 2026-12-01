# Finily para Android

Android es un destino independiente. Comparte el motor C++ con Windows/Linux, pero genera su propio `finily_android`, manifiesto, recursos y APK. No modifica el ejecutable ni el instalador de escritorio.

## Requisitos

- Qt 6.10 para Linux, kit `gcc_64` (herramientas anfitrionas como `moc` y `androiddeployqt`).
- Qt 6.10 para Android, kit `android_x86_64` (herramientas y emulador) y `android_arm64_v8a` (tabletas físicas), con **Qt Svg** en ambos.
- Android SDK Platform 36 y Build Tools 35/36.
- Android NDK r27c: `27.2.12479018`.
- JDK 17 o superior.
- CMake y Ninja.

Qt PDF no se distribuye para Android. La importación usa `android.graphics.pdf.PdfRenderer`; la exportación sigue usando `QPdfWriter` de Qt y conserva los trazos vectoriales.

## Compilar el APK

```bash
export JAVA_HOME=/ruta/al/jdk
export FINILY_QT_HOST_PATH="$HOME/Qt/6.10.0/gcc_64"
export ANDROID_SDK_ROOT="$HOME/Android/Sdk"
export ANDROID_NDK_ROOT="$ANDROID_SDK_ROOT/ndk/27.2.12479018"
export FINILY_QT_ANDROID_DIR="$HOME/Qt/6.10.0/android_x86_64"
export FINILY_QT_ANDROID_ARM64_DIR="$HOME/Qt/6.10.0/android_arm64_v8a"

./android/build-apk.sh
```

El script compila la app en modo Release, pero genera un APK de pruebas firmado con la clave de depuración para poder instalarlo. No es un APK publicable en Google Play.

Salida:

- `dist-android/Finily-Android.apk`
- `dist-android/Finily-Android-<versión>.apk`
- `dist-android/SHA256SUMS-Android.txt`

Para instalarlo en un dispositivo o emulador conectado:

```bash
FINILY_ANDROID_INSTALL=1 ./android/build-apk.sh
```

También se puede instalar manualmente:

```bash
adb install -r dist-android/Finily-Android.apk
```

## Firmar para publicación

Define estas variables y compila con `FINILY_ANDROID_RELEASE_SIGN=1`:

```bash
export QT_ANDROID_KEYSTORE_PATH=/ruta/privada/finily.jks
export QT_ANDROID_KEYSTORE_ALIAS=finily
export QT_ANDROID_KEYSTORE_STORE_PASS=...
export QT_ANDROID_KEYSTORE_KEY_PASS=...
FINILY_ANDROID_RELEASE_SIGN=1 ./android/build-apk.sh
```

No guardes contraseñas ni keystores en el repositorio.

## Comportamiento específico de Android

- El lápiz es el único que dibuja; la mano no crea trazos.
- Un dedo selecciona y mueve objetos, o dibuja un rectángulo de selección.
- Dos dedos mueven y hacen zoom sobre el punto de apoyo.
- El lápiz usa presión, inclinación, borrador y botones cuando el dispositivo los expone.
- La barra de Android muestra 4 colores y omite Deshacer/Rehacer, Selección, Mano, Elementos, Ajustes y Presentación.
- La barra izquierda usa botones más grandes y separados para dedos y lápiz.
- El botón secundario del lápiz borra mientras se mantiene pulsado.
- Android usa superficies opacas, sin blur ni sombras, y animaciones reducidas.
- La compilación usa un solo trabajo por defecto; Gradle no deja daemon residente y limita su JVM a 1 GB para reducir el consumo de RAM.
- El botón Atrás cierra menús, cancela la interacción o vuelve a la biblioteca; en Inicio cierra la app tras guardar.
- Al pasar a segundo plano se confirma el trazo/texto activo y se guardan las pestañas.
- La biblioteca se guarda en el almacenamiento privado de la app. Importar y exportar usa el selector nativo de Android.
- El actualizador interno está desactivado: las actualizaciones las gestiona Google Play.

## ABIs

Por defecto se incluyen `arm64-v8a` y `x86_64`. Para añadir `armeabi-v7a` o `x86`, instala el kit Qt correspondiente y define `FINILY_ANDROID_ABIS`, por ejemplo:

```bash
FINILY_ANDROID_ABIS='arm64-v8a;armeabi-v7a;x86_64' ./android/build-apk.sh
```

El kit principal debe ser `android_x86_64`; Qt añade esa ABI automáticamente a los paquetes multi-ABI.
