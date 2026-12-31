# Sunfleck Core

C11 API、C++20 UI 框架、C# 绑定、Fleck 编译器、五套内置主题与桌面及 Wasm SDK。

- [构建与测试](docs/building.md)
- [开发版自定义属性、路由事件与动态子节点](docs/dynamic-controls.md)
- [1.3.4 版本说明](docs/release-1.3.4.md)
- [安装式 SDK](docs/sdk.md)
- [SDK 分发与跨仓库发布顺序](docs/distribution.md#跨仓库发布顺序)
- [架构](docs/architecture.md)

开发时可以用 [Sunfleck 工作区](https://github.com/wvfeng/sunfleck-workspace) 同时打开文档、示例和开发工具。Git 标签 `v*` 触发 SDK 发布。

## 后续支持计划

**统一语言与地区设置** 已列入计划，尚未指定发布版本。计划支持应用级默认设置和控件级覆盖，优先处理 DatePicker 与 Calendar 的星期名称、每周起始日和日期格式，以及 NumericBox 的数字格式。C、C++ 和 C# 将采用一致的设置规则。

DatePicker 和 Calendar 默认显示中文星期标题（一、二、三、四、五、六、日），已发布的 1.3.4 使用英文缩写。日期格式仍为 `yyyy-MM-dd`，每周起始日和小数分隔符的配置保持不变。
