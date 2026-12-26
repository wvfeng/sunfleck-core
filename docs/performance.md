# 可复现性能基线

## 1.3.0 启动与测量对照

从标签导出基线源码，在同一台机器上用相同的 Release 编译选项和渲染后端构建、安装各版 SDK。用同一份 `tests/performance` 源码分别链接各自的安装目录。公开接口程序保持 800×600 绑定场景。额外传入 `-DSUNFLECK_LAYOUT_SOURCE=<与该 SDK 完全匹配的 Core 源码目录>` 可构建内部测量程序，切勿混用私有头文件和其他版本的库。

```powershell
cmake -S tests/performance -B out/p130 -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=<安装目录>" "-DSUNFLECK_LAYOUT_SOURCE=<当前 Core 源码>"
cmake --build out/p130
python tools/sdk/compare-startup.py out/perf.json out/p120 out/p121 out/p130 --runs 30
```

最后一个目录是候选版。每个场景每版启动 30 个独立进程，轮换所有执行顺序，保留哈希、原始样本、P50 和最近秩 P95。绑定首帧从创建 App 计至第一次 CPU 软件帧，包括页面加载与布局。布局程序使用 10、100、500 个名称各异的中英文按钮，计时从构造完树后首次调用 `measure_tree_height` 开始，包含首次字体初始化。横向 StackPanel 会测量所有命令的自然宽度。随后在 960 和 1280 间切换宽度，预热 5 次、采样 50 次，并断言缓存复用。此项不含排列、光栅化和上屏。

首帧 P50 / P95 的回退门限为 5% / 10%，首次测量 P95 为 10%，其余指标沿用 15% 的复测线。超限返回非零，需保留原始输出，排查同机负载并复测。禁止用单个最快进程替代整组结果。可用 `--only bindings` 或 `--only layout` 做针对性复测。在 Windows 或 Linux 上，`--cpu 4` 将本次采集程序和子进程固定在逻辑处理器 4，减少不同核心调度带来的波动。请单独报告固定核心与默认调度的数据。首帧数据不包含进程创建、GPU 显示或物理屏幕呈现时间。

还可以将 P0 构建与新候选一起比较。四版用不同名称的目录，按四次为一组轮换顺序，建议每版至少 36 个独立进程。每次构建保留对应的私有布局程序，新增的公开接口程序可与历史静态库链接。

```powershell
python tools/sdk/compare-startup.py out/start.json out/p120 out/p121 out/p130 out/p1 --cpu 4 --runs 36
python tools/sdk/compare-startup.py out/commands.json out/p120 out/p121 out/p130 out/p1 --only commands --cpu 4 --runs 36
python tools/sdk/compare-startup.py out/icons.json out/p1 --only icons --cpu 4 --runs 36
python tools/sdk/compare-startup.py out/window.json out/p120 out/p121 out/p130 out/p1 --only window --cpu 4 --runs 36
```

- `commands` 在 1280×800 软件帧上测空面板和既有普通命令页。`icons` 依次测 100 个 Save、100 种不同图标、带有分组及收纳的 CommandBar 页面。每个进程首先测创建 App 至第一次 Poll，随后预热 5 次并报告 50 个重载 Fleck 的软件刷新帧。刷新包含 XML、建树、布局和绘制。不同页面之间的时间差不能单独归因于缓存或栅格化。
- `window` 仅供可交互的 Windows 桌面运行。每个样本会短暂打开一个不激活的原生软件窗口，记录 App 创建至首个 WM_PAINT 返回且 GdiFlush 完成的时间，并另记第一次 Poll 后 DwmFlush 返回的累计时间。记录视口像素、DPI 和激活状态。不包括进程加载、物理扫描输出或 GPU 渲染器的完成时间。
- `fluent_icons` 单元测试验证名称、覆盖率、固定容量、无图标页面和深浅色复用。缓存按线程首次绘制时创建，最多 128 个遮罩，每个最多 160×160 个覆盖率字节。颜色不进入缓存键。图标数据是编译期常量。更新上游资源时依照 `tools/development/fluent-icons/README.md` 复核清单和许可。

对比 Windows 首帧时，给所有版本使用相同的桌面会话、进程权限和字体访问条件。受限进程首次取得系统字体集合的耗时可能远高于普通桌面程序，即使它们返回相同的字体族和字宽。勿把两种环境的样本混用。窗口基准和无窗口基准均需核对这点。

```powershell
python tools/sdk/compare-startup.py out/window-desktop.json out/p1 out/p2 out/perf --only window --cpu 4 --runs 156 --context Win32-desktop --settle-ms 15
python tools/sdk/compare-startup.py out/bar-desktop.json out/p1 out/p2 out/perf --only icons --size 4 --cpu 4 --runs 96 --context Win32-desktop --settle-ms 15
```

