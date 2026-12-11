<p align="right">
  <strong>简体中文</strong> · <a href="CHANGELOG.md">English</a>
</p>

# Changelog

> **由发布负责人维护：** 普通功能、应用和文档 PR 不修改本文件。创建发布 tag 前，
> 发布负责人检查已合并的用户可见变化，并与 `CHANGELOG.md` 同步更新。当前
> `Unreleased` 下的条目是下次发布的待核对内容，不是已经定稿的发布历史。

## Unreleased

## v0.5.0-yunji - 2026-12-11

- 首页短按上键开始胎动计时，短按下键开始宫缩计时，长按对应键结束。没有计时时直接长按保存一条 0 秒事件。两类独立计时，防误记录只限制短按开始。
- 每个事件只占一条明细，包含开始、结束和时长。修改开始时间会保留时长。跨午夜的事件显示正确的结束时间，次数和时长归入开始日期。
- 今日统计、历史日图和七日趋势按类型显示平均时长。手机网页还显示当前筛选下的计时样本数、最短、最长和累计时长。
- 孕记完整备份保留时长，仍可导入旧记录。计时记录需用支持计时的版本读取。胎动助手兼容备份回导时按开始时间和笔数匹配，保留设备已有的时长。

## v0.4.0-yunji - 2026-12-09

- 首页显示昨日次数及精确到秒的最近时间。全天图显示峰值时段、首末时间和每日参考进度。七日趋势补充日均，并可查看历史日图和跳转到前后有记录的日期。
- 主题和亮度可以先预览，选择「保存设置」后应用本次调整。直接退出会放弃草稿。
- 手机明细按页加载，刷新时保留筛选，读取失败时清除旧列表。从设备退出数据管理时，已经受理的导入或明细修改会先保存。
- 可导入胎动助手的备份，包括分开的原始监测和确认副本，也可向支持拆分备份的新版胎动助手导出。孕记完整备份保留宫缩和「较强」标记。有暂存分区的设备可分块导入大文件。

## v0.3.0-yunji - 2026-12-09

- 新增「胎心监测（实验）」，可查看胎心趋势和信号波形。暂停或停止监测后，可预览疑似胎动，确认后复制到记录明细。
- 修改或删除明细副本时，胎心趋势保留原始数值和时间。清空监测时，手动记录和已确认的副本会保留。
- 设备和手机网页都可以将单条记录的时间修改到秒，或删除单条记录。全天图的胎动参考虚框按有记录的日期计算，跨小时和跨午夜自动更新。
- 完整备份保留两类记录及确认状态。合并重叠备份时保留已确认状态，避免再次复制。导入中断后，重启可完成导入或恢复到导入前。支持导入旧版孕记和 TD 备份，并可导出 TD v0.8.0 兼容胎心备份。

## v0.2.0-yunji - 2026-12-08

- 设备菜单新增「数据管理」入口。手机网页可以一起查看胎动与宫缩明细，按日期或类型筛选。每笔记录显示当天同类记录的序号及「较强」标记。
- 可在手机网页下载备份。导入前可查看新增笔数，在网页上确认或取消。导入完成后，网页刷新记录明细。
- 导入和导出完成后可以继续操作。长按设备 OK 退出数据管理时，热点才会关闭。

## v0.1.0-yunji - 2026-12-07

- 发布 FoloToy AI Passport 应用「孕记」。首页上键记录胎动，下键记录宫缩，长按对应按键标记「较强」。首页显示今日、近 60 分钟的次数及两类记录各自的最近时间。
- 今日统计与七日趋势在同一图中用柱状图展示胎动、用折线图展示宫缩。记录明细可按类型筛选，每条显示当天同类记录的次数序号，页码显示在底部。
- 将校时移入设置，调整立即生效并自动保存。防误记录按类型独立计时。
- 支持已有胎动记录和旧版备份。新版备份保留两类记录的类型和「较强」标记。

## v0.5.2-passport-td - 2026-12-07

- 将胎动助手的早期开发分支归入 `main`，本固件从合并后的主分支构建。

## v0.5.1-passport-td - 2026-12-07

- 手动校时与设置页使用相同操作。上下键选择字段，中键进入编辑并确认，最后选择「保存时间」。

## v0.5.0-passport-td - 2026-12-07

- 设置中新增「每小时参考」和「每日参考」。两项可单独调整，默认关闭，保存后留在本机。
- 今日分析和历史时段分布新增绿色小时参考线与每日参考刻度。七日趋势新增绿色每日参考线。
- 粉亮和暗黑主题的各页面都使用统一的电池徽标，图标和百分比居中对齐。

