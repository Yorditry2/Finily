#!/usr/bin/env bash
# Añade el APK, ya compilado y firmado en este equipo, a una versión publicada. Desde ahí las tabletas
# la anuncian. Uso: android/publish-apk.sh v0.6.2 [archivo.apk]
set -euo pipefail
tag="$1"
work="${FINILY_ANDROID_WORK:-$HOME/.cache/finily-android}"
sdk="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
apk="${2:-$work/b_arm64_v8a/android-build/build/outputs/apk/release/android-build-release-signed.apk}"
repo="$(gh repo view --json nameWithOwner -q .nameWithOwner)"
tools="$(find "$sdk/build-tools" -mindepth 1 -maxdepth 1 | sort -V | tail -1)"
export JAVA_HOME="${JAVA_HOME:-$work/jdk}"
export PATH="$JAVA_HOME/bin:$PATH"

"$tools/apksigner" verify "$apk"
"$tools/aapt2" dump badging "$apk" | grep -q "versionName='${tag#v}'" || { echo "El APK no es la versión $tag" >&2; exit 1; }

dist="$(mktemp -d)"
trap 'rm -rf "$dist"' EXIT
cp "$apk" "$dist/Finily-Android.apk"
gh release download "$tag" --repo "$repo" --dir "$dist" -p update-manifest.json -p SHA256SUMS.txt
python3 - "$dist" "$repo" "$tag" <<'PY'
import hashlib, json, sys
from pathlib import Path

dist, repo, tag = Path(sys.argv[1]), sys.argv[2], sys.argv[3]
name = "Finily-Android.apk"
sha = hashlib.sha256((dist / name).read_bytes()).hexdigest()
manifest = json.loads((dist / "update-manifest.json").read_text(encoding="utf-8"))
manifest["android"] = {"asset": name, "url": f"https://github.com/{repo}/releases/download/{tag}/{name}", "sha256": sha}
(dist / "update-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
sums = [l for l in (dist / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines() if l and not l.endswith(name)]
(dist / "SHA256SUMS.txt").write_text("\n".join(sums + [f"{sha}  {name}"]) + "\n", encoding="utf-8")
PY
# El manifiesto va al final: cuando una tableta lo lea, el APK ya está.
gh release upload "$tag" --repo "$repo" "$dist/Finily-Android.apk" "$dist/SHA256SUMS.txt" --clobber
gh release upload "$tag" --repo "$repo" "$dist/update-manifest.json" --clobber
