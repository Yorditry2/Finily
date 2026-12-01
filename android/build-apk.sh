#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${1:-$ROOT/build-android}"
QT_DIR="${FINILY_QT_ANDROID_DIR:-$HOME/Qt/6.10.0/android_x86_64}"
QT_HOST_PATH="${FINILY_QT_HOST_PATH:-$HOME/Qt/6.10.0/gcc_64}"
SDK_ROOT="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
NDK_ROOT="${ANDROID_NDK_ROOT:-$SDK_ROOT/ndk/27.2.12479018}"
ABIS="${FINILY_ANDROID_ABIS:-arm64-v8a;x86_64}"
JOBS="${FINILY_BUILD_JOBS:-1}"

if [[ ! -x "$QT_DIR/bin/qt-cmake" ]]; then
    echo "No se encontró Qt para Android en: $QT_DIR" >&2
    echo "Define FINILY_QT_ANDROID_DIR o consulta android/README.md." >&2
    exit 1
fi
if [[ ! -x "$QT_HOST_PATH/libexec/androiddeployqt" && ! -x "$QT_HOST_PATH/bin/androiddeployqt" ]]; then
    echo "No se encontró androiddeployqt en el Qt anfitrión: $QT_HOST_PATH" >&2
    echo "Define FINILY_QT_HOST_PATH con Qt 6.10 para Linux." >&2
    exit 1
fi
if [[ ! -d "$SDK_ROOT/platforms/android-36" || ! -d "$NDK_ROOT" ]]; then
    echo "Faltan Android SDK 36 o NDK r27c en: $SDK_ROOT / $NDK_ROOT" >&2
    exit 1
fi
if [[ -z "${JAVA_HOME:-}" || ! -x "$JAVA_HOME/bin/java" ]]; then
    echo "Define JAVA_HOME con un JDK 17 o superior." >&2
    exit 1
fi

cmake_args=(
    -S "$ROOT"
    -B "$BUILD_DIR"
    -G Ninja
    -DCMAKE_BUILD_TYPE=Release
    -DFINILY_BUILD_TESTS=OFF
    -DANDROID_SDK_ROOT="$SDK_ROOT"
    -DANDROID_NDK_ROOT="$NDK_ROOT"
    -DQT_HOST_PATH="$QT_HOST_PATH"
    -DQT_ANDROID_ABIS="$ABIS"
    -DQT_ANDROID_DEPLOYMENT_TYPE=Debug
)

IFS=';' read -r -a abi_list <<< "$ABIS"
for abi in "${abi_list[@]}"; do
    case "$abi" in
        arm64-v8a)
            qt_abi="${FINILY_QT_ANDROID_ARM64_DIR:-$HOME/Qt/6.10.0/android_arm64_v8a}"
            cmake_args+=("-DQT_PATH_ANDROID_ABI_arm64-v8a=$qt_abi")
            ;;
        armeabi-v7a)
            qt_abi="${FINILY_QT_ANDROID_ARMV7_DIR:-$HOME/Qt/6.10.0/android_armv7}"
            cmake_args+=("-DQT_PATH_ANDROID_ABI_armeabi-v7a=$qt_abi")
            ;;
        x86)
            qt_abi="${FINILY_QT_ANDROID_X86_DIR:-$HOME/Qt/6.10.0/android_x86}"
            cmake_args+=("-DQT_PATH_ANDROID_ABI_x86=$qt_abi")
            ;;
        x86_64)
            ;;
        *)
            echo "ABI no compatible: $abi" >&2
            exit 1
            ;;
    esac
    if [[ "$abi" != x86_64 && ! -d "$qt_abi" ]]; then
        echo "No se encontró Qt para Android ($abi) en: $qt_abi" >&2
        exit 1
    fi
done

if [[ "${FINILY_ANDROID_RELEASE_SIGN:-0}" == 1 ]]; then
    for required in QT_ANDROID_KEYSTORE_PATH QT_ANDROID_KEYSTORE_ALIAS \
                    QT_ANDROID_KEYSTORE_STORE_PASS QT_ANDROID_KEYSTORE_KEY_PASS; do
        if [[ -z "${!required:-}" ]]; then
            echo "Falta la variable $required para firmar el APK." >&2
            exit 1
        fi
    done
    cmake_args+=(-DQT_ANDROID_DEPLOYMENT_TYPE=Release -DQT_ANDROID_SIGN_APK=ON)
fi

"$QT_DIR/bin/qt-cmake" "${cmake_args[@]}"

# Qt genera estos valores con un daemon de 2.5 GB. Mantener la compilación
# acotada evita dejar procesos Java residentes después de terminar.
gradle_properties="$BUILD_DIR/android-build/gradle.properties"
set_gradle_property() {
    local key="$1"
    local value="$2"
    if grep -q "^${key}=" "$gradle_properties"; then
        sed -i.bak "s|^${key}=.*|${key}=${value}|" "$gradle_properties"
    else
        printf '%s=%s\n' "$key" "$value" >> "$gradle_properties"
    fi
    rm -f "$gradle_properties.bak"
}
if [[ -f "$gradle_properties" ]]; then
    set_gradle_property org.gradle.daemon false
    set_gradle_property org.gradle.parallel false
    set_gradle_property org.gradle.jvmargs "-Xmx1024m -XX:MaxMetaspaceSize=384m -Dfile.encoding=UTF-8"
fi

cmake --build "$BUILD_DIR" --target apk --parallel "$JOBS"

apk_path="$(find "$BUILD_DIR" -type f -name '*.apk' -printf '%T@ %p\n' \
    | sort -nr | head -n 1 | cut -d' ' -f2-)"
if [[ -z "$apk_path" || ! -f "$apk_path" ]]; then
    echo "La compilación terminó, pero no se encontró ningún APK." >&2
    exit 1
fi

version="$(tr -d '\r\n' < "$BUILD_DIR/finily-version.txt")"
dist_dir="$ROOT/dist-android"
mkdir -p "$dist_dir"
cp "$apk_path" "$dist_dir/Finily-Android.apk"
cp "$apk_path" "$dist_dir/Finily-Android-$version.apk"
(
    cd "$dist_dir"
    sha256sum "Finily-Android-$version.apk" > "SHA256SUMS-Android.txt"
)

echo "APK: $dist_dir/Finily-Android.apk"
if [[ "${FINILY_ANDROID_INSTALL:-0}" == 1 ]]; then
    "$SDK_ROOT/platform-tools/adb" install -r "$dist_dir/Finily-Android.apk"
fi
