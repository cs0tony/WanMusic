# QW Widgets 组件库

页面通过主题、基础控件和复合组件组织界面。

## 0. 分层总览

```
Tokens   QWTheme（token 单例 + 全局 QSS + drawRoundedFrame）
原子     QWButton · QWLineEdit · QWSearchInput · QWComboBox · QWTabBar ·
         QWSwitch · QWSpinBox · QWSlider 系 · QWIconWidget · QWChipButton
复合     QWPopup · QWContextMenu · QWMenu · QWListItem · QWToolTip · QWDialog/QWDialogHost/
         QWTip · QWEmptyState · QWLists（QWListView/QWNavList）·
         QWOverlayScrollBar · QWCoverBox · QWLoadingOverlay · QWQrCode
壳域     AppFont（textFamily/iconFamily 分族）· PlayBarWidget · PlayQueuePanel ·
         TitleBarWidget · PlayerOptionsPopup 等（消费原子/复合件组装）
```

## 1. Tokens 层 —— QWTheme（widgets/controls/QWTheme.h/.cpp）

通过 `QWTheme` 获取深浅主题颜色。`setDark()` 会更新全局样式表和调色板。

- **自绘控件** paintEvent 里 `QWTheme::instance()->color(Role::…)`，并连
  `changed()` 重绘（QWIconWidget/QWChipButton/QWCoverBox 均已内置示范）。
- **常规控件**从主窗继承样式表，独立无父窗口在构造时调用 `QWTheme::instance()->bindWindow(this)`（objectName / `variant` 动态属性
  命中）；token 占位 %1..%19、%21（Press）、%22（CardShadow）。
- **圆角**：一切「填充/描边圆角矩形」用
  `QWTheme::drawRoundedFrame(p, box, radius, bg, borderColor, borderWidth)`
  ——填充法（外环+内底两遍式）等效 CSS 盒边框，宽度处处一致，四边与边宽
  吸附整数物理像素，避免出现边缘亮斑。
  ⚠️ 色参一律显式：`bg` 传 `QColor()`（默认构造 Invalid=黑色全不透明）会误走
  不透明分支黑块；无边框传 `Qt::transparent` + borderWidth 0。
- 主题切换重绘：QSS 命中的控件由 repolish 自动处理；**自绘面控件必须自己
  连 `QWTheme::changed → update`**。

## 2. 基础控件

| 控件 | 要点 |
|---|---|
| QWButton | 胶囊主钮/幽灵钮/图标钮（`variant` 属性驱动）。`primary/ghost/icon` 工厂；主次动作默认按实际高度绘制胶囊，图标钮可用 `setPill()` 选用圆形，图标大小用 `setIconSize`；`setDanger` 破坏性语义（Danger 描边+墨色，自绘）；ghost/modeToggle paintEvent 自绘 drawRoundedFrame AA 框 |
| QWChipButton | 胶囊 chip（收藏夹选择/统计）：自绘 AA 胶囊框，可 checkable（选中 AccentSoft 底+Accent 描边），`setIconName` 前置字形，`setBaseBackground` 常态底垫 |
| QWLineEdit | 单行输入（raised 面，clear 钮默认开） |
| QWSearchInput | 搜索框，回车提交，Esc 清空 |
| QWComboBox | 下拉菜单；`addItem_`/`selectData` 以 data=id 存取 |
| QWTabBar | 胶囊段选（按实际段高绘制选中、悬停底垫，文字和滚动由 QTabBar 负责） |
| QWSwitch | 开关（44x24 自绘滑块动画；QSignalBlocker 远端同步无回环） |
| QWSpinBox | 数值步进（−/+ 自绘钮，填充法圆角） |
| QWProgressSlider | 进度条：**松手才 seek**、悬停气泡、键盘步进、滚轮 |
| QWVolumeSlider/QWVolumePopup | 音量滑杆+悬停浮窗（320ms 弹出/200ms 宽限关） |
| QWIconWidget | **统一图标组件**：`setIconName/setIconSize/setRole`（token 墨色）+ `setBadge(role,radius)` 圆角图标垫。主题切换自动重绘、DPR 天然清晰 |
| QWIcon（命名空间） | 字形唯一事实源：lucide-mapping.json 的 C++ 镜像；`glyph()/glyphIcon()/fontFamily()` |

## 3. 复合层

