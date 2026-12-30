# Apple Silicon 整合记录

适用于 Steam 版 Victoria 3 1.15.3（build 27028128，arm64）单机。见[编译和启动](../README.md)与[移植进度](PORTING.md)。

## 来源与范围

[NoFires 的 Windows 版](https://github.com/NoFires/victoria3-performance-improvement)提供了优化思路及原始队列索引。Ziyang-Xu 的 [PR #19](https://github.com/NoFires/victoria3-performance-improvement/pull/19) 由提交者关闭，未合入上游。这里保留了该 PR 和[后续分支至 d5f5c62](https://github.com/Ziyang-Xu/victoria3-performance-improvement-apple-silicon/tree/d5f5c624921dbf1f80ca55a4a303d0877b36a45c)的提交历史。后续分支已包括载入修复、并行投资评分、人口、移民、军队及其他优化。整合分支还包含 [macOS 只读计时器](https://github.com/NoFires/victoria3-performance-improvement/pull/22)。代码和文档沿用[仓库许可](../../LICENSE)。

## 同一函数只接管一次

- 商品查询沿用 `db_access`、`goods` 和 `prestige_cost`。每次读取当前事务层的数据库。数量位已置位时额外检查数组指针和长度，发现异常回到游戏函数。特色商品条目数为零时直接返回零。没有跨日复用价格或经济结算结果。
- `queue_valid` 只注册一套实现。开启 `V3PERF_QUEUE_INDEX=1` 后，V3Pace 在单次建造校验中索引国内和外资订单，缓存建筑上限及建造条件。有效性翻转后更新数量、使旧结果过期。嵌套校验、未知调用点或索引容量不足时交还游戏。保留原版校验和分配顺序。
- `V3PERF_ADAPTIVE=1` 复用 `pace` 和 `frame_pace`。最高速读档预热 16 个 tick，沿用 1.5 秒无输入门槛。tick 进行至少 250 ms 或上一帧耗时至少 25 ms 时，允许将画面间隔延长到 100 ms。单个 tick 达 1 秒就取消额外延长。默认间隔为 50 ms。为避免过度限帧，没有采用 150 ms 上限。
- `V3PERF_ISQRT_MEMO=1` 针对 Mac 的 `isqrtB(fixed_int64 const&)`。Windows 的整数开方与 Mac 定点迭代停止条件不同。每线程存放 1024 个输入和原版返回值，命中时核对完整的 64 位输入。发生冲突时重新计算。没有替换取整规则。

## 单机短测

使用同一份无模组观察局的副本。每次新建独立用户目录，窗口模式、月度自动存档、关闭退出存档。原版和整合版均从 1870 年 12 月 1 日推进至 1871 年 1 月 2 日。只比较同日存档与原版函数返回值。并发负载、强制无输入和抽检开销使这组数据不适合推算提速。

第一轮打开三个实验开关和 `V3PERF_PACE_ALWAYS=1`，对下列模块设置 `V3PERF_SHADOW=97`。日志每 10 秒汇总一次。以下为末次报告，均未报告差异。

| 模块 | 记录的原版对照数 |
|---|---:|
| 商品数量 | 907,937 |
| 数据库与索引 | 893,983 |
| 特色商品比例 | 8,619 |
| 建造队列 | 42 |
| 定点开方 | 6,617 |

开方共调用 695,018 次，复用 642,594 次，命中率 92.46%。扩展队列处理了 383 次校验，包含 35 次投资方查询、1,301 次上限命中和 1,315 次建造条件命中。记录了 25 次延长渲染间隔的轮询。这些数字只说明路径被使用。本局没有覆盖非空特色商品计算。

`mac/scripts/compare_runs.py` 比较 1871 年 1 月 1 日的文本自动存档，忽略校验头、现实时间戳、提示框序号及地址。原版和第一轮整合版的其余内容一致。

第二轮用提交 `906590d` 的构建，将抽检改为 `V3PERF_SHADOW=1` 和 `V3PERF_SHADOW_ONLY=queue_valid,isqrt_memo`，逐次核对队列与开方缓存。最后一份周期报告记录 1,560 次队列核对和 567,632 次开方核对，未见差异。报告后还有数秒未汇总。第二轮自动存档也通过相同比较，三次均记录到完全相同的 128 个 tick 日期。

**已知限制**　三个进程读取同一输入存档时各报告 804 条 `Failed to read key reference`。去掉时间戳后，这批信息逐条相同。三次均在达到终点、写完存档并从游戏切回空状态后发生 `mutex lock failed: Invalid argument`，进程退出码为 -11。原版也复现，原因未定位。尚未验证长期稳定性、所有模组组合或多人游戏。

## 复核办法

在仓库根目录执行 `sh mac/build.sh` 和 `python3 -B mac/scripts/play.py --check`。使用 [bench.py](../scripts/bench.py) 在游戏空闲时回放同一份本地存档，保持模组、DLC 和设置相同。以下示例使用 1870 年 12 月 1 日存档，其他日期需相应调整终点。将 `SAVE` 设为存档路径。

```sh
python3 mac/scripts/bench.py base --save "$SAVE" --start 1870.12.2 --days 30 --until 1871.1.2 --autosave monthly --arg=-windowed
python3 mac/scripts/bench.py combined --save "$SAVE" --start 1870.12.2 --days 30 --until 1871.1.2 --autosave monthly --arg=-windowed \
  --dylib dist-mac/libv3perf.dylib --env V3PERF_PACE_ALWAYS=1 \
  --env V3PERF_QUEUE_INDEX=1 --env V3PERF_ADAPTIVE=1 --env V3PERF_ISQRT_MEMO=1 \
  --env V3PERF_SHADOW=97 --env V3PERF_SHADOW_ONLY=queue_valid,goods,db_access,prestige_cost,isqrt_memo
```

将两次输出的运行目录分别赋给 `BASE` 和 `COMBINED`，运行 `python3 mac/scripts/compare_runs.py "$BASE" "$COMBINED"`。核查运行日志中的 `active features`、`queue_index on=1`、各模块的非零核对数和差异数。每次运行都应单独检查退出状态。请勿上传存档、完整日志或个人路径。
