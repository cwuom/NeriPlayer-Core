# NeriPlayer Core

[English](./README.md) | 中文

NeriPlayer 各端共用的部分。[NeriPlayer](https://github.com/cwuom/NeriPlayer)（安卓和 iOS）和 [NeriPlayer Desktop](https://github.com/cwuom/NeriPlayer-Desktop)（Windows、macOS、Linux）都把这个仓库作为 Git 子模块引用，在这里修一次，各端都能用上。

## 有什么

| 目录 | 内容 | 使用方 |
| --- | --- | --- |
| [native/dsp](./native/dsp) | 音效引擎：均衡器、响度、压缩、限幅、空间效果、耳机串音、混响，以及模组用的效果链 | 安卓、iOS、桌面 |
| [native/lyricalign](./native/lyricalign) | 歌词逐字对时：特征、读音、CTC 对齐 | 安卓、iOS、桌面 |
| [native/vocalsep](./native/vocalsep) | 人声分离的频谱前后处理 | 安卓、iOS、桌面 |
| [native/spatial](./native/spatial) | 给耳机用的立体声转 5.1：小网络说出一首歌每个频段里六种乐器各有多响，结果存成约 200 KB，播放时再算出六个声道 | 安卓、iOS |
| [native/tests](./native/tests) | C++ 部分的测试 | 全部 |
| [mod/assets/mod](./mod/assets/mod) | 模组运行时脚本、自带模组、新建模组的起点、接口索引和[类型声明](./mod/assets/mod/neri-mod.d.ts) | 安卓、iOS、桌面 |
| [mod/examples](./mod/examples) | 示例模组，各端会把它们当测试跑 | 全部 |
| [spatial/assets](./spatial/assets) | `native/spatial` 用的乐器网络 | 安卓、iOS |
| [youtube/assets](./youtube/assets) | YouTube 的解题脚本 | 安卓、桌面 |
| [protocol](./protocol) | 同步数据的字段编号 | 各端的测试 |
| [fixtures](./fixtures/README_ZH.md) | 一端写出、另一端读入的数据 | 各端的测试 |
| [renovate](./renovate/README_ZH.md) | 依赖更新的规则 | 全部仓库 |

留在客户端的：JNI、Swift、Rust 的桥接，音频设备和回调，界面，推理运行库。模型作为 Release 附件发布，不提交进仓库。

## 编译和测试

C++ 部分是 C++17，只依赖标准库。需要 CMake 3.22 或更高版本：

```bash
cmake -S native -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

加上 `-DNERI_CORE_SANITIZER=asan-ubsan` 会打开 AddressSanitizer 和 UndefinedBehaviorSanitizer。用 Visual Studio 时，第二条命令加 `--config Release`，第三条加 `-C Release`。

脚本、JSON 和字段编号，需要 Node.js 22 或更高版本：

```bash
node tools/check.mjs
```

## 在客户端里使用

```bash
git submodule add https://github.com/cwuom/NeriPlayer-Core <路径>
git clone --recurse-submodules <客户端仓库>
git submodule update --init --recursive      # 已经克隆过的仓库
```

- **CMake**：`add_subdirectory(<core>/native neri_core)` 提供 `neri_dsp_core`、`neri_vocalsep_core`、`neri_lyricalign_core` 和 `neri_spatial_core`。不是顶层工程时，测试和 `-Werror` 默认关闭。
- **其他构建系统**：把 `native/<库>/*.cpp` 按 C++17 编译，头文件目录是 `native`。`vocalsep`、`lyricalign` 和 `spatial` 在调试构建里也要打开优化，否则慢得没法用。`lyricalign` 和 `spatial` 要用到 `vocalsep`。
- **音效参数**：引擎接收一个平铺的浮点数组，下标和长度都在 [neri_dsp_params.h](./native/dsp/neri_dsp_params.h) 里。长度对不上时，桥接层必须拒绝。
- **空间音频**：打包 `spatial/assets`，把 `spatial/shares.bin` 的内容交给 `SharesNet::load`。文件损坏或不完整时它会拒绝。手机应用不打包它，而是从 NeriPlayer 的发布页下载同一个文件，名字是 `nsa-stems-v1.bin`。
- **模组**：把 `mod/assets` 打进安装包，脚本按 `mod/<文件名>` 读取。客户端没有的能力写进 `boot.absent`，`neri.has()` 就会对它们返回 false。

## 怎么改

1. 先在这里提 PR。客户端固定在某个提交上，这时还不受影响。
2. 合并以后，把各客户端的子模块移到 `main` 的新提交，由客户端自己的测试把关。Dependabot 也会自动开这样的 PR。
3. 客户端的 PR 只能指向 `main` 上的提交，不能指向分支上的提交。

为了不影响旧版本和旧数据：

- 音效参数只在末尾追加，并增加 `kParamLayoutVersion`。值为 0 时效果必须和以前一样。
- [sync_data.proto](./protocol/sync_data.proto) 里的编号不能改，也不能挪作他用。
- 已经提交的测试样本不再修改，需要时新增一组。
- 新增模组接口要同时改 `neri.js` 的 `FEATURES`、`neri-mod.d.ts`、`api.json`，并加一个示例。

## 来源和许可

[GPL-3.0](./LICENSE)。每个目录从哪里来见 [PROVENANCE_ZH.md](./PROVENANCE_ZH.md)，他人的作品见 [THIRD_PARTY_LICENSES_ZH.md](./THIRD_PARTY_LICENSES_ZH.md)。
