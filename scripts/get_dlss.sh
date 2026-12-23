#!/bin/bash
# Descarga el DLSS SDK oficial de NVIDIA (github.com/NVIDIA/DLSS) en third_party/DLSS.
# No va en el repositorio: ocupa ~1.4 GB y tiene su propia licencia (third_party/DLSS/LICENSE.txt).
set -e
cd "$(dirname "$0")/.."
if [ -d third_party/DLSS/include ]; then
    echo "El DLSS SDK ya está en third_party/DLSS"
    exit 0
fi
mkdir -p third_party
git clone --depth 1 https://github.com/NVIDIA/DLSS.git third_party/DLSS
echo "Listo: third_party/DLSS"
