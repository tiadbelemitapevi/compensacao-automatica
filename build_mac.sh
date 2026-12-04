#!/bin/bash
# Compila o Compensação Automática no Mac, instala em ~/Library/Audio/Plug-Ins/Components
# e valida com o auval da Apple. Rode de dentro da pasta compensacao-automatica:
#   bash build_mac.sh
set -euo pipefail

cd "$(dirname "$0")"
HERE="$(pwd)"
JUCE_DIR="${JUCE_DIR:-$HERE/../JUCE}"
JUCE_TAG="8.0.4"

echo "== Conferindo ferramentas"
if ! xcode-select -p >/dev/null 2>&1; then
    echo "Faltam as Command Line Tools da Apple. Rode: xcode-select --install"
    exit 1
fi
if ! command -v cmake >/dev/null 2>&1; then
    echo "Falta o CMake (https://cmake.org/download ou 'brew install cmake')."
    exit 1
fi
command -v git >/dev/null 2>&1 || { echo "Falta o git (vem com as Command Line Tools)."; exit 1; }

if [ ! -f "$JUCE_DIR/CMakeLists.txt" ]; then
    echo "== Baixando o JUCE $JUCE_TAG para $JUCE_DIR"
    git clone --depth 1 --branch "$JUCE_TAG" https://github.com/juce-framework/JUCE.git "$JUCE_DIR"
fi
python3 ci/patch_juce.py "$JUCE_DIR"

echo "== Teste do núcleo"
clang++ -std=c++17 -O2 -pthread -o /tmp/ca_test_core tests/test_core.cpp
/tmp/ca_test_core | tail -1

echo "== Compilando (Universal: Apple Silicon + Intel)"
cmake -B build-mac -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR="$JUCE_DIR" >/dev/null
cmake --build build-mac --config Release -j "$(sysctl -n hw.ncpu)"

COMPONENT="$(find build-mac -name 'Compensacao Automatica.component' -type d | head -1)"
[ -n "$COMPONENT" ] || { echo "Não achei o Compensacao Automatica.component"; exit 1; }

echo "== Instalando"
DEST="$HOME/Library/Audio/Plug-Ins/Components"
mkdir -p "$DEST"
rm -rf "$DEST/Compensacao Automatica.component"
cp -R "$COMPONENT" "$DEST/"
codesign --force --deep -s - "$DEST/Compensacao Automatica.component" >/dev/null 2>&1 || true
killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true
sleep 2

echo "== Validando com auval"
if auval -v aufx Kcmp Knth > /tmp/ca_auval.log 2>&1; then
    echo "auval: PASSOU"
else
    echo "auval: FALHOU (detalhes em /tmp/ca_auval.log)"
    tail -30 /tmp/ca_auval.log
    exit 1
fi

lipo -info "$DEST/Compensacao Automatica.component/Contents/MacOS/Compensacao Automatica" || true
echo "Pronto: $DEST/Compensacao Automatica.component"
