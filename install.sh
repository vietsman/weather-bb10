#!/bin/sh
# Install the Open-Meteo replacement and Open-Meteo branding into the stock
# BlackBerry 10 Weather app. Files are overwritten in place (owned by apps:10098).
#
# Works from the repo tree or from the unified release zip (the library is
# at data/libweatherlib.so.1 there).
#
# Usage: ./install.sh root@<phone-ip> [path/to/libweatherlib.so.1]
set -eu

PHONE=${1:-}
if [ -z "$PHONE" ]; then
    echo "usage: $0 root@<phone-ip> [path/to/libweatherlib.so.1]" >&2
    exit 2
fi

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if [ "${2:-}" ]; then
    LIB=$2
elif [ -f "$SCRIPT_DIR/libweatherlib.so.1" ]; then
    LIB=$SCRIPT_DIR/libweatherlib.so.1
elif [ -f "$SCRIPT_DIR/data/libweatherlib.so.1" ]; then
    LIB=$SCRIPT_DIR/data/libweatherlib.so.1
elif [ -f "$SCRIPT_DIR/replacement/libweatherlib.so.1" ]; then
    LIB=$SCRIPT_DIR/replacement/libweatherlib.so.1
else
    echo "error: libweatherlib.so.1 not found (run ./build.sh or pass its path)" >&2
    exit 1
fi
[ -f "$LIB" ] || { echo "error: $LIB not found" >&2; exit 1; }

for tool in ssh scp python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "error: $tool is required" >&2; exit 1; }
done

SSH_OPTS=${SSH_OPTS:-}
# shellcheck disable=SC2086
ssh $SSH_OPTS "$PHONE" true || { echo "error: cannot ssh to $PHONE" >&2; exit 1; }

APP=$(ssh $SSH_OPTS "$PHONE" 'ls -d /apps/sys.weather.* 2>/dev/null | head -n 1')
[ -n "$APP" ] || { echo "error: stock Weather app not found under /apps on $PHONE" >&2; exit 1; }
PKG=$(basename "$APP")
echo "App: $APP"

TMP=$(mktemp -d "${TMPDIR:-/tmp}/weather-bb10.XXXXXX")
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT INT TERM HUP

echo "Installing libweatherlib.so.1..."
# shellcheck disable=SC2086
scp -q $SSH_OPTS "$LIB" "$PHONE:/tmp/libweatherlib.so.1"
# shellcheck disable=SC2086
ssh $SSH_OPTS "$PHONE" "
    set -e
    if [ ! -d '$APP/native/lib' ]; then
        mkdir -p '$APP/native/lib'
        chown apps:10098 '$APP/native/lib'
        chmod 750 '$APP/native/lib'
    fi
    mv -f /tmp/libweatherlib.so.1 '$APP/native/lib/libweatherlib.so.1'
    chown apps:10098 '$APP/native/lib/libweatherlib.so.1'
    chmod 755 '$APP/native/lib/libweatherlib.so.1'
"

echo "Updating QML branding..."
# shellcheck disable=SC2086
scp -q $SSH_OPTS "$PHONE:$APP/native/assets/Components/LocationDropDown.qml" "$TMP/LocationDropDown.qml"
# shellcheck disable=SC2086
scp -q $SSH_OPTS "$PHONE:$APP/native/assets/Components/WeatherProviderLink.qml" "$TMP/WeatherProviderLink.qml"

python3 - "$TMP" <<'PY'
import os
import sys

tmp = sys.argv[1]

def patch_file(name, edits):
    path = os.path.join(tmp, name)
    with open(path, "rb") as f:
        data = f.read()
    eol = "\r\n" if b"\r\n" in data else "\n"
    changed = False
    missing = 0
    for label, old, new in edits:
        old_b = old.replace("\n", eol).encode("ascii")
        new_b = new.replace("\n", eol).encode("ascii")
        if new_b in data:
            continue
        if data.count(old_b) == 1:
            data = data.replace(old_b, new_b, 1)
            changed = True
        else:
            missing += 1
            print("  warning: %s: stock text not found for %s; left unchanged" % (name, label))
    if changed:
        with open(path, "wb") as f:
            f.write(data)
        print("  %s: %s" % (name, "patched (some patterns missing)" if missing else "patched"))
    elif missing:
        print("  %s: not patched" % name)
    else:
        print("  %s: already patched" % name)

patch_file("LocationDropDown.qml", [
    ("AccuWeather logo",
     '            ImageView {\n'
     '                imageSource: "../images/logo-accuweather.png"\n'
     '                horizontalAlignment: HorizontalAlignment.Left\n'
     '            }\n',
     '            InfoLabel {\n'
     '                text: "Open-Meteo.com"\n'
     '                horizontalAlignment: HorizontalAlignment.Left\n'
     '                fontSize: deviceConfig.ddFontSize\n'
     '                fontWeight: deviceConfig.ddFontWeight\n'
     '            }\n'),
])

patch_file("WeatherProviderLink.qml", [
    ("accessibility label",
     '        name: qsTr("More at") + Retranslate.onLanguageChanged + " AccuWeather.com"\n',
     '        name: qsTr("More at") + Retranslate.onLanguageChanged + " Open-Meteo.com"\n'),
    ("AccuWeather logo",
     '        ImageView {\n'
     '            id: providerLogo\n'
     '            imageSource: "asset:///images/logo-accuweather.png"\n'
     '            verticalAlignment: VerticalAlignment.Center\n'
     '        }\n',
     '        InfoLabel {\n'
     '            translationX: 5\n'
     '            translationY: -2\n'
     '            text: "Open-Meteo.com"\n'
     '            fontSize: deviceConfig.providerLinkFontSize\n'
     '            fontWeight: deviceConfig.providerLinkFontWeight\n'
     '            verticalAlignment: VerticalAlignment.Center\n'
     '        }\n'),
])
PY

# shellcheck disable=SC2086
scp -q $SSH_OPTS "$TMP/LocationDropDown.qml" "$PHONE:$APP/native/assets/Components/LocationDropDown.qml"
# shellcheck disable=SC2086
scp -q $SSH_OPTS "$TMP/WeatherProviderLink.qml" "$PHONE:$APP/native/assets/Components/WeatherProviderLink.qml"
# shellcheck disable=SC2086
ssh $SSH_OPTS "$PHONE" "
    chown apps:10098 '$APP/native/assets/Components/LocationDropDown.qml' '$APP/native/assets/Components/WeatherProviderLink.qml'
    chmod 640 '$APP/native/assets/Components/LocationDropDown.qml' '$APP/native/assets/Components/WeatherProviderLink.qml'
"

echo "Clearing cached data and stopping Weather..."
# shellcheck disable=SC2086
ssh $SSH_OPTS "$PHONE" "
    rm -f '/accounts/1000/appdata/$PKG/data/cache.json'
    pid=\$(slog2info 2>/dev/null | sed -n 's/.*WeatherApp\\.\\([0-9]*\\).*/\\1/p' | tail -n 1)
    if [ -n \"\$pid\" ]; then slay -9 -f \"\$pid\" 2>/dev/null || true; fi
"

echo "Done. Launch Weather on the phone."
