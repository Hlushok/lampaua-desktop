# Third-Party Components

LampaUa Desktop 2.x is distributed under GPL-3.0-or-later. Retain all original
copyright and license notices. This is an unofficial fork, not an official
release of Lampa, Electron or mpv.

## Application Sources

- Base desktop client: https://github.com/Kolovatoff/lampa-desktop
- LampaUa modifications: https://github.com/Hlushok/lampaua-desktop
- Codec-runtime integration donor: https://github.com/ARST113/lampa-desktop
- MPV integration: https://github.com/yscoder/electron-mpv-video,
  commit 4944079b4133715848ea3c3bdaf99742b8c68406, MIT. Its license and
  LampaUa patch provenance are included under src/mpv-runtime.

## Windows x64 Runtime

- Official Electron 45.8.3: https://github.com/electron/electron,
  tag v45.8.3. Electron/Chromium license files remain in the package.
  AC3/EAC3 playback uses the bundled libmpv rather than a custom Electron build.
- libmpv: own baseline-CPU x64 D3D11 build, SDK lampaua-libmpv-x64-sdk.7z.
- Build recipes: https://github.com/shinchiro/mpv-winbuild-cmake,
  commit 75033c1e5b207aee88d0c44a5839331ba64dfb5d.
- mpv source: https://github.com/mpv-player/mpv,
  commit 26d96d4092fd89037b14eb8cf6d873bda23e0a05.
  This revision includes the upstream-native D3D11 render API without a
  backport patch. Its effective-source receipt is preserved in the
  corresponding-source archive.
- FFmpeg source: https://github.com/FFmpeg/FFmpeg,
  commit 76128e4db03178ad74f1283062d0c6c6923a22fc.

The selected libmpv contains GPL components and FFmpeg configured with
--enable-gpl and --enable-version3. Do not describe this binary as LGPL-only.
Its linked dependencies retain their respective licenses.

Original component notices and the source inventory are included under
licenses/libmpv. The inventory records captured source/build inputs and manual
follow-up for header-based notices and attribution. It does
not replace or relicense original source files. Electron's Vulkan loader and
Chromium/Electron notices remain with their original runtime distribution.

The exact corresponding-source archive is distributed as
lampaua-libmpv-x64-sources.tar.gz.001 and .002 alongside the SDK in this release.
Join the parts in that order and verify sourceSha256 in build/libmpv-runtime.json
before extraction. The archive contains all captured dependency sources,
vendored crates, build recipes, patches, scripts and configuration for this DLL.

See docs/release-maintenance.md for the source-compliance and release gates.
The source of our native addon, integration, build recipes and dependency lock
is public at the exact application release tag. A link to upstream alone is not
a substitute for preserving the corresponding source of bundled binary inputs.
