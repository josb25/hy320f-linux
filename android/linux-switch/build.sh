#!/bin/sh
# Builds linux-switch.apk with the plain Android SDK tools (no Gradle):
# aapt2, javac, d8, zipalign, apksigner. Signed with the Android debug key
# (~/.android/debug.keystore); there is nothing to update it over.
#   ANDROID_HOME   default %LOCALAPPDATA%/Android/Sdk or ~/Android/Sdk
#   BUILD_TOOLS    default 36.1.0, PLATFORM default android-35
set -eu
cd "$(dirname "$0")"
SDK=${ANDROID_HOME:-${LOCALAPPDATA:+$LOCALAPPDATA/Android/Sdk}}
SDK=${SDK:-$HOME/Android/Sdk}
BT="$SDK/build-tools/${BUILD_TOOLS:-36.1.0}"
JAR="$SDK/platforms/${PLATFORM:-android-35}/android.jar"
EXE=; [ -e "$BT/aapt2.exe" ] && EXE=.exe
BAT=; [ -e "$BT/d8.bat" ] && BAT=.bat
OUT=build
rm -rf "$OUT"; mkdir -p "$OUT/res" "$OUT/classes" "$OUT/dex"

"$BT/aapt2$EXE" compile --dir res -o "$OUT/res.zip"
"$BT/aapt2$EXE" link -I "$JAR" --manifest AndroidManifest.xml -o "$OUT/unsigned.apk" "$OUT/res.zip"
javac -encoding UTF-8 --release 8 -classpath "$JAR" -d "$OUT/classes" \
	src/org/hy320f/linuxswitch/*.java 2>&1 | grep -v "^warning: \[options\]\|^1 warning" || true
"$BT/d8$BAT" --release --min-api 26 --lib "$JAR" --output "$OUT/dex" "$OUT"/classes/org/hy320f/linuxswitch/*.class
python - "$OUT/unsigned.apk" "$OUT/dex/classes.dex" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "a", zipfile.ZIP_DEFLATED) as apk:
    apk.write(sys.argv[2], "classes.dex")
PY
"$BT/zipalign$EXE" -f 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"
"$BT/apksigner$BAT" sign --ks "$HOME/.android/debug.keystore" --ks-pass pass:android \
	--key-pass pass:android --out linux-switch.apk "$OUT/aligned.apk"
"$BT/apksigner$BAT" verify linux-switch.apk
echo "built $(pwd)/linux-switch.apk"
