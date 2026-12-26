# Microsoft Fluent System Icons

Sunfleck 1.3.0 内置 100 个 Regular 图标。[名称表](names.txt) 按 SDK 名称和上游文件名列出 101 个标识符。`Close` 与 `Dismiss` 共用图形。名称区分大小写。SDK 编译时已包含图标轮廓，应用可离线使用，无需安装字体或注册内置资源。

## Fleck 用法

```xml
<StackPanel Orientation="Horizontal" Spacing="8">
  <Icon Source="Settings" Foreground="#1976A3" VerticalAlignment="Center"/>
  <Button Icon="Save" Content="保存" Appearance="Primary"/>
  <ToggleButton Icon="Pin" Text="固定"/>
  <Button Icon="Refresh" AccessibleName="刷新列表" ToolTip="刷新列表"/>
</StackPanel>
```

- 单独使用的 `Icon` 通过 `Source` 指定图标。内置图标跟随前景色、主题与 DPI。默认尺寸在普通和紧凑密度下分别为 20 和 16 个逻辑像素。可指定 `Width`、`Height` 和 `Stretch`。
- `Button.Icon` 和 `ToggleButton.Icon` 与文字共享前景色和交互状态，间距为 6 或 4 个逻辑像素。图文组合默认居中，设置 `FlowDirection="RightToLeft"` 时图标排在文字右侧。
- 纯图标命令的自然尺寸分别为 36 × 36 和 28 × 28。请为这类命令提供有意义的本地化 `AccessibleName`。需要自定义内容树时，在子树中放置 `Icon`，移除按钮上的 `Icon` 属性。
- 应用图像使用 `app:` 前缀。例如调用 `ui_app_register_image_rgba(app, "app:Brand", rgba, width, height)`，然后指定 `Source="app:Brand"` 或 `Icon="app:Brand"`。完整键名必须一致。图像保留原色，缺少资源时保留布局位置，注册或替换后下一帧可显示。

## 来源和许可

图标来自 Microsoft [@fluentui/svg-icons 1.1.348](https://www.npmjs.com/package/@fluentui/svg-icons/v/1.1.348)。
[上游提交](https://github.com/microsoft/fluentui-system-icons/tree/953b27cf2619d09f10a700ab48f11f423140e1aa)
的 MIT 许可见源码目录 `LICENSE` 或安装目录 `share/sunfleck/licenses/Microsoft-Fluent-System-Icons-LICENSE`。分发含这些图标的库、应用或衍生资源时，请同时附上该许可。

使用对应的 16、20 两套原生路径。`Power` 与 `SaveAs` 在该包中缺少 16 像素版，其紧凑图形由 20 像素版等比缩放生成。

## 构建和验证

编译 SDK 直接使用已生成的 `icons.inc`。运行时仅在首次绘制所需图标时栅格化。每个绘制线程按图标名称、逻辑尺寸和设备像素尺寸缓存最多 128 张单通道蒙版，按插入顺序淘汰。改变颜色时复用蒙版。单边上限为 160 像素，更大尺寸在绘制时缩放。所有蒙版的像素数据上限为每线程 3.125 MiB，不包括容器及临时内存。

源码目录的 `generate.py` 使用 Python 3 标准库校验上游包 SHA-512、SVG 尺寸、viewBox 和路径格式。它将轮廓以 1/1024 逻辑像素为单位写入 `icons.inc`。在 Core 根目录可执行以下核对，第二条需要事先准备[上游发布包](https://registry.npmjs.org/@fluentui/svg-icons/-/svg-icons-1.1.348.tgz)。

```sh
python3 tools/development/fluent-icons/generate.py --check
python3 tools/development/fluent-icons/generate.py --check --archive out/svg-icons-1.1.348.tgz
```

省略 `--check` 可重新生成轮廓和名称表。使用 `--archive` 时也会重新提取 `paths.json`。

在已配置的测试构建目录中执行以下命令。最后一条会生成 192 DPI 下正常与紧凑密度、深色与浅色共四张预览图，多配置生成器需使用对应配置的可执行文件。

```sh
cmake --build . --target fluent_icons_test
ctest -R "^fluent_icons$" --output-on-failure
./fluent_icons_test preview
```
