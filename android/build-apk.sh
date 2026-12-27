#!/usr/bin/env bash
# Compila el APK de Finily. Uso: android/build-apk.sh [arm64_v8a|x86_64]
# Para repartir una prueba: FINILY_PRERELEASE=prueba4 android/build-apk.sh
# La firma se guarda fuera del proyecto. Si se pierde, las tabletas no aceptan actualizaciones
# sin desinstalar antes: conviene tener una copia.
set -euo pipefail
abi="${1:-arm64_v8a}"
root="$(cd "$(dirname "$0")/.." && pwd)"
qt="${FINILY_QT:-$HOME/Qt/6.10.0}"
sdk="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
ndk="${ANDROID_NDK_ROOT:-$sdk/ndk/27.2.12479018}"
work="${FINILY_ANDROID_WORK:-$HOME/.cache/finily-android}"
export JAVA_HOME="${JAVA_HOME:-$work/jdk}"
export PATH="$JAVA_HOME/bin:$PATH"
build="$work/b_$abi"

# OpenSSL para Android: Qt no lo trae. Versión fija y comprobada.
ssl="$work/openssl"
(
    mkdir -p "$ssl" && cd "$ssl"
    cat > SHA256SUMS <<'SUMS'
1e6c12ae0c2dadfe9d178d7f80f0ab248a1877a234066098bf5594e5205e5740  arm64-v8a/libcrypto_3.so
01d2bd0baac626efd3309f35f99c4b826dd9b885a7e4d14d5b12b3603d3a407f  arm64-v8a/libssl_3.so
bc4bdd31835659e639c2dc8f0a722342f51230074c23ee3dd6d1fa2353d72db1  x86_64/libcrypto_3.so
2af32571317adf90fb7a007756a17dd15cd2469da9ebbd4e973883f8753369c1  x86_64/libssl_3.so
SUMS
    while read -r _ file; do
        [[ -f "$file" ]] || curl -fsSL --create-dirs -o "$file" \
            "https://raw.githubusercontent.com/KDAB/android_openssl/b71f1470962019bd89534a2919f5925f93bc5779/ssl_3/$file"
    done < SHA256SUMS
    sha256sum --quiet -c SHA256SUMS
)

# ONNX Runtime para Android (motor ligero «Letra bonita» PP-OCRv5). Versión fija y comprobada.
ort="$work/ort"
(
    mkdir -p "$ort" && cd "$ort"
    aar="onnxruntime-android-1.22.0.aar"
    [[ -f "$aar" ]] || curl -fsSL -o "$aar" \
        "https://repo1.maven.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/1.22.0/$aar"
    echo "04a4617a9c797cf49225595e45b5546081cb34c86ac817581141577d3b7dbfe2  $aar" | sha256sum --quiet -c -
    if [[ ! -f arm64-v8a/libonnxruntime.so || ! -f x86_64/libonnxruntime.so ]]; then
        python3 - "$aar" <<'PY'
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    for abi in ("arm64-v8a", "x86_64"):
        os.makedirs(abi, exist_ok=True)
        with open(f"{abi}/libonnxruntime.so", "wb") as out:
            out.write(z.read(f"jni/{abi}/libonnxruntime.so"))
PY
    fi
    cat > SHA256SUMS <<'SUMS'
999ecfdb5b5a13e4097487773b6d71ce8a075408a237daab072e8f5e817bd78e  arm64-v8a/libonnxruntime.so
e3e67500ac56271802355bad3a46dcfcb90ce6392d9c4793b5a2c48da0d2a4e9  x86_64/libonnxruntime.so
SUMS
    sha256sum --quiet -c SHA256SUMS
)

keys="$HOME/.config/finily-android"
if [[ ! -f "$keys/finily.keystore" ]]; then
    mkdir -p "$keys" && chmod 700 "$keys"
    (umask 077; head -c 24 /dev/urandom | base64 | tr -d '/+=\n' > "$keys/clave.txt")
    keytool -genkeypair -keystore "$keys/finily.keystore" -alias finily -keyalg RSA -keysize 3072 \
        -validity 10000 -dname "CN=Finily" -storepass "$(<"$keys/clave.txt")" -keypass "$(<"$keys/clave.txt")"
    chmod 600 "$keys/finily.keystore"
fi
QT_ANDROID_KEYSTORE_STORE_PASS="$(<"$keys/clave.txt")"
export QT_ANDROID_KEYSTORE_STORE_PASS QT_ANDROID_KEYSTORE_KEY_PASS="$QT_ANDROID_KEYSTORE_STORE_PASS"
export QT_ANDROID_KEYSTORE_PATH="$keys/finily.keystore" QT_ANDROID_KEYSTORE_ALIAS=finily

"$qt/android_$abi/bin/qt-cmake" -S "$root" -B "$build" -G Ninja \
    -DANDROID_SDK_ROOT="$sdk" -DANDROID_NDK_ROOT="$ndk" -DQT_HOST_PATH="$qt/gcc_64" \
    -DCMAKE_BUILD_TYPE=Release -DQT_ANDROID_SIGN_APK=ON -DFINILY_OPENSSL_DIR="$ssl" \
    -DFINILY_ORT_DIR="$ort" \
    -DFINILY_PRERELEASE="${FINILY_PRERELEASE:-}" ${FINILY_CMAKE_ARGS:-}
nice cmake --build "$build" --target apk -j"${JOBS:-2}"
find "$build/android-build" -name '*.apk' -newer "$build/CMakeCache.txt" -exec ls -la {} +
