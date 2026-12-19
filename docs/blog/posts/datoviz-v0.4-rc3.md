---
date: 2026-12-06
pin: true
slug: datoviz-v0-4-rc3
categories:
  - Releases
---

# Datoviz v0.4 RC3: a Vulkan course and rendering updates

!!! note "A newer candidate is available"

    [RC4 was published on 19 December 2026](../../releases/v0.4.0rc4.md). Use the [current installation guide](../../start/install.md); this post records RC3.

Datoviz v0.4 RC3 is now available for Python and C on Linux, macOS and Windows.

The biggest addition is [Modern GPU Graphics in Vulkan](../../gpu-graphics/index.md), a course with 16 runnable C programs. It starts with a window and a triangle, then builds up to a textured, lit mesh with mouse controls. The programs build against the installed RC3 package, including its headers and libraries.

<!-- more -->

RC3 also adds shared panel lighting and a new ambient-occlusion implementation for native 3D rendering. It improves resizing, pointer and keyboard input, and mesh data updates. The [lighting example](../../examples/features/lighting.md) shows some of the available controls.

The release passed clean-install checks across all six wheel targets and interactive review on Linux, macOS and Windows.

Thanks to [T-Dynamos](https://github.com/T-Dynamos), we also have a [real-device Android test](https://github.com/datoviz/datoviz/issues/166#issuecomment-7452157322) of the exact RC3 source. Their test covers runtime shader compilation, font-atlas generation and offscreen rendering. Android and browser WebGPU support remain experimental.

Install or upgrade:

```sh
python -m pip install --upgrade --pre datoviz==0.4.0rc3
```

RC3 is still a release candidate, and the API may change before v0.4.0 final. Start with the [quickstart](../../start/quickstart.md), browse the [examples](../../examples/index.md), or read the [full RC3 release notes](../../releases/v0.4.0rc3.md).

Please [report problems](https://github.com/datoviz/datoviz/issues), including your operating system, GPU and a small reproducer.
