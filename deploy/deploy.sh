#!/usr/bin/env bash
# Upload the editor to the contabogit VPS (84.46.241.200). Run from anywhere,
# in Git Bash on Windows.
#
# The app is static files with no backend: Caddy on the server serves /opt/NAME
# as SITE. This is the last step of tools\publish.ps1, which first gives the
# app its next version number and builds it, without the test hooks, into
# build\publish.
set -euo pipefail

NAME=rustpad
SITE=rustpad.myrust.app
SERVER=contabogit                # alias from ~/.ssh/config (root, port 22022)
DIR=/opt/$NAME
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$REPO_ROOT/build/publish"
STAGE="$BUILD/site"

if ! grep -q '^EDITOR_TEST_HOOKS:BOOL=OFF' "$BUILD/CMakeCache.txt" 2>/dev/null; then
  echo "No build without test hooks in $BUILD. tools\\publish.ps1 makes one." >&2
  exit 1
fi

# Every published build has its own version number (the ? menu shows it).
VERSION="$(sed -n '/^version = /{s/^version = "\(.*\)".*/\1/p;q;}' "$REPO_ROOT/rust/editor_core/Cargo.toml")"
if [ -z "$VERSION" ] || ! grep -q -a -F "Version $VERSION" "$BUILD/editor.wasm"; then
  echo "The build in $BUILD is not version $VERSION; build it again." >&2
  exit 1
fi
if [ "$(ssh "$SERVER" "cat $DIR/version.txt 2>/dev/null" | tr -d '\r\n')" = "$VERSION" ]; then
  echo "Version $VERSION is online already. tools\\publish.ps1 gives a build the next number." >&2
  exit 1
fi

echo "==> stage $STAGE (version $VERSION)"
rm -rf "$STAGE"
mkdir -p "$STAGE"
# Qt names its loading page after the build target ("editor"); the published
# page carries the app's name.
sed -e 's#<title>editor</title>#<title>RustPad++</title>#' \
    -e 's#<strong>Qt for WebAssembly: editor</strong>#<strong>RustPad++</strong>#' \
    "$BUILD/editor.html" > "$STAGE/index.html"
if [ "$(grep -c 'RustPad++' "$STAGE/index.html")" != 2 ]; then
  echo "Qt's page template has changed; adjust the two replacements in $0" >&2
  exit 1
fi
cp "$BUILD/editor.js" "$BUILD/editor.wasm" "$BUILD/qtloader.js" "$BUILD/qtlogo.svg" "$STAGE/"
echo "$VERSION" > "$STAGE/version.txt"
# Caddy hands out the compressed copies (file_server "precompressed"), so the
# 19 MB of WebAssembly reach the browser as about 5 MB.
for file in editor.wasm editor.js qtloader.js; do
  brotli -q 11 -k -f "$STAGE/$file"
  gzip -9 -k -f "$STAGE/$file"
done

echo "==> upload to $SERVER:$DIR"
# Into a new folder that then takes the old one's place, so the site never
# serves half of a build.
ssh "$SERVER" "rm -rf $DIR.new && mkdir -p $DIR.new"
tar -C "$STAGE" --owner=0 --group=0 -cf - . | ssh "$SERVER" "tar -C $DIR.new -xf - \
  && chmod -R a+rX $DIR.new \
  && rm -rf $DIR.old \
  && { [ ! -d $DIR ] || mv $DIR $DIR.old; } \
  && mv $DIR.new $DIR \
  && rm -rf $DIR.old"

echo "==> check"
ssh "$SERVER" "ls -l $DIR"
echo "public check: curl -s https://$SITE/version.txt"
