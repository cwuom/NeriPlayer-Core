# Provenance

English | [中文](./PROVENANCE_ZH.md)

This repository started on 27 December 2026 from files that were kept twice, once in each client. The history before that day is in the two client repositories:

- Mobile: [cwuom/NeriPlayer@2a8ddebf7](https://github.com/cwuom/NeriPlayer/tree/2a8ddebf7)
- Desktop: [cwuom/NeriPlayer-Desktop@f4daa220](https://github.com/cwuom/NeriPlayer-Desktop/tree/f4daa220)

| Folder here | Mobile | Desktop | How they were joined |
| --- | --- | --- | --- |
| `native/dsp` | `modules/native/src/main/cpp/dsp` | `src-tauri/crates/neri-playback/native/dsp` | Mobile version with the effect chain, plus the changes made on the desktop |
| `native/lyricalign` | `modules/native/src/main/cpp/lyricalign` | `src-tauri/crates/neri-neural/native/lyricalign` | Desktop version, which had three more fixes |
| `native/vocalsep` | `modules/native/src/main/cpp/vocalsep` | `src-tauri/crates/neri-neural/native/vocalsep` | Desktop version, only includes differed |
| `native/tests` | `modules/native/src/main/cpp/tests/dsp` | `src-tauri/crates/neri-playback/native/dsp/tests`, `src-tauri/crates/neri-neural/native/tests` | Both sets |
| `mod/assets/mod` | `modules/mod/src/main/assets/mod`, `docs/mod/neri-mod.d.ts` | `src-tauri/crates/neri-mod/assets` | Identical, except `boot.absent` in `neri.js` from the desktop |
| `mod/examples` | `docs/mod/examples` | `src-tauri/crates/neri-mod/testdata/examples` | Identical |
| `mod/tools` | `tools_pub/mod/build_glyphs.py` |  | Moved |
| `youtube/assets` | `modules/platform/src/main/assets/youtube` | `src-tauri/crates/neri-platform/src/api/youtube/assets` | Identical apart from line ends |
| `protocol` | `SyncDataModels.kt` and the models next to it | `sync/archive/wire.rs` | Written from the Kotlin types |
| `fixtures/sync` | `modules/sync/src/test/resources/sync` | `src-tauri/crates/neri-library/src/sync/archive/fixtures` | Union, the shared sets were identical |
| `fixtures/clock` | `modules/ltwlan/src/test/resources/beatsync` | `src-tauri/crates/neri-lanltw/tests/fixtures` | Identical |

Authors of these files before the move, from the commits of both repositories: [cwuom](https://github.com/cwuom), INTENTION, [Hunter478-cell](https://github.com/Hunter478-cell).

## Measured data

`native/spatial/neri_spatial_ear.inc` holds 13 numbers for each of 104 frequency bands: how much energy each of the 5.1 channels sends to the two ears, and how the channels add up there. They were measured on 31 December 2026 from the output of the generic head of `AUSpatialMixer` on macOS, averaged over three head directions and over left and right. The file contains no impulse responses, and none can be reconstructed from it. The renderer only uses the numbers to keep the tone of the song unchanged.
