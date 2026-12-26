#!/bin/sh
# weather-bb10 addon: installs the Open-Meteo replacement library and the
# Open-Meteo branding into the stock Weather app, in place.
#
# The addon directory is only the installation vehicle: this script copies
# the payload into the app's native directories (native/lib and
# native/assets/Components) and the app runs it from there.  The installer
# runs this script at install time and the boot loader runs it at every
# boot; it is idempotent and exits early once the app already carries the
# replacement, so boot runs cost almost nothing and never restart the app.
PATH=/base/bin:/base/usr/bin:/usr/bin:/bin:/usr/sbin:/sbin:/proc/boot
export PATH
SD=$(cd "$(dirname "$0")" && pwd)          # .../init
D=$SD/../data
LOG=$SD/../install.log

APP=$(ls -d /apps/sys.weather.* 2>/dev/null | sed -n '1p')
if [ -z "$APP" ]; then
    echo "$(date) no stock Weather app found under /apps" >> "$LOG"
    exit 0
fi

# Skip when the replacement is already in place and the branding is applied.
lib_installed() {
    [ -f "$APP/native/lib/libweatherlib.so.1" ] || return 1
    a=$(wc -c < "$D/libweatherlib.so.1" 2>/dev/null)
    b=$(wc -c < "$APP/native/lib/libweatherlib.so.1" 2>/dev/null)
    [ "$a" = "$b" ]
}
qml_patched() {
    grep -q "Open-Meteo.com" "$APP/native/assets/Components/LocationDropDown.qml" 2>/dev/null &&
    grep -q "Open-Meteo.com" "$APP/native/assets/Components/WeatherProviderLink.qml" 2>/dev/null
}
if lib_installed && qml_patched; then
    exit 0
fi

echo "$(date) installing into $APP" >> "$LOG"

if [ ! -d "$APP/native/lib" ]; then
    mkdir -p "$APP/native/lib"
    chown apps:10098 "$APP/native/lib"
    chmod 750 "$APP/native/lib"
fi
cp -f "$D/libweatherlib.so.1" "$APP/native/lib/libweatherlib.so.1"
chown apps:10098 "$APP/native/lib/libweatherlib.so.1"
chmod 755 "$APP/native/lib/libweatherlib.so.1"

cp -f "$D/LocationDropDown.qml" "$APP/native/assets/Components/LocationDropDown.qml"
cp -f "$D/WeatherProviderLink.qml" "$APP/native/assets/Components/WeatherProviderLink.qml"
chown apps:10098 "$APP/native/assets/Components/LocationDropDown.qml" "$APP/native/assets/Components/WeatherProviderLink.qml"
chmod 640 "$APP/native/assets/Components/LocationDropDown.qml" "$APP/native/assets/Components/WeatherProviderLink.qml"

# Drop the cached AccuWeather payload and restart the app so the new
# library is loaded.
PKG=$(basename "$APP")
rm -f "/accounts/1000/appdata/$PKG/data/cache.json"
pid=$(slog2info 2>/dev/null | sed -n 's/.*WeatherApp\.\([0-9]*\).*/\1/p' | tail -n 1)
if [ -n "$pid" ]; then
    slay -9 -f "$pid" 2>/dev/null || true
fi
echo "$(date) done" >> "$LOG"
exit 0