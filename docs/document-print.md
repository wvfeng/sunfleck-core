# DocumentView 分页预览和 Windows 打印

先从已加载的 `DocumentView` 创建分页快照。纸张宽高和四边页边距使用整数 DIP，96 DIP 等于一英寸。快照的 DPI 决定每页的像素数，允许范围为 96 到 600。预览和打印使用同一个快照，打印时不再根据窗口尺寸或打印机重新断行。

### C++ 调用

```cpp
auto pages = article.paginateDocument(sunfleck::documentPageSettings(794, 1123, 48, 96));
auto preview = pages.render(0);
auto width = pages.width();
auto height = pages.height();
```

`render` 返回从上到下排列的不透明 RGBA 像素。空白文档有一页。页号从 0 开始，读取、渲染和打印都在创建快照的线程执行。C 调用方通过 `ui_document_paginate` 创建快照，使用 `ui_document_pages_info` 取得页数和像素尺寸，给 `ui_document_pages_render` 提供至少 `width * height * 4` 字节。完成后调用一次 `ui_document_pages_destroy`。

### C# 调用

```csharp
using var pages = article.PaginateDocument(new DocumentPageSettings(Dpi: 144));
var buffer = new byte[checked(pages.Width * pages.Height * 4)];
for (int page = 0; page < pages.Count; ++page)
{
    pages.Render(page, buffer);
    // 在复用 buffer 之前显示或复制当前页的 RGBA 数据。
}
```

`PaginateDocument()` 默认使用 794 × 1123 DIP、四边各 48 DIP、96 DPI。`pages.Render(0)` 可以直接返回新数组。对指定队列调用 `pages.Print(printer, title)` 打印全部，或调用 `pages.PrintRange(1, 2, printer, title, outputPath)` 打印第 2、3 页。传入的字符串不能含有内嵌的空字符。

### 排版与资源边界

- 快照持有文档内容及打印排版。窗口尺寸、滚动、选择、重新加载和关闭原应用都不会修改已捕获的内容。使用白纸浅色样式，省略阅读器的复制按钮、选区和滚动条。按需渲染单页，可复用缓冲区。
- 扣除页边距后，宽高各至少 32 DIP。换算后每个轴最多 8192 像素，每页最多 16,777,216 像素。高 DPI 下需同时核对纸张尺寸和像素预算。
- 按完整文字行换页，超宽代码换行，图片按可用区域缩小。Windows 通过 DirectWrite 测量文字行，表格整行换页。单行高于正文区域或列过多时返回参数错误，请增大纸张或缩小内容。
- 非 Windows 后端沿用自身文字测量，表格按制表符和文字行换行。替换线程字体资源后请重新分页，旧快照渲染可能返回 `UI_ERROR_INVALID_STATE`。跨平台页数与字体、排版后端有关。

## 打印到文件

Windows 需要安装相应的打印队列。以下调用把第 1 页交给 Microsoft Print to PDF。输出路径使用 UTF-8，父目录须已存在，目标必须是尚不存在的绝对路径。

```cpp
pages.printRange(0, 1, "Microsoft Print to PDF", "报告预览", R"(C:\Reports\preview.pdf)");
```

框架在目标目录中新建临时子目录，打印到其中的新文件。驱动返回后，框架最多等候 30 秒，直到能够独占读取非空输出，再将文件移动到指定位置。移动操作拒绝覆盖已有文件。如果另一个进程抢先创建同名文件，打印调用失败并保留对方的文件。输出格式由驱动决定，修改扩展名不会转换格式。

## 指定实体打印机

在用户确认打印后，传入已选择的队列全名并省略输出路径。`pages.print(queueName, "报告")` 发送全部页面。`pages.printRange(1, 2, queueName, "报告")` 发送第 2 页和第 3 页。C 接口为 `ui_document_pages_print(pages, printer, title, output_path, start, count)`。队列名和作业标题均为非空 UTF-8 字符串，`count` 必须为正数且整个范围须在快照内。

调用不会回退到系统默认打印机。Microsoft Print to PDF 和使用 `PORTPROMPT:` 或 `FILE:` 端口的队列必须给出输出路径，以免弹出文件选择框。打印采用队列默认纸型和方向。框架按打印机的横纵 DPI 计算实际尺寸，将包含页边距的完整页面等比缩放、居中放入可打印区域。纸型或可打印区域的长宽比不一致时会留下额外白边。输出是栅格页面，PDF 中的文字没有独立的可搜索文本层。

打印是同步操作，驱动和队列可能阻塞调用线程。实体打印返回成功表示驱动接受了作业，仍需从队列或设备确认实际出纸。打印过程中遇到错误时，框架会尝试中止尚未结束的作业。非 Windows 平台对有效打印请求返回 `UI_ERROR_UNSUPPORTED`。

## 验收

`tests/document_print.cpp` 不带参数时只校验参数、页范围和线程归属，不向队列提交作业。在 Windows 上手工给测试程序传入一个尚不存在的绝对 PDF 路径，可以验证文件输出。测试只使用 Microsoft Print to PDF，并核对驱动名和文件端口，不能指定其他打印机。

```powershell
$path = Join-Path $env:TEMP ("sunfleck-" + [guid]::NewGuid() + ".pdf")
& .\document_print_test.exe $path
if ($LASTEXITCODE -ne 0) { throw "打印测试失败" }
pdfinfo $path
```

安装版 C# Consumer 支持通过 `dotnet Consumer.dll --document-pdf <新文件的绝对路径.pdf>` 验证相同文档和页范围，并检查重复输出到同一路径会被拒绝。两种测试应在同一环境使用不同路径。

原生测试输出快照的第 2 页和第 3 页，校验 PDF 文件头和结束标记。`pdfinfo` 应显示两页。可以再用 PDF 查看器核对段落编号递增、文字朝向和页边距。常规测试及构建不需要安装 PDF 检查工具。