## v0.4.0-passport-td - 2026-12-07

- 重排首页，突出今日次数、最近一笔和居中的「记一笔」按钮。时间和电量放在顶部，底部按键提示放在一行。
- 在首页显示防误记录倒计时。短按被拦截时播放两个由高到低的短音，成功和拦截音效共用「记录提示音」的音量设置。
- 电量暂时读不到时显示 `--`。电量计启动超时后，应用继续轮询，读到有效电量时自动恢复显示。

## v0.3.0-passport-td - 2026-12-07

- 新增默认开启的防误记录。首页两次成功录入至少间隔 60 秒，可在设置中关闭。
- 调整设置页操作。中键进入当前条目的编辑，上下键调整，再按中键确认并回到列表。
- 底部按键提示改为单行，空间充足时在主要操作后显示「长按返回」。

## v0.2.0-passport-td - 2026-12-07

- 在设置中新增「清空记录」。确认页显示待删除笔数，默认选中「取消」。
- 将「撤销最近一笔」移到「记录选项」首项。短按中键可先查看该笔时间，再确认撤销。
- 修复设置页按键。上下键选择条目，短按中键切换当前数值、保存设置或进入清空确认。

## v0.1.0-passport-td - 2026-12-07

- 发布适用于 FoloToy AI Passport 的胎动助手首个 GitHub 固件版本，作者为 lydanne。时间戳精确到秒，设备在本机保留最近 4,096 笔记录，断电后仍可查阅。
- 提供今日分析、七日趋势、小时分布与逐笔明细。下小时参考按过去同一时段有录入的日期计算均值。
- 支持粉亮与暗黑主题、提示音音量与静音以及背光亮度调整。设置在关机重启后保留，按住中键 1.5 秒可直接回首页。
- 支持通过临时免密码 Wi-Fi 热点同步手机时间，以及导出和导入记录。空闲时屏幕自动调暗并息屏，日常使用时蓝牙保持关闭。
- 提供可从 `0x0` 刷写的合并固件。分区布局兼容的升级可只写 `0x10000` 应用分区，保留已有数据。

## 上游开发记录

- 加入厂家为优特利 520mAh 电芯生成的 80 字节 CW2017 profile，并实现内容与更新标志检查、写入后校验、规定的重启时序以及有上限的 SOC 就绪等待。

- 扩充环境引导文档：新增乐鑫 Git 服务镜像（`git.espressif.com.cn`）作为中国大陆首选线路，覆盖 ESP-IDF v5.5.3 及其子模块；补充子模块长等待/超时处理、原地修复，以及 `esp32-wifi-lib` 等大仓的按钉死 commit 浅取；提示按仓库残留的 Jihulab `insteadOf` 旧配置；并把官方离线 release 压缩包加入兜底方案（经验来自 `esp-mosaico/esp-mosaico-vibe`）。

- 按功能域整理文档并采用双入口：根目录 `AGENTS.md` 变为薄路由（只保留硬约束与任务路由），详细的 AI 开发工作流下沉到 `docs/development/ai-guide.md`，`agent-guide.md` 并入其中。为 `docs/development/` 增加二级分区（`engineering/`、`ci/`、`release/`），把 `plays/` 应用档案与 `experiences/` 移入带专属 README 的 `docs/reference/` 参考区；删除 `docs/software-design/`（空脚手架）；把 `assets/{fonts,images,music}/README` 三个叶子 README 并入 `assets/` README；把 `project-completion` 的六个子文档压平为单文件；并把每个目录统一为单一 README，消除所有 `INDEX` 文件与一处重复经验索引。所有交叉引用与文献链接已更新；未丢弃任何内容。

- 删除位于 `0x700000` 的旧 app/test 分区，以及相关的 bootloader、校验和
  文档要求；固定的 `cardid` 保护分区及其 CI 校验保持不变。
