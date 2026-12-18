#!/bin/sh
set -e

REPO="https://github.com/qetryz-q/qotro.git"
if [ -d "$HOME/qotro/.git" ]; then
    DIR="$HOME/qotro"
else
    DIR="$HOME/.qotro"
fi

if [ -n "$PREFIX" ] && [ -d "$PREFIX/bin" ]; then
    BINDIR="$PREFIX/bin"
elif [ -w "/usr/local/bin" ]; then
    BINDIR="/usr/local/bin"
else
    BINDIR="$HOME/.local/bin"
    mkdir -p "$BINDIR"
fi

if command -v clang >/dev/null 2>&1; then
    CC=clang
elif command -v gcc >/dev/null 2>&1; then
    CC=gcc
else
    echo "Ошибка: требуется clang или gcc" >&2
    exit 1
fi

if [ -d "$DIR/.git" ]; then
    echo "Обновляю $DIR..."
    git -C "$DIR" pull --ff-only
else
    echo "Клонирую $REPO в $DIR..."
    git clone --depth 1 "$REPO" "$DIR"
fi

echo "Собираю Q'otro ($CC)..."
$CC -O3 -march=native -Wall -Wextra "$DIR/src/qotro.c" -o "$DIR/qotro"
install -m 755 "$DIR/qotro" "$BINDIR/qotro"

cat > "$BINDIR/qotro-studio" <<SH
#!/bin/sh
exec python3 "$DIR/studio/server.py" "\$@"
SH
chmod +x "$BINDIR/qotro-studio"

echo "Готово! Установлено в $BINDIR/qotro"
"$BINDIR/qotro" --version
case ":$PATH:" in
    *":$BINDIR:"*) ;;
    *) echo "Добавь в PATH: export PATH=\"$BINDIR:\$PATH\"" ;;
esac
