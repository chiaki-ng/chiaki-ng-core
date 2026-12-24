# Vendored libraries for the core

| Library | Version | License | Notes |
| --- | --- | --- | --- |
| [sml](https://github.com/boost-ext/sml) | 1.2.0 | [BSL](https://github.com/boost-ext/sml/blob/master/LICENSE.md) | |
| [simdutf](https://github.com/simdutf/simdutf) | 9.2.1 | [Apache-2.0](https://github.com/simdutf/simdutf/blob/master/LICENSE-APACHE) or [MIT](https://github.com/simdutf/simdutf/blob/master/LICENSE-MIT) | Full amalgamation |
| [Glaze](https://github.com/stephenberry/glaze) | 9.0.0 | [MIT](https://github.com/stephenberry/glaze/blob/main/LICENSE) | |
| [magic_enum](https://github.com/Neargye/magic_enum) | 0.9.8 | [MIT](https://github.com/Neargye/magic_enum/blob/master/LICENSE) | |
| [SPSCQueue](https://github.com/rigtorp/SPSCQueue) | 1.1 | [MIT](rigtorp/LICENSE) | `include/rigtorp/SPSCQueue.h` at tag v1.1, unchanged |
| [MPMCQueue](https://github.com/rigtorp/MPMCQueue) | commit `b9808ede08f26fa9df4df4e081d19cace8f6c6ea` | [MIT](rigtorp/LICENSE) | `include/rigtorp/MPMCQueue.h`, with the C++23-deprecated `std::aligned_storage` slot replaced by an aligned byte array |
| [picohttpparser](https://github.com/h2o/picohttpparser) | commit `465a7ff09fbd3432fe56c673451f5460154d1f07` | [MIT](https://github.com/h2o/picohttpparser/blob/master/picohttpparser.h) | |
| [nanopb](https://github.com/nanopb/nanopb) | 0.4.9.2 | [zlib](https://github.com/nanopb/nanopb/blob/master/LICENSE.txt) | Runtime only |
| [gf-complete](http://jerasure.org/jerasure/gf-complete) | commit `fa54a4670a5705c84abf6c24b92b0cd479625478` of the [chiaki-ng fork](https://github.com/streetpea/gf-complete) | [BSD-3-Clause](gf-complete/License.txt) | Forked from [thestr4ng3r/gf-complete](https://git.sr.ht/~thestr4ng3r/gf-complete). Removes upstream's `bzero` calls and `getopt` includes. Only the GF(2^w) core and its NEON sources are kept, built by `cmake/Vendored.cmake` without autotools, with NEON on for AArch64 targets |
| [Jerasure](http://jerasure.org/jerasure/jerasure) | 2.0, commit `505ccb4bc69eee8d7ea40a6089a056b99671134f` of the [chiaki-ng fork](https://github.com/streetpea/jerasure) | [BSD-3-Clause](jerasure/License.txt) | Forked from [thestr4ng3r/jerasure](https://git.sr.ht/~thestr4ng3r/jerasure). Replaces upstream's `bzero` calls with `memset`. Only `jerasure.c`, `cauchy.c` and `galois.c` with their headers are kept |
| [micro-ecc](https://github.com/kmackay/micro-ecc) | As carried by the chiaki-ng Switch fork's libnx crypto backend | [BSD-2-Clause](https://github.com/kmackay/micro-ecc/blob/master/LICENSE.txt) | The fork adds secp521r1 and a separate secp521r1-only instantiation in `uECC_p521.c` |
| [Monocypher](https://monocypher.org) | 4 | [BSD-2-Clause or CC0-1.0](https://github.com/LoupVaillant/Monocypher/blob/master/LICENCE.md) | Unchanged from the copy the Switch WireGuard library carries. Built as C++ inside the `libchiaking_monocypher` namespace so it can share a program with that copy |
