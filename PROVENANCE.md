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

`native/spatial/neri_spatial_head.inc` holds 72 numbers used when the app renders for headphones itself: how much later and how much quieter a sound from the front and from the sides reaches the far ear, for 34 groups of frequencies. They were computed on 2 January 2027 from the [HRTF measurements of a KEMAR dummy head](https://sound.media.mit.edu/resources/KEMAR.html) by Bill Gardner and Keith Martin, MIT Media Lab, 1994, which may be used without restrictions as long as the authors are cited. The set `diffuse.zip` at elevation 0 was used, at 45° and 110°, and the peaks that belong to the dummy's own ears were smoothed out. The measurements themselves are not included.

`native/spatial/neri_spatial_room.inc` lists 2 × 32 short reflections between 3 and 25 milliseconds: when each one arrives, at which loudspeaker, and how strong it is. They were computed on 1 January 2027: starting from random numbers, an optimizer moved them until the two ears together hear an even loudness at every pitch while each ear hears something different. They do not describe a real room.

## Trained data

`spatial/assets/spatial/shares.bin` holds the weights of a small network that tells how loud vocals, drums, bass, guitar, piano and everything else are in each band of a song. NeriPlayer trained it from scratch in January 2027. The code that runs it is `native/spatial/neri_spatial_net.cpp`.

- **Songs**: tracks from the [Free Music Archive](https://github.com/mdeff/fma) under CC0, public domain, CC BY or CC BY-SA. [spatial/credits.csv](./spatial/credits.csv) names all 10,662 of them with artist and license. No song and no part of a song is in the file.
- **Answers it learned from**: the loudness of each instrument as separated by `htdemucs_6s` of [Demucs](https://github.com/adefossez/demucs) (MIT) and, for vocals, by [Mel-Band RoFormer Duality](https://huggingface.co/Aname-Tommy/Mel-Band-Roformer_Duality) (Apache-2.0). Neither model is included.
- **License**: [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/), because some of the songs are shared under that condition.
- [MUSDB18-HQ](https://doi.org/10.5281/zenodo.3338373) and [BabySlakh](https://zenodo.org/records/4603870) were used for measuring only, not for training.
