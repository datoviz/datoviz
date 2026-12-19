---
date: 2026-12-06
slug: datoviz-v0-4-rc2
categories:
  - Releases
---

# Datoviz v0.4 RC2: fixing interactive windows on macOS

RC2 was released on 19 July 2026 to fix a problem with the RC1 macOS wheels. RC4 is now the current release candidate; see the [current installation guide](../../start/install.md).

With RC1, importing Datoviz and rendering offscreen could work while opening an interactive window failed. Datoviz and its windowing library could load Vulkan differently. RC2 made them use the same packaged Vulkan loader.

The fix passed interactive testing on Apple Silicon, including resizing, pan, zoom, picking and reopening windows. RC2 otherwise kept RC1's API and feature scope.

See the [RC2 release notes](../../releases/v0.4.0rc2.md) for details. For a new installation, use the [current installation guide](../../start/install.md).
