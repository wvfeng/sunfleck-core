# Sunfleck SDK 1.3.3

Windows 11 上的 Dock 主窗和浮窗改用桌面窗口管理器（DWM）绘制外框。系统统一处理边框颜色、圆角和贴靠或最大化时的方角。Sunfleck 保留自绘标题栏、窗口按钮、拖动和边缘缩放。

默认边框颜色跟随系统。主题可以通过 `dock.window_title.border` 指定颜色，高对比度模式下使用系统默认色。系统不支持原生边框颜色属性时，Sunfleck 保留自绘外框。

API 仍为 v5，Fleck 资源仍为 v16。已有页面无需修改。

[从 1.3.2 升级](sdk-migration.md#从-132-升级到-133) · [上一版说明](release-1.3.2.md)
