# 跨端测试样本 / Cross-platform test vectors

一端写出、另一端读入。样本一旦提交就不再修改：格式升级时新增一组，旧的留着证明旧数据还读得出来。

Written by one client, read by the other. A vector is never edited after it was committed. When a format changes, add a new set and keep the old one, which proves that old data can still be read.

## sync

| 目录 / Folder | 写出方 / Written by | 内容 / Contents |
| --- | --- | --- |
| `v3-frozen` | Android `3e1abcb7` | V3 清单、对象和更早的单文件备份，同一首歌有两份历史歌词 / V3 manifest, objects and the older single-file backup, with two historical lyrics for one song |
| `v4-frozen` | Android `3e1abcb7` | V4 清单和对象，数据同上 / V4 manifest and objects with the same data |
| `v4-dislikes` | Android `6eb9ed1c` | 带「不喜欢」名单的 V4 归档，和同一份数据的单文件备份 / V4 archive with the dislike lists, and the same data as single-file backups |
| `v5-android` | Android `SyncArchiveV5InteropTest` | 30 首歌的歌词、最近播放、播放统计和两条旧歌词候选 / Lyrics of 30 songs, recent plays, statistics and two old lyric candidates |
| `v5-android-patched` | 同上 / same | 在上一组之上删歌、加歌、改名后再次发布 / The set above after removing, adding and renaming, published again |
| `v5-android-moods` | Android `SyncTrackMoodArchiveTest` | 600 首歌的统计，其中两首带情绪 / Statistics of 600 songs, two of them with moods |
| `v5-desktop`, `v5-desktop-patched` | 桌面端 / Desktop `the_desktop_archive_follows_the_same_contract` | 桌面端写出的同样两次发布 / The same two publications written by the desktop app |

V5 的归档是内容寻址的：数据没变时，任何一端再次发布都必须得到完全相同的对象，所以记录顺序、字段顺序和默认值的省略方式都要一致。

V5 archives are content addressed. Publishing unchanged data again has to produce the same objects on every client, so the order of records and fields and the way defaults are left out must match.

重新生成 / Regenerate:

- 桌面端 / desktop: `NERI_CODEC_FIXTURE_DIR=<folder> cargo test -p neri-library --lib the_desktop_archive_follows_the_same_contract`
- 手机端 / mobile: 设置 `NERI_CODEC_FIXTURE_DIR` 后运行 `SyncArchiveV5InteropTest` / run `SyncArchiveV5InteropTest` with `NERI_CODEC_FIXTURE_DIR` set

## clock

一起听的校时算法。`ntp-trace.tsv` 是逐个探针的输入和期望的偏移、往返时间；`ntp-corpus.tsv` 是 2048 组随机探针的结果，每 256 组一个摘要。两份都由 BeatSync 原版算法算出，生成脚本是手机端仓库的 `tools_pub/beatsync-prototype/js/ntp-trace.mjs`。

The clock estimator of listen together. `ntp-trace.tsv` has the input of every probe with the expected offset and round trip time. `ntp-corpus.tsv` has the results of 2048 groups of random probes, one digest for every 256 groups. Both come from the original BeatSync algorithm. `tools_pub/beatsync-prototype/js/ntp-trace.mjs` in the mobile repository writes them.
