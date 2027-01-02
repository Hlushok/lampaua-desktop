# Managed TSR in Desktop 2.2.2

The application settings offer TSR and TorrServer MatriX behind the existing
server controls. The application downloads TSR directly from the author's
stable GitHub release and verifies its asset size and SHA-256 before replacing
an executable. It is installed on demand, as the previous managed server was;
the application installer does not contain a second server binary.

TSR project: <https://github.com/janeblower/tsr>. Initially verified upstream
release: `v0.12.0`. License: GPL-3.0-or-later. Windows keeps the complete original
distribution ZIP, including its original notices and documentation, beside the
executable. Linux/macOS preserve the release's six license/notice assets with
their respective release digests. The author's source/build documentation and
license remain available at the same tagged repository and release.

## Compatibility and data

- Existing managed MatriX installations retain their selected server, saved
  binary path, GST preference and database. New supported installations select
  TSR. The settings selector can switch between them after stopping an owned
  process; switching does not import or delete either server's database.
- TSR files live under `userData/tsr`; MatriX remains in `userData/torrserver`.
  Existing externally configured Lampa servers are not edited.
- TSR binds to `127.0.0.1` on the app's selected port and uses its own `data`
  directory. A pre-existing server on that port is left alone and reported.
- Windows x64, Linux x64/arm64/armv7 and macOS x64/arm64 map to actual upstream
  asset names. TSR's current release has no Windows ARM64 asset, so that app
  architecture retains MatriX. GStreamer controls apply only to MatriX.
- Process status/stop target the server actually owned by the application,
  including after settings import; switching is refused during installation.
  Autostart uses the selected backend and existing port/autostart preference.

## Validation

The real Windows 0.12.0 archive passed its release SHA-256:
`80fd609c24c7c46ffeaae3e75e88b4313171b2fa9c5ebf8656dc268e70489b6e`.
Install/start/stop/restart, `/echo`, torrent-list API, failed-update binary
preservation and keep-data removal passed with an isolated profile.

An original synthetic H.264 file was uploaded as a private torrent, served by
a small local peer/tracker. All bytes matched in beginning, middle and end
Range requests (`.cache/tsr-stream-state.json`). The stand uses TSR's documented
`--allow-loopback` test flag; the normal application never adds it. The first
stand attempt correctly hit the default loopback restriction; an unsupported
handshake in the stand was corrected before accepting results. No production
server or external swarm was used.

The source application's real settings UI also passed download/start, switching
to MatriX with the owned TSR process stopped, and switching back with the TSR
installation retained. The test used an isolated profile and actual upstream
Windows binary (`.cache/tsr-ui-1798898741920/results.json`). Failed local
start/restart/reinstall operations preserve the previously configured Lampa
server URL.

The new native DLL (`5271b7bada4558359ead1e775be4edd3cc9cd726d44d5bd2c4556d3195ec03d9`)
also decoded the private test torrent through TSR in software and D3D11 modes.
Both returned a different decoded frame after an exact seek to two seconds
(`.cache/tsr-native-result.json`).

The ordinary packaged 2.2.2 application also passed actual UI installation,
start, switching to MatriX with the owned TSR process stopped, and returning
to the retained TSR installation (`.cache/tsr-ui-1798902551589/results.json`).
The final tagged package repeated the actual UI check successfully
(`.cache/tsr-ui-1798903551536/results.json`). All 20 stable release assets and
updater manifests passed byte/hash checks; the anonymous public installer
matched the tested build after publication.
Author performance claims are not independent Desktop
Windows measurements; no speed multiplier is asserted by this integration.

## Next release

The maintainer requested removing managed TorrServer MatriX after 2.2.2 and
keeping TSR. Keep the current 2.2.2 release unchanged. Preserve existing data
and externally configured server URLs during migration. Windows ARM64 currently
has no upstream TSR binary; resolve its local-server support as part of removal.
