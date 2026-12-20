界面代码位于 `quickshell/`

| 目录 | 内容 |
|---|---|
| `Common/` | 设置、主题、全局状态和通用工具 |
| `Services/` | 系统服务与业务逻辑，例如媒体、歌词、网络、插件服务 |
| `Modules/` | 主要界面模块，例如 `DIsland/`、`DBar/`、`DDash/`、`Dock/`、`Notifications/` |
| `Modals/` | 设置窗口、启动器、文件选择器等弹窗 |
| `Widgets/` | 多个模块共用的 QML 组件 |
| `PLUGINS/` | 插件示例 |
| `Shaders/`、`native/` | 着色器和原生扩展 |
| `tests/` | QML 和 JS 逻辑测试 |


入口是 `quickshell/shell.qml`

桌面挂件按屏幕独立保存。`desktopWidgetInstances` 中每个实例的 `screenName`
是所属显示器的连接器名称；`config.displayPreferences` 保留单屏偏好，兼容插件。
右键编辑、新增和复制都围绕所属屏幕进行，锁屏和登录屏继续使用原来的多屏模型。

`DesktopWidgetRegistry` 等设置、session 和显示器加载后，调用
`Common/DesktopWidgetScreens.js` 拆分旧的 All displays 或多屏实例。
原 ID 留给一块屏幕，其他屏幕使用稳定的新 ID，复制配置、分组和完整位置映射，
并展开背景堆叠顺序。位置先保存，新实例随后保存；`positionSourceId` 用于在
两份文件写入中断时恢复缺失的位置。旧 `_synced` 坐标保留原有编码，
它在各个独立实例中不再共享。迁移可重复执行，也适用于加载旧配置档案。
离线屏幕的已存位置保留；暂时无法辨认的屏幕记录在重连后再解析。

