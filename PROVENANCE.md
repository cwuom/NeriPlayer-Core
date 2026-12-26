# Provenance / 来源

This repository started on 27 December 2026 from files that were kept twice, once in each client. The history before that day is in the two client repositories:

这个仓库始于 2026 年 12 月 27 日，内容来自此前在两个客户端里各存一份的文件。更早的历史在两个客户端仓库里：

- Mobile / 手机端: [cwuom/NeriPlayer@2a8ddebf7](https://github.com/cwuom/NeriPlayer/tree/2a8ddebf7)
- Desktop / 桌面端: [cwuom/NeriPlayer-Desktop@f4daa220](https://github.com/cwuom/NeriPlayer-Desktop/tree/f4daa220)

| Folder here / 本仓库 | Mobile / 手机端 | Desktop / 桌面端 | How they were joined / 怎么合并的 |
| --- | --- | --- | --- |
| `native/dsp` | `modules/native/src/main/cpp/dsp` | `src-tauri/crates/neri-playback/native/dsp` | Mobile version with the effect chain, plus the changes made on the desktop / 以手机端为底（带效果链），并入桌面端的改动 |
| `native/lyricalign` | `modules/native/src/main/cpp/lyricalign` | `src-tauri/crates/neri-neural/native/lyricalign` | Desktop version, which had three more fixes / 桌面端版本，多三处修复 |
| `native/vocalsep` | `modules/native/src/main/cpp/vocalsep` | `src-tauri/crates/neri-neural/native/vocalsep` | Desktop version, only includes differed / 桌面端版本，只差头文件引用 |
| `native/tests` | `modules/native/src/main/cpp/tests/dsp` | `…/native/dsp/tests`, `…/neri-neural/native/tests` | Both sets / 两边的测试合在一起 |
| `mod/assets/mod` | `modules/mod/src/main/assets/mod`, `docs/mod/neri-mod.d.ts` | `src-tauri/crates/neri-mod/assets` | Identical, except `boot.absent` in `neri.js` from the desktop / 相同，只有 `neri.js` 的 `boot.absent` 来自桌面端 |
| `mod/examples` | `docs/mod/examples` | `src-tauri/crates/neri-mod/testdata/examples` | Identical / 相同 |
| `mod/tools` | `tools_pub/mod/build_glyphs.py` | | Moved / 移动 |
| `youtube/assets` | `modules/platform/src/main/assets/youtube` | `src-tauri/crates/neri-platform/src/api/youtube/assets` | Identical apart from line ends / 只差换行符 |
| `protocol` | `SyncDataModels.kt` and the models next to it / 及同目录的模型 | `sync/archive/wire.rs` | Written from the Kotlin types / 按 Kotlin 类型写出 |
| `fixtures/sync` | `modules/sync/src/test/resources/sync` | `src-tauri/crates/neri-library/src/sync/archive/fixtures` | Union, the shared sets were identical / 合集，共有的部分相同 |
| `fixtures/clock` | `modules/ltwlan/src/test/resources/beatsync` | `src-tauri/crates/neri-lanltw/tests/fixtures` | Identical / 相同 |

Authors of these files before the move, by commits in the mobile and desktop repositories: [cwuom](https://github.com/cwuom), INTENTION, [Hunter478-cell](https://github.com/Hunter478-cell).

迁移之前这些文件的作者，按两个仓库的提交记录：[cwuom](https://github.com/cwuom)、INTENTION、[Hunter478-cell](https://github.com/Hunter478-cell)。
