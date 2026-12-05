#!/usr/bin/env bash
# Publish the editor to the contabogit VPS (84.46.241.200). Run from anywhere,
# in Git Bash on Windows.
#
# The app is static files with no backend: Caddy on the server serves /opt/NAME
# as SITE. Build it first, without the test hooks and into its own folder:
#   tools\build-wasm.ps1 -NoTestHooks -BuildDir build\publish
set -euo pipefail

NAME=rustpad
SITE=rustpad.myrust.app
SERVER=contabogit                # alias from ~/.ssh/config (root, port 22022)
DIR=/opt/$NAME
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$REPO_ROOT/build/publish"
STAGE="$BUILD/site"

if ! grep -q '^EDITOR_TEST_HOOKS:BOOL=OFF' "$BUILD/CMakeCache.txt" 2>/dev/null; then
  echo "No build without test hooks in $BUILD. Build it first:" >&2
  echo "  tools\\build-wasm.ps1 -NoTestHooks -BuildDir build\\publish" >&2
  exit 1
fi

echo "==> stage $STAGE"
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
echo "public check: curl -sI -H 'Accept-Encoding: br' https://$SITE/editor.wasm | head -8"
