# TextBox 编辑

`IsReadOnly` 默认为 `false`。设为 `true` 后仍可聚焦、移动光标、选择和复制，用户编辑、粘贴、清空、拖入文本以及撤销重做均被阻止。应用仍可设置 `Text` 或从绑定源刷新内容。单向绑定不自动启用只读。

`MaxLength` 默认为 0，表示不限长度，可设为非负的 32 位有符号整数。长度和选区都按 UTF-16 代码单元计算。选区替换为新输入腾出容量，并保留选区后的文本。粘贴超长内容会在编辑器识别的文本簇边界截断。如果首个文本簇都无法容纳，保留原选区和内容。设置限制、程序赋值和刷新绑定源都不会截短已有值。

## 编辑和历史

C++ 使用 `Node::replaceSelection`、`canUndo`、`canRedo`、`undo`、`redo` 和 `clearUndo`。C# 使用 `Node.ReplaceSelection`、`CanUndo`、`CanRedo`、`Undo`、`Redo` 和 `ClearUndo`。先查询是否可以执行，当前不可执行时直接调用会返回 `UI_ERROR_INVALID_STATE`。清空历史会同时清除撤销和重做记录。

快捷键为 Ctrl+Z、Ctrl+Y 和 Ctrl+Shift+Z。每次提交保存增删片段、前后选区和方向，最多保留 100 步，历史文本片段合计不超过 1 MiB。单次修改超过上限时清空历史。撤销后继续编辑会清除重做分支。外部赋值改变正文时重置历史。历史回放恢复原有内容，可以还原超过后来长度限制的值。`PasswordBox` 不保存编辑历史。

输入法预览保留完整候选文本，不写入绑定源，提交时才应用长度限制并记录一次编辑。修改、撤销和重做沿用现有的 `PropertyChanged`、`LostFocus` 或 `Explicit` 写回策略。宿主从 `ui_host_text_get_options` 查询只读与长度策略，提交后重新读取实际正文和选区，即使超长输入未改变版本号也需同步。
