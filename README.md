# NeriPlayer Core

English | [中文](./README_ZH.md)

The parts that every NeriPlayer client shares. [NeriPlayer](https://github.com/cwuom/NeriPlayer) (Android and iOS) and [NeriPlayer Desktop](https://github.com/cwuom/NeriPlayer-Desktop) (Windows, macOS and Linux) both include this repository as a Git submodule, so a fix made here reaches all of them.

## What is inside

| Folder | Contents | Used by |
| --- | --- | --- |
| [native/dsp](./native/dsp) | Sound engine: equalizer, loudness, compressor, limiter, spatial effects, crossfeed, reverb, and the effect chain for mods | Android, iOS, desktop |
| [native/lyricalign](./native/lyricalign) | Word timing for lyrics: features, pronunciation, CTC alignment | Android, iOS, desktop |
| [native/vocalsep](./native/vocalsep) | Spectrogram front and back end of vocal separation | Android, iOS, desktop |
| [native/spatial](./native/spatial) | Stereo to 5.1 for headphones: a small network tells how loud six kinds of instruments are in each band of a song, the result is stored in about 200 KB, and the six channels are rendered from it during playback | Android, iOS |
| [native/tests](./native/tests) | Tests of the C++ code | all |
| [mod/assets/mod](./mod/assets/mod) | Mod runtime scripts, bundled mods, starting points, API index and [type declarations](./mod/assets/mod/neri-mod.d.ts) | Android, iOS, desktop |
| [mod/examples](./mod/examples) | Example mods. The clients run them as tests | all |
| [spatial/assets](./spatial/assets) | The instrument network for `native/spatial` | Android, iOS |
| [youtube/assets](./youtube/assets) | Challenge solver scripts for YouTube | Android, desktop |
| [protocol](./protocol) | Field numbers of the synchronized data | tests of all clients |
| [fixtures](./fixtures) | Data written by one client and read by the other | tests of all clients |
| [renovate](./renovate) | Rules for dependency updates | all repositories |

What stays in the clients: JNI, Swift and Rust bridges, audio devices and callbacks, user interfaces, inference runtimes. Models are published as release files, never as commits.

## Build and test

The C++ code is C++17 and needs only the standard library. CMake 3.22 or later:

```bash
cmake -S native -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Add `-DNERI_CORE_SANITIZER=asan-ubsan` for AddressSanitizer and UndefinedBehaviorSanitizer. With Visual Studio, pass `--config Release` to the second command and `-C Release` to the third.

Scripts, JSON and field numbers, with Node.js 22 or later:

```bash
node tools/check.mjs
```

## Use it in a client

```bash
git submodule add https://github.com/cwuom/NeriPlayer-Core <path>
git clone --recurse-submodules <client repository>
git submodule update --init --recursive      # in a checkout that already exists
```

- **CMake**: `add_subdirectory(<core>/native neri_core)` provides `neri_dsp_core`, `neri_vocalsep_core`, `neri_lyricalign_core` and `neri_spatial_core`. Tests and `-Werror` are off when the project is not the top level.
- **Other build systems**: compile `native/<library>/*.cpp` as C++17 with `native` as include path. Turn on optimization for `vocalsep`, `lyricalign` and `spatial` in debug builds too, they are unusably slow without it. `lyricalign` and `spatial` need `vocalsep`.
- **Sound parameters**: the engine takes a flat array of floats. The indexes and the length are in [neri_dsp_params.h](./native/dsp/neri_dsp_params.h). An array of any other length must be refused by the bridge.
- **Spatial audio**: package `spatial/assets` and pass the bytes of `spatial/shares.bin` to `SharesNet::load`. It refuses a file that is damaged or cut short. The phone apps do not package it: they download the same file as `nsa-stems-v1.bin` from a release of NeriPlayer.
- **Mods**: package `mod/assets`. The scripts are read as `mod/<name>`. A client lists the features it does not have in `boot.absent`, and `neri.has()` then answers false for them.

## Changing something

1. Open the pull request here first. Clients pin a commit, so nothing changes for them yet.
2. After the merge, move the submodule in each client to the new commit of `main` and let the tests of that client decide. Dependabot opens these pull requests on its own as well.
3. A pull request of a client must point to a commit on `main`, never to one on a branch.

Rules that keep old clients and old data working:

- Append sound parameters at the end and raise `kParamLayoutVersion`. Zero has to mean "as before".
- Never change or reuse a number in [sync_data.proto](./protocol/sync_data.proto).
- Never edit a committed fixture. Add a new set instead.
- A new mod function needs `FEATURES` in `neri.js`, `neri-mod.d.ts`, `api.json` and an example.

## Origin and license

[GPL-3.0](./LICENSE). [PROVENANCE.md](./PROVENANCE.md) lists where every folder came from, and [THIRD_PARTY_LICENSES.md](./THIRD_PARTY_LICENSES.md) the parts made by others.
