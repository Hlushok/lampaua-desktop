# Windows x64 HTTPS crash: issue 52

## Evidence and scope

The submitted reduced exception dump matches the published 2.2.1 DLL
`ce98d4861d5ab1afd145f83501906cb72c54f0e1ee574e26f6a4a61319dd36d2`.
At RVA `0x4254246`, the instruction is
`vmovdqa64 zmmword ptr [rbp - 0x80], zmm0`. The exception context puts its
destination at the current stack pointer, with remainder 32 modulo 64.
That instruction requires 64-byte alignment. The preceding aligned load's
source is aligned. This establishes the immediate invalid-alignment mechanism;
the reduced dump has no process-memory payload or full call stack.

The neighboring constant and intrinsic sequence matches OpenSSL's
`crypto/aes/aes_vaes512_intrinsics.c` counter initialization helpers in the
preserved source revision `f6db0d73f0dc49388fd006c0e906e43d99feaadc`.
This is an implementation/ABI issue, not a change to cryptographic algorithms.
The reporter's Ryzen 9 9950X3D selects AVX-512; the maintainer's Intel i7-8650U
does not. The exact published DLL completes the minimal HTTPS error test on
the maintainer's machine, so that result does not refute the Ryzen failure.

## Repair for 2.2.2

Set GNU assembler's `-muse-unaligned-vector-move` through OpenSSL's compile
flags, only in the refreshed Windows x64 source-build configuration. It emits
unaligned equivalents for SIMD memory moves. Keep the same source pins, CPU
dispatch, TLS settings and algorithms. Rebuild from the preserved inputs.

This workaround follows the same MinGW alignment failure documented in
[OpenSSL issue 31672](https://github.com/openssl/openssl/issues/31672) and
[GCC PR54412 discussion](https://gcc.gnu.org/pipermail/gcc-patches/2026-August/728765.html).
The build inspects the actual rebuilt VAES512 archive member with the same
cross-toolchain objdump: aligned vector memory moves must be absent and
AVX-512 unaligned memory moves must be present. Store the result with the
corresponding-source archive. Static inspection is separate from Ryzen runtime
acceptance; do not describe this candidate as a confirmed device fix yet.

`scripts/verify-mpv-https.cjs` runs three isolated attempts per rendering mode
against a local TCP peer that receives ClientHello and closes. It requires a
normal stream-open error and native cleanup rather than a process crash.
It does not disable certificate checks or provide an HTTPS proxy. Hardware-less
packaging checks software mode; workstation acceptance checks both modes.

## Acceptance and delivery

- Native compilation and archive-instruction verification: passed in run `53298882908`; packaging recovery passed in `53311720502`.
- Published 2.2.1 control on maintainer CPU: six HTTPS attempts passed.
- New DLL HTTPS: six attempts passed on maintainer Intel i7-8650U in software/D3D11 modes. HTTPS neutral 1080p/4K HDR decoding and color checks passed in both modes. The packaged app also passed actual HTTPS playback with `d3d11va`, neutral-color/black-bar pixel checks and timeline QA.
- Standard 2.2.2 Windows installer/portable: passed 924 packaged-file hashes, production flags and KinoHub icons. Preview builds passed in run `53313130392` (attempt 2); all three final platform build jobs passed in run `53315894857`. SDK and both corresponding-source parts passed independent local/CI audits. All 20 published assets and updater manifests were verified.
- Reporter Ryzen acceptance: pending after delivery of the ordinary update.

Stable [2.2.2](https://github.com/Hlushok/lampaua-desktop/releases/tag/v2.2.2)
was published on 2027-01-02 from tag commit
`92d1a0d295ceb822f5660256c0809fbdc323c85d`. The final CI publisher stalled
on re-uploading the last corresponding-source part after completing the
application uploads. Its publishing job was cancelled; the exact verified
part was uploaded separately, then all 20 assets were checked before publication.
The anonymous public Windows installer (174,448,732 bytes) matched the tested
file SHA-256 `c101303a3369153d56a9992bca7986a435fda53a0e61540e2dff4e88732adb85`.
Anonymous updater metadata reports 2.2.2, and SDK/both source parts are public.

Final packaged 4K HEVC/P010 playback also passed a 30-second sample with
`d3d11va`: 23.986 consumer frames/s, zero additional player/decoder drops.
This measures consumer arrival/GPU submission, not physical panel presentation.

Published 2.2.1 assets and installed production profiles are not modified.

The requested deliverable is the ordinary 2.2.2 application, built through the
existing release workflow. No separate diagnostic application, alternate user
profile or custom launcher is delivered. The reporter can update their existing
installation and check the same HTTPS stream in their normal environment.

Native build `53289084485` stopped before compilation because `ftp.gnu.org`
timed out for the pinned GCC/binutils inputs. Build `53291038308` seeds the
original GNU filenames from HTTPS mirrors and verifies the unchanged lockfile
hashes before CMake uses them. Local real downloads of GCC, binutils and libiconv
passed those exact hashes; source identity and compiler versions are unchanged.

Build `53291038308` then compiled OpenSSL with the requested assembler flag,
but stopped at our new inspection because Win64 names the archive member
`libcrypto-lib-aes_vaes512_intrinsics.obj`, whereas the initial checker expected
`.o`. Corrected the member recognition and added positive/negative inspection
tests. The aligned-spill rejection remains in place. Native build `53298882908`
uses commit `c463612037ba76f3b0e8626eaaa227364a28546b`. Compilation completed
all 709 mpv targets. The actual OpenSSL object passed inspection with zero
aligned vector memory moves and 2,123 unaligned AVX-512 memory moves.

The run then failed in `package_build.py`: the new instruction-check report
was incorrectly read as a source receipt (`KeyError: 'name'`). The completed
SDK and corresponding captured sources were preserved in artifact
`18470257626`, digest
`a3863f6af416017ccb30424bfbefc81fd0da8a4400fa1862712a78680a0c2772`.
Packaging now selects source records by their `name` and `archive` fields;
a regression test also checks the diagnostic report remains in the source
bundle. Recovery run `53311236302` verifies the exact original run, artifact
identity and unchanged native configuration before repackaging the unchanged
DLL. It records both compilation and packaging provenance and runs no compiler.
Recovery first needed corrections for the existing environment receipt and the
captured Cargo lock used by the source audit. Final recovery `53311720502`
completed successfully at commit `748fc1ad223725b35e8b8fca312bae6d54bfd119`.
The DLL SHA-256 is
`5271b7bada4558359ead1e775be4edd3cc9cd726d44d5bd2c4556d3195ec03d9`.
