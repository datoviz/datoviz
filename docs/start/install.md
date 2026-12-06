# Install

These instructions target Datoviz v0.4.0rc3, the latest published release candidate on PyPI and GitHub. Native windows and offscreen rendering require a Vulkan-capable GPU, driver, and runtime.

See the [v0.4.0rc3 release notes](../releases/v0.4.0rc3.md) for the package, validation scope, and known limitations. See [platform support](../reference/platform-support.md) for supported systems and current limitations.


## Install the Python package

Create an isolated environment, then install the exact version from PyPI.

=== "macOS / Linux"

    ```sh
    python -m venv .venv
    source .venv/bin/activate
    python -m pip install --upgrade pip
    python -m pip install --pre datoviz==0.4.0rc3
    ```

=== "Windows PowerShell"

    ```powershell
    py -m venv .venv
    .\.venv\Scripts\Activate.ps1
    py -m pip install --upgrade pip
    py -m pip install --pre datoviz==0.4.0rc3
    ```


## Verify the installation

Run this command in the active environment:

```sh
python -c "import datoviz as dvz; print('datoviz import ok')"
```

Continue with the [Python Quickstart](quickstart.md) to open an interactive window and render your first scene.


## Use Datoviz from C or C++

For C or C++ development, install the Python package above or [build Datoviz from source](build-from-source.md), then follow the [C/C++ integration guide](../how-to/c-integration.md). An installed Datoviz package exposes the native library, public headers, runtime assets, and this CMake target:

```cmake
find_package(datoviz CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE datoviz::datoviz)
```

This fragment assumes an existing CMake project. The integration guide contains complete setup and verification instructions.


## Other installation paths

Use [Build from source](build-from-source.md) when you need the current `main` code, want to contribute to Datoviz, or do not have a suitable published package. To inspect browser support without installing native Datoviz, open a `webgpu-live` route from [Examples](../examples/index.md). Browser support is an experimental [WebGPU subset](../reference/webgpu-subset.md).

For PyQt hosting, see [Embed in Qt](../how-to/embed-in-qt.md#development-conda-provider). RC3 wheels require a separately built native bridge; the `datoviz[qt]` extra supplies PyQt6 only. The guide also covers the validated development conda provider from an indexed local channel. Official Datoviz provider packages are not yet published; the default provider is planned for RC4.
