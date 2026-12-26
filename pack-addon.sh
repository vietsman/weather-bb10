#!/bin/sh
# Assemble the AutoRoot v4 addon zip that installs the weather patch on a
# rooted device (AutoRoot v4 or newer) with:
#
#     /var/rootdata/installer /path/to/weather-bb10-addon-v<version>.zip
#
# The zip is only the installation vehicle: the installer unpacks it under
# /var/addons/weather-bb10 and runs init/start.sh, which copies the payload
# into the stock Weather app's native directories in place.  The app never
# loads from the addon directory.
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
grep -v '^version-' "$ROOT/addon/init/trusted" > "$STAGE/init/trusted" 2>/dev/null || true
echo "version-$VERSION" >> "$STAGE/init/trusted"

ZIP="$ROOT/dist/weather-bb10-addon-v$VERSION.zip"
rm -f "$ZIP"
# zip -r only adds to an existing archive: start fresh so removed files do not linger.
(cd "$STAGE" && zip -r -q "$ZIP" ./*)
rm -rf "$STAGE"
echo "packed $ZIP"