- 规定多应用发布的 Release 标题约定：tag 按 `v<版本>-<应用名>`（如 `v0.1.0-voice-keychain`）命名，让 Release 标题同时带版本与应用名；发布成功后核对标题，保证一眼扫 Release 列表就能区分是哪个应用。
- 新增发布后收尾流程：`issue-suggestions` skill 用于把用户反馈作为 issue 提交到上游项目；`experience-pr` skill 用于把可复用的开发经验作为文档 PR 提交；新增 `docs/experiences/` 目录保存单条经验文件；并配套 `project-completion`、`file-issues` 与经验索引文档。
- 精简仓库根目录：将 GitHub 可识别的社区治理文档迁入 `.github/`，将变更记录迁入 `docs/`，同步全部引用，并在仓库检查中加入根目录文档白名单。
- 全仓库文档语言规范：所有维护中的 Markdown 默认 `.md` 文件使用英文，简体中文使用配对的 `.zh_CN.md`，双方提供语言切换；静态检查会阻止缺失配对、缺失切换链接或英文默认页混入中文正文。
- AI 开发流程一期：精简按任务加载的上下文入口，统一本地/CI 验证脚本，新增 PR 自动构建与模板，并提交依赖锁文件以提高构建可复现性。
- PR 审查修复：GitHub Actions 固定到完整 commit SHA，构建与发布 job 按最小权限拆分，同步 checkout 关闭凭证持久化；补充 Feature Request / Usage Question issue 表单；启用并修正私密安全报告兜底说明；清理 README 路径、CI 触发条件与历史分支描述漂移。
- 语言规范变更：commit 标题、PR 标题与 body 由"默认中文"改为**使用英文**（`docs/contribution/commit-and-pr.md` 更新）；中文写作规范（全角标点）适用范围剔除 PR/MR 描述（`doc-conventions.md` 更新）。
- CI 构建改造：`build-firmware.yml` 显式传入 `SDKCONFIG_DEFAULTS=sdkconfig.defaults` 再 `idf.py build`，由 defaults 启用自定义分区表（`CONFIG_PARTITION_TABLE_CUSTOM=y`，文件名为 `partitions.csv`）；`CONFIG_ESPTOOLPY_HEADER_FLASHSIZE_UPDATE` 改为 `n`，再用 `idf.py merge-bin -o build/FoloToy-AI-Passport-full.bin` 合并可直刷完整固件；产物精简为仅 full.bin；`actions/cache` 升级到 v5 以消除 GitHub Actions Node.js 20 弃用警告；CI 文档同步更新。
- 合并上游 PR #6（wireless-low-power-demos）以解决 PR #4 冲突：引入无线/低功耗 demo（`main/demo_wifi.c`、`demo_ble.c`、`demo_radio.c`、`demo_low_power.c`）、`partitions.csv`（NVS/PHY/3 MB factory-app 分区）、`main/CMakeLists.txt`/`main.c`/`demo.h`/`sdkconfig.defaults` 更新；同步硬件指南的 Wi-Fi/BLE/低功耗章节；README 能力契约表补充 Wi-Fi/Bluetooth LE/Low power 三项（中英双语）。
- 提交规范补充：`docs/contribution/commit-and-pr.md` 明确 PR 标题与 commit 标题使用相同的 Conventional Commit 格式和英文祈使句，不用名词短语当标题。
- CI 与文档清理：`sync-main.yml` 移除 `test_mode` 残留模板注释；`docs/development/coding-conventions.md` 将「Redis TTL」条目泛化为「缓存组件」条目（当前固件无 TTL 约束需求，消除从模板带入的无关约定）。
- 补充通用规范（借鉴 Shinku）：`docs/contribution/doc-conventions.md` 新增中文全角标点规范（正文 `，`；`（`）`，代码/命令/路径保留英文原样）、凭证不入仓规范（token/密钥/私钥绝不入仓，提交前 git diff 扫描敏感前缀）、文件删除安全规范（删除走系统回收站，不用 rm -rf/git clean -fd）。
- 代码注释规范强化：`docs/development/coding-conventions.md` 补充完善注释要求——函数说明（用途/参数/返回值/副作用/线程上下文/内存所有权/初始化顺序）、变量说明（语义/取值范围/生命周期/同步要求）、逻辑注释（状态机/时序/寄存器/魔数依据），覆盖范围宁多勿少，中文注释保留英文技术术语。
- 文档去 AI 化：`docs/README.md` / `docs/README.zh_CN.md` 移除 AI 专属章节（Entry point、Source-of-truth、提需求格式、BSP 边界、Runtime invariants、验收交付格式、构建命令），README 只保留给人看的项目介绍、硬件能力契约、demo 案例与项目结构；构建命令章节删除（与 `docs/development/build-and-test.md` 重复）。
- 新增 `docs/development/agent-guide.md`：集中承载"AI 如何在本仓库工作"（上下文建立顺序、事实来源优先级、提需求格式、BSP 边界、运行时规则、交付格式），并链接 build-and-test 与硬件指南，不重复构建命令与验收矩阵。
- 同步更新索引：`AGENTS.md` 规则索引新增 agent-guide 条目；`docs/INDEX.md` 与 `docs/development/README.md` 新增 agent-guide 索引行。
- 文档补充：`docs/fork-guide.md` 说明「为什么根目录不放置 README」——根目录 README 预留给 fork 开发者自行放置（上游留空），fork 后可将自己的内容写入根目录 `README.md` 介绍 fork 后的项目；GitHub 显示优先级（根 README > docs/README.md）契合该预留意图。
- 分支合并：创建 `main-update` 分支（基于与上游一致的 main），将 `feature/repo-structure`、`ci/build-firmware`、`ci/sync-main` 三个分支合并进来，统一 docs 结构（CI 文档归入 `docs/development/`，workflow 文件随 ci 分支引入 `.github/workflows/`）；解决 development/software-design README 的 add/add 冲突。
- 合并后审查修复：`docs/INDEX.md` 补充 CI 文档索引；`docs/fork-guide.md` 修正 workflow 引用为 `.github/workflows/sync-main.yml`；`docs/README` 双语项目结构块补充 `.github/workflows/` 与 CI 文档说明。
- ci 分支 CI 文档路径调整：`ci/build-firmware` 的 `docs/software-design/CI-build-and-release.md` 与 `ci/sync-main` 的 `docs/software-design/CI-sync-main.md` 均移入各分支的 `docs/development/`（CI 属工程规范）；`docs/software-design/README.md` 保留为软件设计索引；feature 分支的 software-design 索引同步更新引用。
- fork 补充文档目录迁移：`assets/docs/` 移至 `docs/assets/`（文档素材归入 docs/ 更合理），新增 `docs/assets/.gitkeep` 空目录占位；同步更新 AGENTS.md / INDEX / doc-conventions / fork-guide 的路径引用。
- 文档结构调整：根目录不再放 README——上游英文 README 移入 `docs/README.md`、中文移入 `docs/README.zh_CN.md`（GitHub 从 docs/ 识别主 README）；原 `docs/README.md` 根总索引更名为 `docs/INDEX.md`；同步更新 AGENTS.md / CONTRIBUTING / SUPPORT / fork-guide / doc-conventions 的路径引用。
- 初始化项目文档：新增 `AGENTS.md`、`CLAUDE.md` 和 `CHANGELOG.md`。
- 仓库结构规整：上游英文 `README.md` 更名为 `README.en_US.md`，保留 `README.zh_CN.md`。
- 新增目录骨架：`docs/`（software-design / hardware-design）、`assets/`（fonts / images / music，各含 `README.md`）、`skills/`。
- 将上游硬件开发指南归位到 `docs/hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.md`。
- 文档规范：子目录 readme 统一为大写 `README.md`；补充 fork 用户约定（main 只动根 README）。
- 扩展 fork 用户约定：`main` 分支允许修改根目录 `README.md` 和 `assets/docs/`（README 不足以说明项目时存放补充文档与素材）。
- 新增 `assets/docs/` 目录约定：上游 main 只保留空目录 `.gitkeep`，内容文件仅存在于 fork；使用方法规范写入 AGENTS.md「给 fork 用户」约定。
- CI 文档迁移：`docs/software-design/CI.md` 从本分支移除，迁至 `ci/build-firmware` 分支并改名为 `docs/software-design/CI-build-and-release.md`。
- 补充 `main` 分支策略说明：解释 `main` 保持干净的两大原因（与上游同步无冲突 + 多小项目按分支整理）；例外——执意 main 开发需停用 CI 自动同步；提醒 fork 用户默认 action 关闭需手动启用（此条为整个 CI 的通用要求，统一写入 AGENTS.md）。
- 文档拆分：将 `AGENTS.md` 按主题拆为公共文档——新增 `docs/contribution/`（doc-conventions.md、commit-and-pr.md）与 `docs/development/`（build-and-test.md、coding-conventions.md），新增 `docs/fork-guide.md`；`AGENTS.md` 精简为简介 + 项目概述 + 必读文档索引。
- 同步更新索引：`docs/software-design/README.md`、`README.en_US.md` / `README.zh_CN.md` 的 `docs/` 目录说明。
- 参考 cindy 仓库文档组织完善索引：新增 `docs/README.md` 根总索引；AGENTS.md 规则索引按触发场景改写（附触发条件）；`docs/contribution/` 与 `docs/development/` 的 README 补充收录标准。
- 引入社区治理文档（参照 cindy 改写，放仓库根目录）：新增 `CONTRIBUTING.md` / `.zh_CN.md`（贡献指南，针对 ESP-IDF/AI agent/fork 场景改写）、`CODE_OF_CONDUCT.md` / `.zh_CN.md`（贡献者公约）、`SECURITY.md` / `.zh_CN.md`（安全报告流程）、`SUPPORT.md` / `.zh_CN.md`（支持渠道）；AGENTS.md 与 docs/README.md 同步引用。
