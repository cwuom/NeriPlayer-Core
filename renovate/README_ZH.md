# 依赖更新

[English](./README.md) | 中文

[Renovate](https://docs.renovatebot.com) 负责发现新版本和开 PR，不会自动合并。[policy.json5](./policy.json5) 是三个仓库共用的规则，各仓库自己的分组和版本绑定关系写在 `.github/renovate.json5`：

- [NeriPlayer](https://github.com/cwuom/NeriPlayer/blob/master/.github/renovate.json5)
- [NeriPlayer Desktop](https://github.com/cwuom/NeriPlayer-Desktop/blob/main/.github/renovate.json5)
- [本仓库](../.github/renovate.json5)

`policy.json5` 的改动合并后会同时对三个仓库生效。

## 它会做什么

| 更新 | 处理方式 |
| --- | --- |
| 补丁和次版本 | 发布满 7 天后，周一凌晨（UTC+8）开 PR，补丁一个，次版本一个 |
| 大版本，以及 0.x 的次版本 | 只列在看板里，有人勾选才开 PR |
| 构建工具、播放、存储这些 CI 判断不了的部分 | 同上，并且把必须一起升的放进同一个 PR。PR 里写明要手工检查什么 |
| 已公布的安全问题 | 马上开 PR，同时最多 5 个 |

普通 PR 同时最多开 3 个。看板是每个仓库里名叫 “Dependency Dashboard” 的 Issue，Renovate 发现的更新都列在里面。

## 日常使用

- **开始一项等审批的更新**：在看板里勾选它，下一次运行就会开 PR，不用等周一。
- **不要某个版本**：关掉 PR，Renovate 不会再为这个版本开。
- **某个依赖不能超过某个版本**：加一条带 `allowedVersions` 或 `enabled: false` 的规则，原因写在 `description` 里。
- **自己手工升级**：直接改就行，Renovate 会发现。

## 修改规则

- 后面的规则覆盖前面的，各仓库的规则排在共用规则之后。
- 写了 `dependencyDashboardApproval: true` 的规则必须同时写 `groupName`（单独开 PR 就写 `null`），否则它所在的整组都会跟着等审批。
- 脚本、工作流和容器文件里的版本号，在上一行写明来源就会被跟踪，格式见 `customManagers`：

  ```bash
  # renovate: datasource=github-releases depName=pytorch/executorch extractVersion=^v(?<version>.+)$
  readonly EXECUTORCH_VERSION=1.5.1
  ```

- CI 会检查写法。想看规则实际会带来哪些更新，在仓库里运行下面的命令。它只读不写，结果在 `packageFiles with updates` 那一条：

  ```bash
  LOG_LEVEL=debug npx --yes --package renovate@45 -- renovate --platform=local --dry-run=lookup
  ```

  GitHub Actions 等放在 GitHub 上的版本，要用 `GITHUB_COM_TOKEN` 提供令牌才会查询，不需要任何权限的令牌就够了。

自动合并是关着的。三个仓库都没有设置必须通过的检查，打开后不会等 CI。要用的话先设置好，再从测试和代码检查工具开始。

## 不归它管的

| 内容 | 原因 | 谁来改 |
| --- | --- | --- |
| 客户端里的 `NeriPlayer-Core` 子模块 | 只有提交，没有版本号 | Dependabot，见客户端的 `.github/dependabot.yml` |
| 其他子模块 | 歌词和界面的 fork 固定在比 `main` 更新的分支上；一起听服务端要和应用的协议对得上 | 手工 |
| JDK、Android NDK、CMake 和 SDK 版本 | 决定编译目标 | 手工 |
| 桌面端构建用的 Ubuntu 22.04 | 决定能支持的最低 glibc | 手工 |
| `dtolnay/rust-toolchain` | 用分支名当版本 | 手工，和 Rust 版本一起改 |
| llvm-mingw、Flatpak 运行时和共用模块 | 固定了校验值或提交，换的时候要核对 | 手工 |
| 模型和它们的运行库 | 单独发布，客户端里记录了校验值 | 手工 |
