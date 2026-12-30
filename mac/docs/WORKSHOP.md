# 工坊模组与 Apple Silicon 性能测试

适用于 Steam 1.15.3 单机。工坊模式会读取启动器已启用的模组，按内容选择两项实验优化。它不订阅、修改或重排模组，也不改写启动器配置。切换组合前请保留一份手动存档。

## 启动和退出实验模式

在仓库根目录运行 `sh mac/build.sh`。先在官方启动器选好组合，关闭游戏后运行以下命令。

```sh
mac/Workshop.command --check
mac/Workshop.command
```

第一行仅预览。第二行也可以在 Finder 双击 `mac/Workshop.command`。用 `python3 mac/scripts/play.py` 启动基础版，从 Steam 正常启动可完全绕开此补丁。

- 只有全部模组声明的版本都覆盖 1.15.3 时才自动加开实验选项。未声明、格式未知或声明旧版时不额外开启。模组缺失、元数据损坏、名称或 ID 重复、声明的依赖未启用时，工坊模式停止启动。已有环境变量优先。
- `V3PERF_GRAIN=1` 在 AI、人口、商品、建造、脚本或事件类模组下启用。基于 [Ziyang-Xu 的多核调度](https://github.com/Ziyang-Xu/victoria3-performance-improvement-apple-silicon/commit/c2d151f5dd0b519673a0105a7b9bdb4fb6d4927c)，按上次总耗时和任务集中程度选择每线程 4、8、12 或 24 块。首次运行、规模变化、负载集中时保留原有细分。AI 目标仍逐个分配。设置 `V3PERF_GRAIN=0` 仅关闭新策略，`V3PERF_OFF=balance` 关闭整个多核模块。
- `V3PERF_WIDE_NEEDS=1` 在含 `common/pop_needs` 目录的组合下启用。将单项人口需求的候选条目上限由 32 扩到 128，超过上限仍交给游戏。仅当分子与总供给都未变时复用同一次估值中的旧份额。零供给仍应用最低份额。此功能不改变引擎的商品总数限制。设置 `V3PERF_WIDE_NEEDS=0` 恢复原有实现。
- 这些条件用于选择测试对象。目录、版本、声明的依赖和同名文件均无法单独证明兼容性。模组定义覆盖、脚本逻辑冲突、未声明的依赖、载入顺序仍需结合实机日志判断。

## 现代剧本

Cold War Era 和 UNIPOLAR 不自动启用短任务分组。这两个模组的单独配置、实际测试结果和限制见[现代剧本对照](MODERN.md)。`--strict-mods` 会在启动日志轮换之前读取实际加载的名称和顺序。启动日志仍在时，两份观察结果必须一致。

## 盘点与复核

```sh
mkdir -p .local
python3 -B mac/scripts/workshop_report.py .local/workshop.html
python3 -B mac/scripts/workshop.py --inventory
python3 -B mac/scripts/workshop.py
```

第一份报告可离线搜索和筛选。第二个脚本默认输出当前组合、同名定义、依赖、文件摘要和候选开关。保留报告在本机。可用 `--workshop` 指向其他 Steam 库。自动还原仅支持带可读元数据的文本存档，二进制存档需先在游戏内另存一份文本测试档。无法唯一匹配名称时停止，不猜测同名模组。导出使用当前配置中的禁用 DLC 清单，需自行确认与原档一致。

下例使用从 1836 年 1 月 1 日开始的文本测试档，`SAVE` 是该存档路径。选用新的输出文件名。游戏空闲时依次运行两局。其他开局日期需同步修改测量窗口和终点。

```sh
python3 -B mac/scripts/workshop.py --save "$SAVE" --export .local/test-playset.json
python3 -B mac/scripts/bench.py ref --strict-mods --save "$SAVE" --content .local/test-playset.json \
  --start 1836.1.2 --days 30 --until 1836.2.3 --autosave monthly
python3 -B mac/scripts/bench.py trial --strict-mods --save "$SAVE" --content .local/test-playset.json \
  --start 1836.1.2 --days 30 --until 1836.2.3 --autosave monthly \
  --dylib dist-mac/libv3perf.dylib --env V3PERF_GRAIN=1 --env V3PERF_WIDE_NEEDS=1 \
  --env V3PERF_SHADOW=97 --env V3PERF_SHADOW_ONLY=substitution
python3 -B mac/scripts/compare_runs.py "$REF_DIR" "$TRIAL_DIR"
```

最后一条命令使用前两局各自输出的运行目录。严格模式会核对输入存档、模组名称与顺序、声明的依赖、游戏实际加载记录、选定定义文件摘要、DLC 配置、计时窗口、终点、补丁激活、抽检异常、去掉时间前缀的错误日志及最终自动存档。摘要覆盖 common、events、map_data、history、decisions、gui 和 .metadata 中的 txt、gui、json、csv 文件，不包含所有资产。缺失关键日志时无法通过严格检查。进程退出状态单列，存档一致不代表正常退出。性能比较需另跑关闭抽检的交叉测试。

## M5 Pro 单机验证

两项实验优化均在基础调度合入后开发。窗口模式、月度自动存档、AI 接管，独立用户目录，测量期间不同时运行第二个游戏进程。以同一文本存档回放，对比时忽略校验头、现实时间戳与提示框标识。此处的游戏日按计时窗口计算，月初存档可能比计时终点早一天。

| 1845 年双模组，120 天 | 耗时（秒） | CPU 时间（秒） |
|---|---:|---:|
| 无补丁 | 18.41 | 107.1 |
| 合并多核调度后，第一轮 | 16.02 | 77.7 |
| 加两项实验优化，第一轮 | 13.31 | 79.9 |
| 加两项实验优化，第二轮 | 13.08 | 79.7 |
| 合并多核调度后，第二轮 | 13.05 | 78.3 |

使用 Pre-Determined Policies 与单国建造增强的本地组合。四次补丁运行都开启 `V3PERF_DIAG=1` 和 `V3PERF_PACE_ALWAYS=1`。五次记录的 488 个 tick 日期、实际模组列表、去掉时间前缀的错误日志及 5 月 1 日自动存档一致。第一轮实验版在一次周期报告中累计减少 294,660 个任务块。两轮平均耗时 14.535 → 13.195 秒，CPU 时间 78.0 → 79.8 秒。两轮结果波动很大，第二轮实验版慢 0.03 秒。这个样本不足以确认稳定增益或区分两项各自的贡献。基础版默认保持关闭。

另用 Pre-Determined Policies 与工坊 Hardened AI 1.15 的 1836 年存档做了 30 天严格模式回放，模组、定义摘要、错误日志和 2 月 1 日存档一致。该组以验证为目的，抽检存在额外开销。

Community Mod Framework 1.68.1 与 Morgenroete 2.9.2 Zeppelin 的组合从同一份新建的 1836 年 2 月 1 日存档回放，计时 28 天。使用严格模式，定义摘要、加载顺序、tick 日期、错误日志和 3 月 1 日存档一致。补丁端记录到至少 4,096 次商品替代计算抽检，未见差异。此计数包含常规长度的需求，不能证明实机出现了超过 32 个候选的单项需求。离线随机测试覆盖了 33 至 128 条、重复商品、跨位图边界及 129 条回退。

这两个短窗口各跑了一次无补丁与一次实验版，分别为 4.80 → 3.44 秒和 4.65 → 3.72 秒。两组实验版均开启了抽检，未单独跑基础调度版。不可将这两组差值归给新开关。

**已知限制**　三个组合的无补丁进程和补丁进程均在跑到终点后报 `mutex lock failed: Invalid argument`，退出码 -11。部分原始输入已有读档告警，例如 1845 年组合有 208 条键引用读取失败，两侧一致。当前证据只支持上述短窗口中的模拟结果一致，无法确认正常退出、长期稳定性或其他模组组合。
