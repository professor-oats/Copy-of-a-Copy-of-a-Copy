#!/bin/sh
# Runs every built-in preset on every picture you name:
#   ./try-presets.sh photo1.jpg photo2.jpg ...
# Results go to ./preset-tests, one folder per picture.
dir=$(dirname "$0")
[ $# -gt 0 ] || { echo "Usage: $0 PICTURE..."; exit 1; }
[ -x "$dir/glitchbench" ] || { echo "Build glitchbench first (run make)"; exit 1; }
ok=0; bad=0
for f in "$@"; do
    name=$(basename "$f"); out="preset-tests/${name%.*}"
    mkdir -p "$out"
    "$dir/glitchbench" --presets > "$out/.list"
    while IFS= read -r p; do
        if "$dir/glitchbench" --batch "$f" "$out/$p.png" "$p"; then ok=$((ok + 1)); else echo "FAILED: $name, $p"; bad=$((bad + 1)); fi
    done < "$out/.list"
    rm -f "$out/.list"
    echo "$name done"
done
echo "$ok made, $bad failed. See preset-tests/"
