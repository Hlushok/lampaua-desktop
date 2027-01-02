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

## Repair under test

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

- Native rebuild and archive-instruction verification: pending.
- Published 2.2.1 control on maintainer CPU: six HTTPS attempts passed.
- New DLL HTTPS, normal HTTPS media, color, 4K playback and timeline: pending.
- Isolated Windows test package and corresponding sources: pending.
- Reporter Ryzen test: pending; requires delivery of a test package first.

Published 2.2.1 assets and installed production profiles are not modified.