| 组件 | 文件 | 要点 |
|---|---|---|
| QWPopup | QWPopup.h/.cpp | 按锚点定位，空间不足时翻转。统一处理点击外部、Esc 和宿主移动 |
| QWContextMenu | QWContextMenu.h/.cpp | 右键菜单与选择器共用 `QWMenu::createDropDown`。支持图标、禁用项、子菜单和长列表滚动 |
| QWMenu / QWListItem | QWMenu.h/.cpp、QWListItem.h/.cpp | 菜单和列表行。`setCheckable/setChecked` 控制勾选，勾选与图标共用一列 |
| QWToolTip | QWToolTip.h/.cpp | 统一气泡提示；`attachElidedTip`（截断才弹） |
| QWDialog / QWDialogHost / QWTip | QWDialogs.h/.cpp | 窗内表单、对话框栈和短提示。危险操作通过 `QWDialog::confirm(..., danger=true)` 确认 |
| QWEmptyState | QWEmptyState.h/.cpp | 空态占位（QWIconWidget 图形 + 标题 + 副文案 + 可选动作钮） |
| QWListView / QWNavList | QWLists.h/.cpp | 通用列表（细滚动条+平滑滚轮+触底 `atEndChanged`）/ 侧栏导航胶囊 |
| QWOverlayScrollBar | QWOverlayScrollBar.h/.cpp | `attach(QAbstractScrollArea*)` 叠加在视口上，不占布局宽度。有溢出时进入视口即显示，悬停或拖拽中保持，离开后延迟 450ms 再用 200ms 淡出 |
| QWCoverBox | QWCoverBox.h/.cpp | **圆角封面/头像盒**：AA 圆角面 + 圆角裁切位图 + 占位字形 + 内置 QWLoadingOverlay + `clicked`。播放条封面/账号头像/歌曲详情大图/歌单头图统一此件 |
| QWLoadingOverlay | QWLoadingOverlay.h/.cpp | 透明子控件常驻宿主，`setLoading` 控制 30fps 旋转弧线，加载状态变化不触发布局 |
| QWQrCode | QWQrCode.h/.cpp | 二维码（白底黑码例外，主题无关） |

## 4. 页面使用约定

1. **颜色**统一通过 `QWTheme` 获取。二维码始终使用白底黑码，渐变卡片的前景色需与卡面保持足够对比度。
2. **圆角**使用 `QWTheme::drawRoundedFrame`，避免描边宽度不均。裁切路径和浮层阴影按各自几何形状绘制。
3. **图标**在布局中使用 `QWIconWidget`。右键菜单直接传字形名。纯图标按钮用 `setToolTip` 提示当前操作，自绘按钮用 `QWToolTip::showForRect` 绑定点击区域。委托自绘时用 `QWIcon::glyph` 获取字形并指定 `QWIcon::fontFamily()`。
4. **文字**使用 `AppFont::textFamily()`。图标字体中的部分字符是空字形，避免将其设为正文字体。
5. **表单**通过 `QWDialog::openInWindow()` 或 `openWithHost()` 加入对话框栈，以便 Esc 逐层关闭。右键菜单使用 `new QWContextMenu(owner)`，添加选项并调用 `popupAt(globalPos)`。弹出后立即返回，回调按值捕获所需数据，关闭时自动释放。
6. **长列表**使用委托按需绘制行，等高时设置 `setUniformItemSizes(true)`，用 `setBatchSize(40)` 分批布局。监听 `atEndChanged` 加载下一页。滚动区通过 `QWOverlayScrollBar::attach` 接入滚动条。
7. **业务数据**由页面通过参数和回调提供。例如进度条通过 `setFormatter` 接收时间格式化函数。

### 浮层与对话框

- 下拉菜单使用 `Grabbing`。播放器选项和桌面部件菜单使用 `NonActivating`，打开时仍能拖动主窗口。播放队列和音量浮窗使用 `InWindow`，由宿主裁剪。
- `popup()` 依据锚点所在的窗口设置 `transientParent`，使嵌套菜单显示在宿主弹层上方。标题栏子树标记 `qwDragChrome`，起拖时不触发外部点击关闭。
- 默认的 `MovePolicy::Follow` 让弹层跟随宿主移动。音量浮窗使用 `MovePolicy::CloseOnMove`，移动窗口时关闭。
- 宿主长期持有的对话框要设置 `setProperty("qwPersistent", true)`，避免关闭时被 `deleteLater()` 删除而留下悬垂指针。
- 点选即生效的弹窗可使用 `setLightDismiss(true)`，配合 `setToggleAnchor` 和 `setCloseButtonVisible(true)`。锚点负责开关，嵌套菜单内点击由 `QWPopup::landsOnAnyOpenPopup` 识别。需要确认的操作应要求用户明确选择。

## 5. 添加组件

1. **落位**：原子件进 QWWidgets.h/.cpp（或独立 QW*.h/.cpp 对），复合件独立
   文件对；登记进 CMakeLists 控件库段（带一句职责注释）。
2. **取色**：零硬编码——token 角色不够用先扩 `QWTheme::Role`（枚举追加 +
   fillColors 深浅两套 + installQss token 表三处同步；数组长度必须跟住
   Role 条数，防止越界写入）。
3. **圆角/描边**：一律 drawRoundedFrame；色参显式（token 或 Qt::transparent）。
4. **主题联动**：自绘面连 `QWTheme::changed → update`；可动态 property 驱动
   QSS 的走 QSS 路径（QWButton variant 模式）。
5. **图标**：经 QWIcon 名字键控，需要新字形时先查
   resources/icons/lucide-mapping.json（新增须同步 QWIcon kIcons C++ 镜像 +
   `python3 -I tools/fetch-lucide-font.py` 校验）。
6. 新增控件时记录使用方式，并为可观察的交互添加回归检查。
