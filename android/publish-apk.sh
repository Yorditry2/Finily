#!/usr/bin/env bash
# Publica el APK, ya compilado y firmado en este equipo, en la versión «tableta» de GitHub. Desde ahí
# las tabletas la anuncian; las versiones de PC (v*) no se tocan.
# Uso: android/publish-apk.sh <notas.md> [archivo.apk]
set -euo pipefail
notes="$1"
tag=tableta
work="${FINILY_ANDROID_WORK:-$HOME/.cache/finily-android}"
sdk="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
apk="${2:-$work/b_arm64_v8a/android-build/finily.apk}"
repo="$(gh repo view --json nameWithOwner -q .nameWithOwner)"
tools="$(find "$sdk/build-tools" -mindepth 1 -maxdepth 1 | sort -V | tail -1)"
export JAVA_HOME="${JAVA_HOME:-$work/jdk}"
export PATH="$JAVA_HOME/bin:$PATH"

"$tools/apksigner" verify "$apk"
badging="$("$tools/aapt2" dump badging "$apk")"
version="$(sed -n "s/.* versionName='\([^']*\)'.*/\1/p" <<<"$badging" | head -1)"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "«$version» no es una versión para publicar" >&2; exit 1; }
grep -q "native-code: 'arm64-v8a'" <<<"$badging" || { echo "El APK no es para tabletas (arm64)" >&2; exit 1; }

dist="$(mktemp -d)"
trap 'rm -rf "$dist"' EXIT
cp "$apk" "$dist/Finily-Android.apk"
python3 - "$dist" "$repo" "$tag" "$version" <<'PY'
import datetime, hashlib, json, sys
from pathlib import Path

dist, repo, tag, version = Path(sys.argv[1]), *sys.argv[2:]
name = "Finily-Android.apk"
manifest = {
    "version": version,
    "tag": tag,
    "published_at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    "release_url": f"https://github.com/{repo}/releases/tag/{tag}",
    "android": {
        "asset": name,
        "url": f"https://github.com/{repo}/releases/download/{tag}/{name}",
        "sha256": hashlib.sha256((dist / name).read_bytes()).hexdigest(),
    },
}
(dist / "update-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
PY
title="Finily $version para tabletas"
if gh release view "$tag" --repo "$repo" >/dev/null 2>&1; then
    gh release edit "$tag" --repo "$repo" --title "$title" --notes-file "$notes" --latest=false
else
    gh release create "$tag" --repo "$repo" --target "$(git rev-parse HEAD)" --title "$title" --notes-file "$notes" --latest=false
fi
# El manifiesto va al final: cuando una tableta lo lea, el APK ya está.
gh release upload "$tag" --repo "$repo" "$dist/Finily-Android.apk" --clobber
gh release upload "$tag" --repo "$repo" "$dist/update-manifest.json" --clobber
