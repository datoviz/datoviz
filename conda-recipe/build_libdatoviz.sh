#!/usr/bin/env bash
set -euxo pipefail

shaderc_runtime="libshaderc${SHLIB_EXT}"
if [[ "$(uname)" == Darwin ]]; then
    shaderc_runtime="@rpath/$shaderc_runtime"
fi

cmake -S "$SRC_DIR" -B build-conda -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DPython3_EXECUTABLE="$BUILD_PREFIX/bin/python" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DDVZ_BUILD_TESTING=OFF \
    -DDVZ_BUILD_EXAMPLES=OFF \
    -DDVZ_INSTALL=ON \
    -DDVZ_VENDORED_DEPS=OFF \
    -DDVZ_CGLM_SOURCE=SYSTEM \
    -DDVZ_KVAZAAR_SOURCE=OFF \
    -DDVZ_ENABLE_CUDA=OFF \
    -DDVZ_ENABLE_SHADERC=ON \
    -DDVZ_SHADERC_RUNTIME_LIBRARY="$shaderc_runtime" \
    -DDVZ_ENABLE_QT_BRIDGE=OFF

cmake --build build-conda --target install

if [[ "$(uname)" == Darwin ]]; then
    mkdir -p "$PREFIX/etc/conda/activate.d" "$PREFIX/etc/conda/deactivate.d"
    install -m644 "$RECIPE_DIR/activate_macos_runtime.sh" "$PREFIX/etc/conda/activate.d/datoviz-macos-runtime.sh"
    install -m644 "$RECIPE_DIR/deactivate_macos_runtime.sh" "$PREFIX/etc/conda/deactivate.d/datoviz-macos-runtime.sh"
fi
