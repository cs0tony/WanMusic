# 代码与依赖来源

WanMusic 以 [QueMusic 的源代码快照](https://github.com/cs0tony/QueMusic/tree/876c555b271c28167b17f6d2087168e46565638f) 为基础，此快照所在仓库由原始项目 [BroNekoX/QueMusic](https://github.com/BroNekoX/QueMusic) fork 而来。构建不需要另行检出上游仓库。

## 代码归属

- 基本未改的源文件保留原声明。仍含上游实现的修改文件保留适用的版权信息，并标明修改。SPDX 标识说明许可，修改声明说明改动，两者都不代表新增一名作者。分发要求见 [Apache 2.0 第 4 条](https://www.apache.org/licenses/LICENSE-2.0#redistribution)。
- 判断来源时应检查首次引入、改名、拆分和实际实现。例如 `cpp/extensions/` 沿用了原插件存储和市场中的部分逻辑，`lyricsui/DefaultLyricOptions.qml` 含原歌词界面的选项，不能只看路径判断。独立编写的 Widgets 代码与测试按各自历史记录归属。
- 桌面外观和操作习惯的借鉴与插件协议兼容分别记录。插件接入见[开发文档](DEVELOPMENT.md)。第三方材料条款见[第三方说明](../THIRD_PARTY_NOTICES.md)。

## 固定依赖

| 组件 | 对应源码 | 用途 |
| --- | --- | --- |
| QWindowKit | [2072958](https://github.com/stdware/qwindowkit/tree/2072958b04820e9e7629f6c40068dee0ce0e9915) | 窗口集成 |
| TagLib | [54ae7d8](https://github.com/taglib/taglib/tree/54ae7d8ac45755e286a5c574280f48d5bef93aef) | 音频元数据 |
| utfcpp | [819011b](https://github.com/nemtrif/utfcpp/tree/819011bb01628fe1aa2f1da9f2c842a48fd5680b) | TagLib 的头文件依赖 |
| QuickJS-NG 0.18.0 | [d7215b0](https://github.com/quickjs-ng/quickjs/tree/d7215b0ad3fc2c562e8317fd9bca058fd4863804) | 音乐源 JavaScript 运行时 |
| Lucide 1.96.0 | [字体和码点来源](../resources/icons/lucide-mapping.json) | 界面图标 |

实际分发的 Qt、FFmpeg、OpenSSL、zlib 等版本由构建环境和打包方式决定。发布检查还应核对运行库、素材、[原始声明](../NOTICE)和[随包许可清单](../cmake/InstallLicenses.cmake)。