`--context` 是调用者记录的环境名，工具不会自动检测或提升权限。`--settle-ms` 在启动每个进程前统一留出间隔，默认值为 0，间隔不计入首帧。采集器记录每次启动前的 UTC 时间，便于对照负载日志。追加样本时必须保持环境名和间隔一致。请在编译和其他性能程序结束后再开始采集。

排查首帧时也要测首次输入。Windows 的空文本框不需要字素分割，ASCII 和基本汉字或扩展 A 只需在 DirectWrite 字形簇位置中排除 CRLF 内部的边界。混合输入包括组合字符、变体选择符或 emoji 时，首次调用 ICU 仍会产生初始化成本。应分别记录首帧、首次文本提交到渲染完成的时间和同一进程内的总时间，不能将各阶段 P95 相加。

短样本的 P95 易受单次抖动影响。若首批使用 `--cpu 4` 写入 `out/final.json`，可保留原始结果并给 500 个命令的场景每版追加 120 次。工具检查构建哈希、平台、处理器和原有样本的完整性，再把所有匹配样本写入独立的汇总文件。

```powershell
python tools/sdk/compare-startup.py out/layout500.json out/p120 out/p121 out/p130 --cpu 4 --only layout --size 500 --extend out/final.json --runs 120
```

## Windows 长文本编辑

使用 Windows x64 Release SDK。参数 `3` 与 `900` 按行生成合成日志。`wrap` 与 `single` 将同样的 900 条消息用空格连接，生成 80,999 字节、无硬换行的段落，分别测量自动换行和强制单行。指定与静态库匹配的 `SUNFLECK_LAYOUT_SOURCE` 后，输出还包括命中点峰值 `maxScrollStops` 以及启动、滚动、选择和追加各阶段的 DirectWrite 布局缓存未命中计数。`layouts` 是创建次数，`maxUnits` 和 `totalUnits` 分别是单次最大和累计送入布局的 UTF-16 单元数，阶段计数含预热。

```powershell
cmake -S tests/performance -B out/performance -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=<SDK 安装目录>" "-DSUNFLECK_LAYOUT_SOURCE=<匹配的 core 源码目录>"
cmake --build out/performance --target sunfleck_long_editor
out/performance/sunfleck_long_editor.exe 3
out/performance/sunfleck_long_editor.exe 900
out/performance/sunfleck_long_editor.exe wrap
out/performance/sunfleck_long_editor.exe single
```

测试使用 1200×300 的固定高度软件视口，记录创建 App 至首帧的耗时。每项预热 2 次、采样 10 次，输出单位为毫秒。长多行在中段和末尾之间滚动，单行在末尾与距末尾 32,768 像素的位置之间往返，短文本无需滚动。所有场景均测量命中、选择和连续追加。程序设置全文时初始光标位于末尾，首帧需要测量到末尾。CTest 的 `long_paragraph` 另测从段首打开时的延迟排版、跨块导航和单次追加工作量。选择与追加包括宿主提交完整 UTF-8 文本、校验选区、光标滚动及绘制。对照时交替运行两版程序，分别统计各场景的中位数和 P95。另用 CTest 的 `long_editor`、`long_editor_input` 和 `dwrite_text` 检查嵌套裁剪、像素和实际缓冲区字节数。

## 模板与行虚拟化

构建下方的基线程序后执行 `out/performance/sunfleck_baseline.exe --templates`。输出六行 JSON，分别测试 ListView 和 DataGrid 的 1 千、1 万、10 万行。各项共享同一个模型，测量集合与可见视图的开销，不包含创建大量独立业务模型的成本。

800×600、96 DPI、无窗口软件渲染。每次滚动 120 像素，预热 5 次后取 50 帧的最近秩 P95。记录填充集合、首次显示、滚动耗时、最大可见及缓存行数、选择字段读取次数与采样私有内存。滚动未移动、未读取字段或生成行数达到 64 时测试失败。单进程内首个场景包含初始化开销。

`sampledPrivateBytes` 取首帧和各滚动帧之后的采样最大值。Windows 使用进程私有提交量，Linux 使用 `/proc/self/smaps_rollup` 中的 Private_Clean 与 Private_Dirty 之和，表示私有驻留页。两种口径只用于各自平台内的比较。无法取得数据时返回 0。

## 独立模型、换源及混合高度

运行 `sunfleck_baseline --stress`。ItemsControl 在 ScrollView 中交替使用 24 和 52 高度的模板，共 1,000 项，检查每个项目选用的模板并单独报告耗时。此项使用完整布局。ListView 和 DataGrid 继续使用固定高度的虚拟行。

每个虚拟列表分别建两组各 1,000 个独立模型。交替换源 64 次，共滚动 1,024 次。前 8 轮用于预热。检查旧焦点对象失效、表格选择清除和旧数据通知隔离。当前回归预算为滚动 P95 不超过 16.67 ms、同时生成行数少于 64、预热后私有内存净增不超过 32 MiB。时间预算按 60 Hz 的一帧设置，内存预算用于捕捉持续增长。请在空闲的 Release 测试机上执行。

