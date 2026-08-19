#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SOURCE=${SOURCE:-"$ROOT/youtube-video.sent.txt"}
OUT="$ROOT/video/stills"
TOOLS_DIR="$ROOT/video/.tools"
LOCAL_SENT="$TOOLS_DIR/sent/bin/sent"
LOCAL_XVFB="$TOOLS_DIR/bin/Xvfb"
SENT_THEME_MARKER="$TOOLS_DIR/sent/.white-on-black-v1"
SENT_BIN=${SENT_BIN:-"$LOCAL_SENT"}
XVFB_BIN=${XVFB_BIN:-"$LOCAL_XVFB"}
DISPLAY_NUM=${DISPLAY_NUM:-localhost:93}

setup() {
    command -v pacman >/dev/null 2>&1 || {
        echo "Automatic setup currently supports Arch Linux/pacman only." >&2
        echo "Install Xvfb, xdotool, ImageMagick, git, make, a C compiler, libXft and libXinerama, then rerun." >&2
        exit 1
    }

    mkdir -p "$TOOLS_DIR/bin"
    if command -v Xvfb >/dev/null 2>&1; then
        ln -sf "$(command -v Xvfb)" "$LOCAL_XVFB"
    else
        command -v curl >/dev/null 2>&1 || { echo "curl is required for rootless Xvfb setup." >&2; exit 1; }
        command -v bsdtar >/dev/null 2>&1 || { echo "bsdtar is required for rootless Xvfb setup." >&2; exit 1; }
        package_url=$(pacman -Sp --print-format '%l' xorg-server-xvfb | head -n 1)
        package_file="$TOOLS_DIR/${package_url##*/}"
        curl -fL "$package_url" -o "$package_file"
        rm -rf "$TOOLS_DIR/xvfb-root"
        mkdir -p "$TOOLS_DIR/xvfb-root"
        bsdtar -xf "$package_file" -C "$TOOLS_DIR/xvfb-root"
        ln -sf "$TOOLS_DIR/xvfb-root/usr/bin/Xvfb" "$LOCAL_XVFB"
    fi

    for package_command in xdotool import montage identify git make cc pkg-config; do
        command -v "$package_command" >/dev/null 2>&1 || {
            echo "$package_command is required; install the corresponding Arch package and rerun." >&2
            exit 1
        }
    done
    pkg-config --exists xft xinerama fontconfig || {
        echo "libXft, libXinerama and fontconfig development files are required." >&2
        exit 1
    }

    if [ ! -d "$TOOLS_DIR/sent-src/.git" ]; then
        git clone https://git.suckless.org/sent "$TOOLS_DIR/sent-src"
    else
        git -C "$TOOLS_DIR/sent-src" pull --ff-only
    fi
    for sent_config in "$TOOLS_DIR/sent-src/config.def.h" "$TOOLS_DIR/sent-src/config.h"; do
        [ ! -f "$sent_config" ] || sed -i \
            -e 's/"#000000", \/\* foreground color \*\//"#FFFFFF", \/\* foreground color \*\//' \
            -e 's/"#FFFFFF", \/\* background color \*\//"#000000", \/\* background color \*\//' \
            "$sent_config"
    done
    make -C "$TOOLS_DIR/sent-src" clean
    make -C "$TOOLS_DIR/sent-src" install PREFIX="$TOOLS_DIR/sent"
    : >"$SENT_THEME_MARKER"
}

if [ "${1:-}" = "--setup" ]; then
    setup
    shift
fi

if [ ! -x "$SENT_BIN" ]; then
    if command -v sent >/dev/null 2>&1; then
        SENT_BIN=$(command -v sent)
    else
        echo "sent is missing; run $0 --setup" >&2
        exit 1
    fi
fi
if [ "$SENT_BIN" = "$LOCAL_SENT" ] && [ ! -f "$SENT_THEME_MARKER" ]; then
    echo "The local sent binary needs the white-on-black theme; run $0 --setup" >&2
    exit 1
