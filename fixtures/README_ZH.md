# 跨端测试样本

[English](./README.md) | 中文

一端写出、另一端读入。样本一旦提交就不再修改：格式升级时新增一组，旧的留着证明旧数据还读得出来。

## sync

| 目录 | 写出方 | 内容 |
| --- | --- | --- |
| `v3-frozen` | 安卓 `3e1abcb7` | V3 清单、对象和更早的单文件备份，同一首歌有两份历史歌词 |
| `v4-frozen` | 安卓 `3e1abcb7` | V4 清单和对象，数据同上 |
| `v4-dislikes` | 安卓 `6eb9ed1c` | 带「不喜欢」名单的 V4 归档，和同一份数据的单文件备份 |
| `v5-android` | 安卓 `SyncArchiveV5InteropTest` | 30 首歌的歌词、最近播放、播放统计和两条旧歌词候选 |
| `v5-android-patched` | 安卓 `SyncArchiveV5InteropTest` | 在上一组之上删歌、加歌、改名后再次发布 |
| `v5-android-moods` | 安卓 `SyncTrackMoodArchiveTest` | 600 首歌的统计，其中两首带情绪 |
| `v5-desktop`、`v5-desktop-patched` | 桌面端 `the_desktop_archive_follows_the_same_contract` | 桌面端写出的同样两次发布 |

V5 的归档按内容寻址：数据没变时，任何一端再次发布都必须得到完全相同的对象，所以记录顺序、字段顺序和默认值的省略方式都要一致。

要重新写出一组，把 `NERI_CODEC_FIXTURE_DIR` 指向一个空目录，再运行表里写的那个测试。桌面端是：

```bash
NERI_CODEC_FIXTURE_DIR=<目录> cargo test -p neri-library --lib the_desktop_archive_follows_the_same_contract
```

## clock

一起听的校时算法。`ntp-trace.tsv` 是逐个探针的输入和期望的偏移、往返时间；`ntp-corpus.tsv` 是 2048 组随机探针的结果，每 256 组一个摘要。两份都由 BeatSync 原版算法算出，手机端仓库的 `tools_pub/beatsync-prototype/js/ntp-trace.mjs` 会拿原版算法核对它们。
