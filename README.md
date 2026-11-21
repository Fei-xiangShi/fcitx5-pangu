# Fcitx5 Pangu

[![License: GPL-2.0-or-later](https://img.shields.io/badge/License-GPL--2.0--or--later-blue.svg)](LICENSES/GPL-2.0-or-later.txt)

Fcitx5-Pangu 是一个 [Fcitx5](https://github.com/fcitx/fcitx5) 的扩展模块，它可以在中日韩文字与英文字母之间自动插入空格，让文字的排版更加美观。

## ✨ 功能特点

- 在 CJK 与 ASCII 字符之间自动插入空格，两种输入方式都覆盖：
  - 输入法提交的文字（拼音、Rime 等上屏的内容）；
  - 直接敲进应用的英文、数字（英文模式、键盘布局输入法）。
- 不依赖应用实时上报的"光标前文字"（surrounding text）也能工作：
  终端、XIM 程序、Chromium/Electron 等同样可用。
- 支持自定义快捷键开关
- 可配置的空格规则:
  - 是否在尾随半角逗号前添加空格
  - 是否在半角括号之间添加空格
  - 是否在半角引号之间添加空格
  - 是否在半角冒号和分号前添加空格
  - 是否在半角句号、问号、感叹号前添加空格
- 密码、敏感内容、网址、邮箱、数字/日期/时间输入框不做处理
- 支持多语言界面 (简体中文、繁体中文、日语、韩语、俄语)

## 🔧 工作原理

Fcitx5 提交文字之后不会更新自己保存的 surrounding text，而各个前端上报的时机
也不一样：GTK 在 commit 后的 idle 回调里和每次按键前上报；Qt 由控件自行决定；
Wayland 由客户端决定；终端、XIM、SDL 程序则从不上报。如果每次按键都直接读
surrounding text，很容易读到过期的内容，结果就是重复加空格。

因此本插件为每个输入框维护一份"光标前文字"的预测，并且只把 surrounding text
当作校验手段：

- 预测来源：输入法提交的文字、直接传给应用的按键、BackSpace/Delete。
- 应用上报的内容与最新预测一致：确认预测。
- 与较早的某个预测一致：判定为过期上报，忽略。
- 都不一致：说明文字在插件之外被改动过（鼠标点击、应用内粘贴、撤销等），
  改为采用应用上报的内容。
- 焦点切换、Reset、Ctrl/Alt 快捷键、方向键等无法预测结果的操作会清空预测，
  此后宁可少加空格，也不乱加。

插入空格时：

- 只在新文字的**左侧**补空格，不在右侧补。fcitx5 在 Linux 桌面上无法可靠地
  控制提交后的光标位置，右侧补空格会导致汉字之间出现多余空格。
- 对支持 `KeyEventOrderFix` 的客户端（GTK/Qt 的 DBus 前端），先提交空格，
  原按键照常交给应用。fcitx5 会保证两者的顺序。
- 对没有顺序保证的客户端（Wayland input-method-v2、XIM 等），把空格和字符
  一起提交，避免两者乱序。

## ⚠️ 已知限制与取舍

- **直接按键默认只参考本输入框里输入过的文字。** 鼠标点到中文后面后直接敲
  英文，默认不加空格，这是为了避免在 Vim 普通模式、网页单键快捷键等场景里
  误插空格。可以在设置中开启"直接输入时也参考应用中的已有文本"。
- 对于没有 surrounding text 的应用（终端等），在焦点切换、点击或其它无法观察
  的编辑之后，插件不知道光标前是什么，会暂时不加空格。
- 输入法通过 `deleteSurroundingText` 删除文字时，fcitx5 不会发出事件；
  支持 surrounding text 的应用会在之后上报新内容，插件据此重新同步。
- 包含换行、制表符等控制字符的提交（多半是粘贴的代码或结构化文本）不做处理。

## 📦 安装

### 从源码编译

需要的依赖：

- cmake >= 3.10
- extra-cmake-modules
- fcitx5
- gettext

```sh
cmake -S . -B build \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure   # 运行测试
sudo cmake --install build
```

测试会在进程内启动一个真实的 Fcitx5 实例并加载构建出的插件，用脚本化的
输入法和模拟客户端覆盖 GTK/Qt（DBus）、Wayland、XIM、终端以及
"surrounding text 过期" 等多种客户端行为。依赖 fcitx5 自带的 `testim` 模块；
如不需要，可用 `-DENABLE_TEST=OFF` 关闭。

### Arch Linux

可以从 AUR 安装：

```sh
yay -S fcitx5-pangu-git
```

仓库中的 Arch Linux 打包脚本位于
[`packaging/archlinux/PKGBUILD`](packaging/archlinux/PKGBUILD)。

## ⚙️ 配置

1. 重启 Fcitx5 或重新加载配置
2. 在 Fcitx5 配置工具中找到 "Pangu" 模块
3. 可以设置：
   - 开关快捷键 (默认为 Ctrl+Shift+Space)
   - 直接输入英文时是否加空格（默认开）
   - 直接输入时是否参考应用中的已有文本（默认关，见"已知限制"）
   - 是否在输入法提交的文本内部加空格，如 `iPhone手机` → `iPhone 手机`（默认开）
   - 自定义空格插入规则

## 🌏 本地化

目前支持以下语言：

- 简体中文
- 繁体中文
- 日语
- 韩语
- 俄语

欢迎贡献更多语言的翻译！

## 📝 许可证

本项目采用 [GPL-2.0-or-later](LICENSES/GPL-2.0-or-later.txt) 许可证。

## 🙏 致谢

- [Fcitx5](https://github.com/fcitx/fcitx5) - 下一代输入法框架
- [Pangu.js](https://github.com/vinta/pangu.js) - 为排版强迫者造福的 JavaScript 库

## 🤝 贡献

欢迎提交 Issue 和 Pull Request！

---

> 打字的時候不喜歡在中文和英文之間加空格的人，感情路都走得很辛苦，有七成的比例會在 34 歲的時候跟自己不愛的人結婚，而其餘三成的人最後只能把遺產留給自己的貓。畢竟愛情跟書寫都需要適時地留白。
