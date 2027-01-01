# Sunfleck Core

C11 API、C++20 UI 框架、C# 绑定、Fleck 编译器、五套内置主题与桌面及 Wasm SDK。

- [构建与测试](docs/building.md)
- [自定义属性、路由事件与动态子节点](docs/dynamic-controls.md)
- [1.3.5 版本说明](docs/release-1.3.5.md)
- [安装式 SDK](docs/sdk.md)
- [SDK 分发与跨仓库发布顺序](docs/distribution.md#跨仓库发布顺序)
- [架构](docs/architecture.md)

开发时可以用 [Sunfleck 工作区](https://github.com/wvfeng/sunfleck-workspace) 同时打开文档、示例和开发工具。Git 标签 `v*` 触发 SDK 发布。

## 日期和数字的地区设置

DatePicker、Calendar 和 NumericBox 可以继承应用地区，也可以在控件上单独设置。未设置地区时，日期输入沿用 `yyyy-MM-dd`，星期标题默认显示中文。显式指定的首日和小数分隔符优先。详见[地区设置](docs/regional-settings.md)和[升级说明](docs/sdk-migration.md)。
