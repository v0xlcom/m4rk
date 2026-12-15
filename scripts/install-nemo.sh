#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC_BIN="${1:-$ROOT/build/m4rk}"
DEST_BIN="$HOME/.local/bin/m4rk"
REAL_BIN="$HOME/.local/lib/m4rk/m4rk"
LAUNCHER="$ROOT/scripts/m4rk-launch.sh"
DESKTOP_DIR="$HOME/.local/share/applications"
DESKTOP_FILE="$DESKTOP_DIR/m4rk.desktop"

if [[ ! -x "$SRC_BIN" ]]; then
  echo "m4rk binary not found or not executable: $SRC_BIN" >&2
  echo "Build first: meson compile -C $ROOT/build" >&2
  exit 1
fi

if [[ ! -x "$LAUNCHER" ]]; then
  echo "Launcher missing: $LAUNCHER" >&2
  exit 1
fi

mkdir -p "$(dirname "$DEST_BIN")" "$(dirname "$REAL_BIN")" "$DESKTOP_DIR"
install -m 755 "$SRC_BIN" "$REAL_BIN"
install -m 755 "$LAUNCHER" "$DEST_BIN"

cat >"$DESKTOP_FILE" <<EOF
[Desktop Entry]
Type=Application
Name=m4rk
GenericName=Markdown editor
Comment=Read and edit Markdown with sticky table headers
Exec=$DEST_BIN %f
Terminal=false
Categories=Office;TextEditor;
MimeType=text/markdown;text/x-markdown;text/x-web-markdown;
StartupNotify=true
EOF

if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database "$DESKTOP_DIR"
fi

xdg-mime default m4rk.desktop text/markdown text/x-markdown text/x-web-markdown

echo "Installed $REAL_BIN (binary)"
echo "Installed $DEST_BIN (launcher + log terminal)"
echo "Log file: ${XDG_DATA_HOME:-$HOME/.local/share}/m4rk/m4rk.log"
echo "Skip log terminal: M4RK_NO_LOG_TERM=1 $DEST_BIN"
echo "Wrote $DESKTOP_FILE"
echo "Default handler: $(xdg-mime query default text/markdown)"
echo "Restart Nemo (or log out/in) if Open With does not update immediately."