## 1.3.0 共享尺寸、标准模板和层级表格

用同一份 `tests/performance` 代码分别链接 P1 和当前 SDK。下列程序均使用公开 API。共享表单和单模板加载的样本可用现有比较脚本采集。

```powershell
python tools/sdk/compare-startup.py out/shared.json out/p1 out/p2 --only shared --cpu 4 --runs 36
python tools/sdk/compare-startup.py out/template.json out/p1 out/p2 --only template --cpu 4 --runs 36
out/p2/sunfleck_grid_rows 10000
out/p2/sunfleck_grid_rows 100000
```

- 共享表单在 40 个 Grid 间共享一列和一行，预热后交替切换焦点及悬停 50 次。记录每帧耗时，在计时区间外用两份检查器快照统计新增测量次数。目标为零次。表单尺寸或数据变更应触发必要的重测。
- 模板测试在全新进程中创建 App，仅计第一次加载带有标准 Action 模板页面的耗时。比较包含 XML、实例化与模板解析，不包含窗口显示和首帧绘制。
- 层级表格在第 13 行放入长值。核对 Auto 列首次 Poll 宽度与稳定后宽度一致，滚走后变窄。固定宽度和 Auto 各自测量 100 次重绘和 100 次滚动。程序还检查业务行身份变化、峰值行数及深度属性读取次数。
- 确认缓存布局开销时保留 `--only layout --size 100` 的原始 50 个样本，在固定机器上用 `--extend` 追加进程。不要将不同源码版本的内部 `ui_node` 头文件与静态库混用。

## 普通绑定与页面刷新

本机基线通过安装后的 SDK 构建 `tests/performance`，与消费应用使用相同公开接口，不依赖框架内部头文件。

```powershell
cmake -S tests/performance -B out/performance -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=<SDK安装目录>"
cmake --build out/performance
python tools/sdk/benchmark.py out/performance/sunfleck_baseline.exe out/performance/baseline.json
```

固定为 Windows x64 Release、Headless CPU、800×600，分别构建 100 与 1000 个绑定文本节点。每个场景启动 5 个独立进程，每进程预热 5 次、测量 50 次。输出保留原始样本、二进制 SHA-256、OS/CPU 和统计值；不同硬件／构建／场景不能直接合并。

| 指标 | 计时边界 |
| --- | --- |
| startupMs | 进程内 App 创建、模型／页面加载至首次软件渲染完成 |
| commandNotifyFrameMs | 公共命令激活、属性通知至 Poll 完成软件帧；不是物理键盘／鼠标到屏幕延迟 |
| refreshFrameMs | 同结构 XML 事务刷新、绑定与软件帧完成；不含磁盘读取或 IDE 监听 |
| idlePollMs | 无修改时 Poll(0) 调度开销 |
| privateLoadedBytes / privateAfterBytes | Windows 进程 private bytes，分别在首次帧后和全部循环后采样；不是 GPU 内存 |
| processWallMs | 整个进程（含所有循环）墙钟时间，用于复现实验总成本，不作为启动耗时 |

大量节点超出可见视口，因此该场景同时包含绑定／树遍历成本和可见区域绘制，不代表 1000 个可见控件。OS 文件缓存不主动清空；首次加载值不是严格冷启动。报告 P95 使用最近秩法，启动与内存仅 5 个样本，尾部判断需增加样本量。

Web 测量使用独立宿主测试，范围见 [Web 回归](web.md#回归与证据)。当前基线没有 GPU 完成时间、物理输入呈现、跨设备或全控件性能承诺；后续优化应在同一环境和场景进行前后对照。

## 比较与验收

性能门禁在交付阶段执行。比较前后源码时，使用同机、同配置、同字体和同负载，记录源码与二进制哈希及原始样本。中位数或 P95 回退超过 15% 时重复测量并分析原因。

2026-11-21 的 Windows x64 Release 验收以同机重建的 `f9e57cd` 安装 SDK 为基线。六组交替顺序的配对测量中，有两组的空闲 Poll P95 单次超限。汇总每种构建、每种规模各 30 个独立进程后，28 个中位数和 P95 均在 15% 门限内。最大回退为 100 节点的空闲 Poll P95，从 4.8 微秒升至 5.2 微秒（+8.3%）。原始样本、各轮差异和最终统计位于 `out/gate-20261121/` 的 `*-perf-*.json`、`performance-gate*.json` 及 `performance-pooled.json`。

历史版本的单批数字不能证明当前版本无回退。有效基线保存在对应候选的输出目录；旧日志或二进制已缺失时重新采集，不继续引用不可复现的通过结论。
