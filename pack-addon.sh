#!/bin/sh
# Assemble the single release zip: an AutoRoot v4 addon package that doubles
# as the computer-side SSH installer bundle.
#
# On the phone (AutoRoot v4 or newer):
#
#     /var/rootdata/installer /path/to/weather-bb10-v<version>.zip
#
# From a computer (unzip first):
#
#     ./install.sh root@<phone-ip>
#
# The zip is only the installation vehicle: the installer unpacks it under
# /var/addons/weather-bb10 and runs init/start.sh, which copies the payload
# into the stock Weather app's native directories in place.  The app never
# loads from the addon directory.
#
# The SSH extras (install.sh, INSTALL.md, SHA256SUMS) sit inert next to the
# addon files; install.sh reads the library from data/libweatherlib.so.1.
#
# Usage: ./pack-addon.sh <version> [path/to/libweatherlib.so.1]
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
VERSION=${1:-}
LIB=${2:-$ROOT/replacement/libweatherlib.so.1}

[ -n "$VERSION" ] || { echo "usage: $0 <version> [lib-path]" >&2; exit 2; }
[ -f "$LIB" ] || { echo "error: $LIB not found (run ./build.sh)" >&2; exit 1; }

STAGE="$ROOT/dist/addon-staging"
rm -rf "$STAGE"
mkdir -p "$STAGE/data" "$STAGE/init"

grep -v '^Package-Version:' "$ROOT/addon/MANIFEST" > "$STAGE/MANIFEST"
echo "Package-Version: $VERSION" >> "$STAGE/MANIFEST"

cp "$ROOT/addon/data/LocationDropDown.qml" "$ROOT/addon/data/WeatherProviderLink.qml" \
   "$ROOT/addon/data/perms" "$STAGE/data/"
cp "$LIB" "$STAGE/data/libweatherlib.so.1"

cp "$ROOT/addon/init/start.sh" "$ROOT/addon/init/perms" "$STAGE/init/"
chmod 755 "$STAGE/init/start.sh"

# The installer prints each trusted path, so listing the version marker puts
# the version on the install screen (bb10-volte pattern).
rm -f "$STAGE/init"/version-*
touch "$STAGE/init/version-$VERSION"
grep -v '^version-' "$ROOT/addon/init/trusted" 2>/dev/null > "$STAGE/init/trusted" || true
echo "version-$VERSION" >> "$STAGE/init/trusted"

# SSH bundle extras, inert to the addon installer.
cp "$ROOT/install.sh" "$ROOT/INSTALL.md" "$STAGE/"
chmod 755 "$STAGE/install.sh"

cd "$STAGE"
if command -v sha256sum >/dev/null 2>&1; then
    sha256sum data/libweatherlib.so.1 data/LocationDropDown.qml \
        data/WeatherProviderLink.qml init/start.sh install.sh INSTALL.md \
        > SHA256SUMS
else
    shasum -a 256 data/libweatherlib.so.1 data/LocationDropDown.qml \
        data/WeatherProviderLink.qml init/start.sh install.sh INSTALL.md \
        > SHA256SUMS
fi

ZIP="$ROOT/dist/weather-bb10-v$VERSION.zip"
rm -f "$ZIP"
# zip -r only adds to an existing archive: start fresh so removed files do not linger.
(cd "$STAGE" && zip -r -q "$ZIP" ./*)
rm -rf "$STAGE"
echo "packed $ZIP"