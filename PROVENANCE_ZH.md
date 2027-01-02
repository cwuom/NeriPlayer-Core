# 来源

[English](./PROVENANCE.md) | 中文

这个仓库始于 2026 年 12 月 27 日，内容来自此前在两个客户端里各存一份的文件。更早的历史在两个客户端仓库里：

- 手机端：[cwuom/NeriPlayer@2a8ddebf7](https://github.com/cwuom/NeriPlayer/tree/2a8ddebf7)
- 桌面端：[cwuom/NeriPlayer-Desktop@f4daa220](https://github.com/cwuom/NeriPlayer-Desktop/tree/f4daa220)

| 本仓库 | 手机端 | 桌面端 | 怎么合并的 |
| --- | --- | --- | --- |
| `native/dsp` | `modules/native/src/main/cpp/dsp` | `src-tauri/crates/neri-playback/native/dsp` | 以手机端为底（带效果链），并入桌面端的改动 |
| `native/lyricalign` | `modules/native/src/main/cpp/lyricalign` | `src-tauri/crates/neri-neural/native/lyricalign` | 桌面端版本，多三处修复 |
| `native/vocalsep` | `modules/native/src/main/cpp/vocalsep` | `src-tauri/crates/neri-neural/native/vocalsep` | 桌面端版本，只差头文件引用 |
| `native/tests` | `modules/native/src/main/cpp/tests/dsp` | `src-tauri/crates/neri-playback/native/dsp/tests`、`src-tauri/crates/neri-neural/native/tests` | 两边的测试合在一起 |
| `mod/assets/mod` | `modules/mod/src/main/assets/mod`、`docs/mod/neri-mod.d.ts` | `src-tauri/crates/neri-mod/assets` | 相同，只有 `neri.js` 的 `boot.absent` 来自桌面端 |
| `mod/examples` | `docs/mod/examples` | `src-tauri/crates/neri-mod/testdata/examples` | 相同 |
| `mod/tools` | `tools_pub/mod/build_glyphs.py` |  | 移动 |
| `youtube/assets` | `modules/platform/src/main/assets/youtube` | `src-tauri/crates/neri-platform/src/api/youtube/assets` | 只差换行符 |
| `protocol` | `SyncDataModels.kt` 及同目录的模型 | `sync/archive/wire.rs` | 按 Kotlin 类型写出 |
| `fixtures/sync` | `modules/sync/src/test/resources/sync` | `src-tauri/crates/neri-library/src/sync/archive/fixtures` | 合集，共有的部分相同 |
| `fixtures/clock` | `modules/ltwlan/src/test/resources/beatsync` | `src-tauri/crates/neri-lanltw/tests/fixtures` | 相同 |

迁移之前这些文件的作者，按两个仓库的提交记录：[cwuom](https://github.com/cwuom)、INTENTION、[Hunter478-cell](https://github.com/Hunter478-cell)。

## 测量数据

`native/spatial/neri_spatial_ear.inc` 给 104 个频段各存 13 个数：5.1 的每个声道有多少能量到达两只耳朵，以及几个声道在耳边怎样叠加。它们是 2026 年 12 月 31 日从 macOS 上 `AUSpatialMixer` 通用耳形的输出量出来的，取三个头部朝向、左右两侧的平均。文件里没有脉冲响应，也还原不出来。渲染时只用这些数保持歌曲的音色不变。

`native/spatial/neri_spatial_head.inc` 是应用自己给耳机渲染时用的 72 个数：前方和两侧的声音到远的那只耳朵晚多少、轻多少，分 34 组频段。它们是 2027 年 1 月 2 日从 [KEMAR 假人头的 HRTF 测量](https://sound.media.mit.edu/resources/KEMAR.html)算出来的，作者是麻省理工学院媒体实验室的 Bill Gardner 和 Keith Martin（1994 年），注明作者即可不受限制地使用。用的是 `diffuse.zip` 里仰角 0°、方位 45° 和 110° 的数据，假人耳朵自己的尖峰已经抹平。测量数据本身不在仓库里。

`native/spatial/neri_spatial_turn.inc` 是和它一起用的 98 个数：同样的声音从前方 30° 来和从侧后方 110° 来，1 到 16 kHz 的每个音高比两处的平均响多少、轻多少。它们是 2027 年 1 月 2 日从同一份 KEMAR 测量（`diffuse.zip`，仰角 0°）算出来的，抹平到三分之一个八度。

## 训练数据

`spatial/assets/spatial/shares.bin` 是一个小网络的权重，用来说出一首歌每个频段里人声、鼓、贝斯、吉他、钢琴和其他声音各有多响。由 NeriPlayer 在 2027 年 1 月从零训练，运行它的代码是 `native/spatial/neri_spatial_net.cpp`。

- **歌曲**：[Free Music Archive](https://github.com/mdeff/fma) 中采用 CC0、公有领域、CC BY 或 CC BY-SA 的曲目，10,662 首的作者和许可见 [spatial/credits.csv](./spatial/credits.csv)。文件里没有任何歌曲或歌曲片段。
- **学习用的答案**：[Demucs](https://github.com/adefossez/demucs) 的 `htdemucs_6s`（MIT）分出的各乐器响度，人声用 [Mel-Band RoFormer Duality](https://huggingface.co/Aname-Tommy/Mel-Band-Roformer_Duality)（Apache-2.0）。两个模型都不在仓库里。
- **许可**：[CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)，因为有些歌曲要求以相同方式共享。
- [MUSDB18-HQ](https://doi.org/10.5281/zenodo.3338373) 和 [BabySlakh](https://zenodo.org/records/4603870) 只用来测量，没有参加训练。
