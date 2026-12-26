# 可复现性能基线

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