fi
if ! command -v "$XVFB_BIN" >/dev/null 2>&1; then
    echo "Xvfb is missing; run $0 --setup" >&2
    exit 1
fi
for command_name in xdotool import montage identify sha256sum python3; do
    command -v "$command_name" >/dev/null 2>&1 || {
        echo "$command_name is missing; run $0 --setup" >&2
        exit 1
    }
done

mkdir -p "$OUT"
find "$OUT" -maxdepth 1 -type f \( -name '[0-9][0-9][0-9].png' -o -name 'manifest.csv' -o -name 'contact-sheet.png' \) -delete

python3 - "$SOURCE" "$OUT/manifest.csv" <<'PY'
import csv, pathlib, sys

source, output = map(pathlib.Path, sys.argv[1:])
paragraphs = source.read_text(encoding="utf-8").split("\n\n")
slides, pending = [], []
for paragraph in paragraphs:
    lines = paragraph.splitlines()
    text = [line for line in lines if not line.startswith("#")]
    notes = [line[1:].lstrip() for line in lines if line.startswith("#")]
    if not text:
        pending.extend(notes)
        continue
    slides.append(("\n".join(text), " ".join(pending + notes)))
    pending = []
with output.open("w", newline="", encoding="utf-8") as stream:
    writer = csv.writer(stream)
    writer.writerow(("slide", "filename", "text", "narration"))
    for number, (text, narration) in enumerate(slides, 1):
        writer.writerow((number, f"{number:03}.png", text, narration))
PY

SLIDES=$(python3 -c 'import csv,sys; print(sum(1 for _ in csv.DictReader(open(sys.argv[1]))))' "$OUT/manifest.csv")
export DISPLAY=$DISPLAY_NUM
"$XVFB_BIN" :${DISPLAY##*:} -screen 0 1920x1080x24 -nolisten unix -nolisten local -listen tcp -ac >/tmp/render-stills-xvfb.log 2>&1 &
XVFB_PID=$!
SENT_PID=
cleanup() {
    [ -z "$SENT_PID" ] || kill "$SENT_PID" 2>/dev/null || true
    kill "$XVFB_PID" 2>/dev/null || true
}
trap cleanup EXIT INT TERM
sleep 0.5

"$SENT_BIN" "$SOURCE" >/tmp/render-stills-sent.log 2>&1 &
SENT_PID=$!
WINDOW=$(xdotool search --sync --onlyvisible --class presenter | head -n 1)
sleep 0.5

i=1
while [ "$i" -le "$SLIDES" ]; do
    file=$(printf '%s/%03d.png' "$OUT" "$i")
    import -window "$WINDOW" "$file"
    if [ "$i" -lt "$SLIDES" ]; then
        xdotool key --window "$WINDOW" Right 2>/dev/null
        sleep 0.2
    fi
    i=$((i + 1))
done

montage "$OUT"/[0-9][0-9][0-9].png -thumbnail 320x180 -set label '%t' \
    -tile 5x -geometry +8+22 -background black -fill white "$OUT/contact-sheet.png"

count=$(find "$OUT" -maxdepth 1 -type f -name '[0-9][0-9][0-9].png' | wc -l)
[ "$count" -eq "$SLIDES" ]
i=1
previous=
while [ "$i" -le "$SLIDES" ]; do
    file=$(printf '%s/%03d.png' "$OUT" "$i")
    dimensions=$(identify -format '%wx%h' "$file")
    [ "$dimensions" = 1920x1080 ]
    hash=$(sha256sum "$file" | cut -d ' ' -f 1)
    if [ "$hash" = "$previous" ]; then
        echo "warning: slides $((i - 1)) and $i are identical" >&2
    fi
    previous=$hash
    i=$((i + 1))
done
echo "Rendered and validated $SLIDES slides in $OUT"
