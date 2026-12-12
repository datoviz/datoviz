# Datoviz third-party notices

The packaging manifest [`THIRD_PARTY_LICENSES.txt`](THIRD_PARTY_LICENSES.txt) lists the license texts copied into Datoviz C/C++ installs and Python wheels. Package license directories preserve each source-root-relative path.

The inventory covers vendored libraries, embedded fonts and provider libraries copied into wheels. Public Vulkan, Volk and VMA headers also retain their upstream notices in the installed headers. A library copied from a package manager becomes part of the distributed wheel and needs its own notice coverage.

[`RUNTIME_LICENSES.json`](RUNTIME_LICENSES.json) maps every known native component to license or notice files, records their SHA256 hashes and identifies the source of each text. It includes the glslang, SPIRV-Tools and SPIRV-Headers authorities needed for the shader compiler, including Windows builds where shaderc is linked statically. The final-wheel audit rejects missing, changed or unmapped authority payloads.

The formula engine in `src/scene/text/math/` is a C port of the Matplotlib 3.11.2 mathtext parser, symbol tables and box layout. [`MATPLOTLIB-LICENSE.txt`](MATPLOTLIB-LICENSE.txt) holds the Matplotlib License text, its copyright notices and the summary of changes that the license requires. The ported source files carry `SPDX-License-Identifier: MIT AND matplotlib-2.0`.

These checks establish file coverage. The release owner still reviews the applicable distribution terms and source availability. FreeType offers alternative licenses; its FreeType License text is included. Graphite2's LGPL text and alternative-license notice are included. Its source-access instructions are in `runtime/GRAPHITE2-SOURCE.txt`; the release source packet retains the matching provider source, patches and recipe. Review the final source-access arrangement before publication. The Microsoft runtime notice identifies proprietary DLLs whose redistribution depends on the applicable Visual Studio terms; Datoviz's MIT license does not apply to them. Provider or dependency updates require another notice review.

The browser WASM module is not a wheel payload. With `DVZ_WITH_ZLIB` on (the default), it statically links zlib 1.3.1 from the Emscripten port. zlib uses the zlib license, and [`runtime/zlib-vcpkg.txt`](runtime/zlib-vcpkg.txt) holds the same license text. Ship that text with any published browser module.

Validate the source inventory before packaging:

```sh
python3 tools/check_third_party_notices.py
```

Audit the exact repaired wheels before selecting release artifacts:

```sh
python3 tools/release_wheels/audit_wheel.py --wheel-dir <final-wheels> --output-dir <audit-report> --require-matrix
```
