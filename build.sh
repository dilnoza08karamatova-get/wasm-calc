#!/usr/bin/env bash
# build.sh — calc.cpp + shell.html -> calculator.html (bitta fayl, Wasm ichiga joylangan)
set -euo pipefail

cd "$(dirname "$0")"

# em++ PATH'da bo'lmasa, emsdk'ni topib faollashtiramiz.
if ! command -v em++ >/dev/null 2>&1; then
  env_sh=""
  for dir in "${EMSDK:-}" "$HOME/emsdk"; do
    if [ -n "$dir" ] && [ -f "$dir/emsdk_env.sh" ]; then env_sh="$dir/emsdk_env.sh"; break; fi
  done
  if [ -z "$env_sh" ]; then
    env_sh=$(find "$HOME" -maxdepth 3 -name emsdk_env.sh -path '*emsdk*' 2>/dev/null | head -n 1 || true)
  fi
  if [ -n "$env_sh" ]; then
    set +u                        # emsdk_env.sh e'lon qilinmagan o'zgaruvchilarni ishlatadi
    # shellcheck disable=SC1090
    source "$env_sh" >/dev/null 2>&1
    set -u
  fi
fi

if ! command -v em++ >/dev/null 2>&1; then
  echo "Xato: em++ topilmadi. emsdk'ni o'rnating (README.md, 'emsdk o'rnatish' bo'limi)." >&2
  exit 1
fi

echo "Emscripten: $(em++ --version 2>/dev/null | head -n 1)"

em++ calc.cpp -O2 -std=c++17 -fexceptions \
  -sSINGLE_FILE=1 \
  -sEXPORTED_FUNCTIONS=_evaluate \
  -sEXPORTED_RUNTIME_METHODS=cwrap \
  -sFILESYSTEM=0 \
  -sENVIRONMENT=web \
  -sMINIFY_HTML=0 \
  --shell-file shell.html \
  -o calculator.html

size=$(wc -c < calculator.html)
echo "Tayyor: calculator.html — $size bayt (~$(( (size + 1023) / 1024 )) KB)"
