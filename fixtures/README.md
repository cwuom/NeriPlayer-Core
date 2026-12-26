# Cross-platform test vectors

English | [中文](./README_ZH.md)

Written by one client, read by the other. A vector is never edited after it was committed. When a format changes, add a new set and keep the old one, which proves that old data can still be read.

## sync

| Folder | Written by | Contents |
| --- | --- | --- |
| `v3-frozen` | Android `3e1abcb7` | V3 manifest, objects and the older single-file backup, with two historical lyrics for one song |
| `v4-frozen` | Android `3e1abcb7` | V4 manifest and objects with the same data |
| `v4-dislikes` | Android `6eb9ed1c` | V4 archive with the dislike lists, and the same data as single-file backups |
| `v5-android` | Android `SyncArchiveV5InteropTest` | Lyrics of 30 songs, recent plays, statistics and two old lyric candidates |
| `v5-android-patched` | Android `SyncArchiveV5InteropTest` | The set above after removing, adding and renaming, published again |
| `v5-android-moods` | Android `SyncTrackMoodArchiveTest` | Statistics of 600 songs, two of them with moods |
| `v5-desktop`, `v5-desktop-patched` | Desktop `the_desktop_archive_follows_the_same_contract` | The same two publications written by the desktop app |

V5 archives are content addressed. Publishing unchanged data again has to produce the same objects on every client, so the order of records and fields and the way defaults are left out must match.

To write a set again, point `NERI_CODEC_FIXTURE_DIR` at an empty folder and run the test named in the table. For the desktop:

```bash
NERI_CODEC_FIXTURE_DIR=<folder> cargo test -p neri-library --lib the_desktop_archive_follows_the_same_contract
```

## clock

The clock estimator of listen together. `ntp-trace.tsv` has the input of every probe with the expected offset and round trip time. `ntp-corpus.tsv` has the results of 2048 groups of random probes, one digest for every 256 groups. Both come from the original BeatSync algorithm. `tools_pub/beatsync-prototype/js/ntp-trace.mjs` in the mobile repository checks them against it.
