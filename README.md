<div align="center">

<img src="docs/images/readme/app-icon.png" alt="Sunshine Enhanced for Mac 图标" width="118" />

# Sunshine Enhanced for Mac

**把你的 Mac 变成零妥协的原生低延迟游戏与桌面串流主机**

触控与 Apple Pencil 增强 · 智能虚拟显示器 · 动态显隐虚拟音频 · USB 有线直连 iPad · 原生 SwiftUI 控制台

[![macOS](https://img.shields.io/badge/macOS-15%2B%20%28Apple%20Silicon%20%2F%20Intel%29-000000?logo=apple&logoColor=white)](#系统要求与权限)
[![Touch](https://img.shields.io/badge/Touch-智能手势%20%2F%20Apple%20Pencil%20%2F%20原生HID-FF9F0A)](#1-触控增强)
[![UI](https://img.shields.io/badge/UI-SwiftUI%20%28简体中文%20%2F%20EN%29-0A84FF?logo=swift&logoColor=white)](#应用截图)
[![Codec](https://img.shields.io/badge/VideoToolbox-H.264%20%2F%20HEVC%20HDR%20%2F%20AV1-30D158)](#5-其他核心特性)
[![License](https://img.shields.io/badge/License-GPL--3.0--only-blue.svg)](LICENSE)

[🖼️ 应用截图](#应用截图) · [🚀 核心特性](#核心特性) · [🧩 系统架构](#系统架构) · [📋 系统要求](#系统要求与权限) · [🛠️ 构建与安装](#从源码构建与安装) · [📚 文档](#相关文档) · [🙏 致谢](#致谢与上游项目)

</div>

---

**Sunshine Enhanced for Mac**（`io.github.Dey410.sunshine-enhanced`）是一款专为 **macOS** 深度重塑的低延迟串流服务端，兼容 [Moonlight](https://moonlight-stream.org/) 与 **VoidLink** 客户端。

围绕 **Mac + iPad** 的高频使用场景，本项目彻底移除了传统浏览器 Web UI 与非 macOS 历史包袱，重点打造了**贴合 macOS 交互直觉的触控与 Apple Pencil 增强**、**自动识别连接路径的智能虚拟显示器**、**按需动态显隐的虚拟扬声器与麦克风**、**免 Wi-Fi 干扰的 USB 有线直连**，以及**全原生 SwiftUI 控制台与同步 VideoToolbox 低延迟编码**。

<details>
<summary><strong>English Overview</strong></summary>

<br />

**Sunshine Enhanced for Mac** (`io.github.Dey410.sunshine-enhanced`) is a native macOS game and desktop streaming host built for Moonlight and VoidLink clients. Focused on the Mac + iPad workflow, it features deep touch & Apple Pencil enhancements (context-aware gesture recognition, visual touch feedback overlay, UTF-8/Chinese text input, and optional macOS 27+ virtual HID direct touch), smart virtual displays with automatic Extend/Replace layout, on-demand BlackHole-based virtual audio drivers, wired USB streaming over `usbmuxd`, a synchronous native VideoToolbox encoder (`H.264` / `HEVC 10-bit HDR` / `AV1`), and a full native SwiftUI control center (Simplified Chinese & English). Licensed under `GPL-3.0-only`.

</details>

---

## 🖼️ 应用截图

> 以下全部截图均由当前版本原生 SwiftUI 界面直接渲染，**自动随 GitHub 浅色 / 深色主题切换**，点击任意图片可查看高清大图。

<table>
  <tr>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/01-home-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/01-home-light.png" />
        <img src="docs/images/readme/01-home-light.png" alt="原生主窗口 · 实时串流与遥测" />
      </picture>
      <br />
      原生主窗口 · 实时串流与遥测
    </td>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/02-apps-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/02-apps-light.png" />
        <img src="docs/images/readme/02-apps-light.png" alt="原生主窗口 · 屏幕排列与应用库" />
      </picture>
      <br />
      原生主窗口 · 屏幕排列与应用库
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/03-devices-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/03-devices-light.png" />
        <img src="docs/images/readme/03-devices-light.png" alt="原生主窗口 · 设备与权限管理" />
      </picture>
      <br />
      原生主窗口 · 设备与权限管理
    </td>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/04-diagnostics-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/04-diagnostics-light.png" />
        <img src="docs/images/readme/04-diagnostics-light.png" alt="原生主窗口 · 诊断与网络体检" />
      </picture>
      <br />
      原生主窗口 · 诊断与网络体检
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/05-toolbox-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/05-toolbox-light.png" />
        <img src="docs/images/readme/05-toolbox-light.png" alt="原生测试工具箱 · 延迟时钟 / 压感画板 / 帧同步" />
      </picture>
      <br />
      原生测试工具箱 · 延迟时钟 / 压感画板 / 帧同步
    </td>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/06-logs-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/06-logs-light.png" />
        <img src="docs/images/readme/06-logs-light.png" alt="原生主窗口 · 实时日志与诊断包导出" />
      </picture>
      <br />
      原生主窗口 · 实时日志与诊断包导出
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/07-quick-controls-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/07-quick-controls-light.png" />
        <img src="docs/images/readme/07-quick-controls-light.png" alt="快捷控制 · 菜单栏面板与 ⌘K 命令面板" />
      </picture>
      <br />
      快捷控制 · 菜单栏面板与 ⌘K 命令面板
    </td>
    <td align="center" width="50%">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/08-settings-pairing-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/08-settings-pairing-light.png" />
        <img src="docs/images/readme/08-settings-pairing-light.png" alt="系统设置与配对 · 显示编码 & 设备配对" />
      </picture>
      <br />
      系统设置与配对 · 显示编码 &amp; 设备配对
    </td>
  </tr>
</table>

---

## 核心特性

### 1. 触控增强

让 iPad 等触屏设备操控 macOS 真正顺手，而不再是生硬的“手指当鼠标”：

- **上下文感知的智能触控手势引擎**（[`touch_gesture.h`](src/platform/macos/touch_gesture.h)）：
  - **单指语义识别**：自动识别落点下的 macOS 控件 —— 在内容区单指自然滚动（支持惯性动量 `Momentum`）；在文本与列表区纵向滚动、横向直接划选文字或拖拽条目；在窗口标题栏、滑块、滚动条与 Dock 上直接按住拖动。
  - **原生级多指系统手势**：支持双指捏合缩放（`Magnify`）、双指旋转（`Rotate`）、双指滚动与右键，以及多指滑动切换桌面空间（Spaces / 全屏应用）、上划打开调度中心（Mission Control）与下划 App Exposé。
- **屏幕可视化触控反馈浮层**（[`touch_feedback.h`](src/platform/macos/touch_feedback.h)）：
  - 在串流画面中实时绘制无遮挡触控提示：轻点闪烁半透明圆环、长按蓄力变强调色提示进入拖拽状态、继续长按切换方框提示松手弹出右键菜单，手感直观不盲操。
- **Apple Pencil 与数位笔全通道支持**：
  - 独立通道完整透传 **压感（Pressure）、倾角（Tilt）、悬停与侧键**，无论是否启用虚拟触摸屏均可作为专业数位板使用；配合应用内置的「触控与 Apple Pencil 画板」可实时校验坐标、压感与倾角。
- **iPad 屏幕键盘中文输入与快捷键适配**（[`text_input_policy.h`](src/platform/macos/text_input_policy.h)）：
  - 完整支持 iPad 软键盘直接输入中文、Emoji 等 UTF-8 文本（按 UTF-16 安全分片且不截断代理对），并适配 iPad 键盘快捷键。
- **macOS 27+ 原生虚拟 HID 多点触控**（[`docs/macos_touch.md`](docs/macos_touch.md)）：
  - 通过独立签名的虚拟 HID 助手（`SunshineEnhancedTouch.app`）为每块串流屏幕注册真实系统级触摸屏，手指点击、拖拽、缩放直通系统；未签名或低版本 macOS 自动无缝回退至上述智能手势引擎。

---

### 2. 智能虚拟显示器与三种布局模式

串流时按客户端需求动态创建虚拟显示器，支持**任意 HiDPI 缩放比例**（让高分辨率 iPad 显示清晰的 macOS 字体与控件，也更便于手指点按），并在串流结束或暂停超时后安全恢复物理屏幕布局：

<table>
  <tr>
    <td align="center" width="33%" valign="top">
      <img src="src_assets/macos/assets/desktop-auto.png" alt="自动布局模式" width="180" />
      <br />
      <strong>Desktop（自动）</strong><br />
      <sub>通过路由表与连接路径自动识别：USB 有线或同局域网自动扩展为副屏，身在外部远程网络时自动替换主屏。</sub>
    </td>
    <td align="center" width="33%" valign="top">
      <img src="src_assets/macos/assets/desktop-extend.png" alt="扩展屏布局模式" width="180" />
      <br />
      <strong>Desktop · Extend（扩展）</strong><br />
      <sub>保留 Mac 主屏正常工作，按单设备记忆的边缘方向将 iPad 变为高刷、高 DPI 的有线/无线副屏。</sub>
    </td>
    <td align="center" width="33%" valign="top">
      <img src="src_assets/macos/assets/desktop-replace.png" alt="替换主屏布局模式" width="180" />
      <br />
      <strong>Desktop · Replace（替换主屏）</strong><br />
      <sub>独占虚拟显示器输出完整桌面，退出串流自动还原物理屏，适合单屏沉浸操控或远程办公。</sub>
    </td>
  </tr>
</table>

---

### 3. 动态显隐虚拟扬声器与麦克风

内置基于 [BlackHole](https://github.com/ExistentialAudio/BlackHole) 构建的两个 Core Audio HAL 驱动，通过构建期补丁（[`third-party/patches/blackhole-dynamic-visibility.patch`](third-party/patches/blackhole-dynamic-visibility.patch)）解决传统虚拟声卡常驻污染系统菜单的痛点：

- **虚拟扬声器**：`iPad (Sunshine Enhanced)`（`SunshineEnhancedSpeaker.driver`）—— 串流时自动现身并将声音路由至客户端。
- **虚拟麦克风**：`iPad Microphone (Sunshine Enhanced)`（`SunshineEnhancedMicrophone.driver`）—— 将客户端麦克风实时回传给 Mac，用于语音会议、录音或游戏开麦。
- **动态显隐与自动释放**：未串流时保持隐藏不打扰系统音量列表；客户端异常断开或服务退出时自动释放设备，不留“幽灵声卡”。

---

### 4. USB 有线直连 iPad（VoidLink）

- 通过 macOS `usbmuxd` 直接建立 USB 有线串流通道，绕开 Wi-Fi 信道拥堵、干扰与抖动，充分释放 120 Hz 高码率潜能，将 iPad 变为真正的低延迟有线扩展屏或便携触控终端。
- 详细配置与排障说明见 [USB 有线串流指南](docs/usb_stream_tunnel.md)。

---

### 5. 其他核心特性

#### 原生同步 VideoToolbox 硬件编码

针对 macOS 平台自研同步编码管线（[`src/platform/macos/vt_encoder.mm`](src/platform/macos/vt_encoder.mm)），直接将 ScreenCaptureKit 采集的 `CVPixelBuffer` 提交给 `VTCompressionSession` 并同步等待出包：

| 对比项 | 传统 FFmpeg `videotoolboxenc` 封装 | Sunshine Enhanced 原生同步 `vt_encoder` |
| :--- | :--- | :--- |
| **静态桌面尾帧延迟** | 非阻塞单次取帧，静止画面常残留尾帧到心跳间隔 | 每帧采集即同步出包，**零队列堆积** |
| **关键帧（IDR）响应** | 异步队列难以精准对齐请求帧 | 精准按需触发 IDR，丢包恢复更快 |
| **编码延迟遥测** | 难以准确反映真实硬件耗时 | 直接采集当帧真实编码耗时（毫秒级） |
| **串流中动态调码率** | 通常需要重启会话或响应滞后 | 主窗口与菜单栏滑块拖动即时生效 |
| **编码格式支持** | H.264 / HEVC | **H.264 / HEVC（含 10-bit HDR）/ AV1** |

#### 全原生 macOS SwiftUI 控制台与测试工具箱

- **告别 Web UI**：由 `Sunshine Enhanced for Mac.app` 托管后台服务，支持简体中文 / 英文双语、深浅色外观与开机自启动（Open at Login）。
- **实时遥测与随手调参**：主窗口与菜单栏面板均支持实时查看帧率 / 码率 / 主机编码延迟曲线，拖动滑块即可在串流中动态调整目标码率、UI 缩放与 FEC 丢包保护。
- **一键诊断与独立测试工具箱**：内置日志规则扫描、权限/驱动/端口体检、脱敏 ZIP 诊断包导出、`⌘K` 全局命令面板，以及可拖至扩展屏独立运行的延迟时钟、触控压感画板、帧同步和麦克风电平自检工具。

---

## 系统架构

```mermaid
flowchart LR
    subgraph App["Sunshine Enhanced for Mac.app (SwiftUI · Swift 6)"]
        UI["AppUI<br/>主窗口 / 菜单栏 / 工具箱 / 设置"]
        HK["HostKit<br/>进程监管 / 本地路由表 / 证书指纹校验"]
        UI <--> HK
    end

    subgraph Service["核心串流服务 (C++23 / Objective-C++)"]
        API["本地回环 HTTPS 管理 API<br/>127.0.0.1 + Token + SHA-256 Pin"]
        CAP["ScreenCaptureKit 采集<br/>+ 帧步调控制"]
        VT["原生同步 VideoToolbox 编码<br/>H.264 / HEVC HDR / AV1"]
        VD["虚拟显示器与自动布局引擎"]
        AU["动态显隐 Core Audio HAL<br/>虚拟扬声器 & 虚拟麦克风"]
        USB["usbmuxd USB 有线隧道<br/>+ LAN / IPv6 网络传输"]
        CAP --> VT --> USB
        VD --> CAP
        AU --> USB
    end

    subgraph Clients["客户端"]
        VL["VoidLink (iPad / iOS)<br/>USB 有线 / Wi-Fi / 触控与 Pencil"]
        ML["Moonlight (全平台)<br/>局域网 / 远程串流"]
    end

    HK <-- "Socket Pair (--native-host-fd)<br/>生命周期 · 事件推送 · 路由表" --> Service
    HK <-- "Loopback HTTPS API" --> API
    USB <--> VL
    USB <--> ML
```

---

## 系统要求与权限

| 项目 | 说明 |
| :--- | :--- |
| **操作系统** | **macOS 15 (Sequoia)** 及以上（同时支持 Apple Silicon 与 Intel） |
| **屏幕录制权限** | 必需，用于 ScreenCaptureKit 低延迟画面采集 |
| **辅助功能权限** | 必需，用于透传鼠标、键盘、触控手势与快捷键输入 |
| **本地网络权限** | 必需，用于 Bonjour 服务发现、局域网通信与自动判断客户端连接路径 |
| **音频 / 麦克风权限** | 按需授予，用于系统音频采集与客户端麦克风回传 |
| **推荐客户端** | [Moonlight](https://moonlight-stream.org/)（全平台）或 **VoidLink**（iPad / iOS，解锁 USB 有线直连与扩展触控能力） |

> 首次打开应用时内置 **4 步引导向导**，随时也可在「工具 → 诊断与网络」一键检查全部权限、虚拟声卡与端口状态。

---

## 从源码构建与安装

### 1. 安装构建依赖

请先确保已安装 Xcode（含 Swift 6 工具链）与 [Homebrew](https://brew.sh/)：

```bash
brew install cmake ninja pkgconf icu4c@78 miniupnpc openssl@3 opus
```

> 如需使用完整 DMG 打包脚本 `scripts/macos_build.sh`，还会用到 `llvm`（脚本的 `deps` 步骤可自动检查安装）。

### 2. 克隆源码与子模块

```bash
git clone --recurse-submodules https://github.com/Dey410/SunshineEnhancedforMac.git
cd SunshineEnhancedforMac
```

### 3. 配置与编译

> **开发小贴士**：建议在 macOS「钥匙串访问」中创建一个本地自签名代码签名证书（例如命名为 `Sunshine Enhanced Local Dev`）并传入 `APPLE_CODESIGN_IDENTITY`。使用固定签名身份可以保留「屏幕录制」与「辅助功能」授权，避免每次重新编译都被系统要求重新勾选权限。

```bash
cmake -B cmake-build-dev.noindex -S . -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DICU_ROOT="$(brew --prefix icu4c@78)" \
  -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
  -DOpus_ROOT_DIR="$(brew --prefix opus)" \
  -DAPPLE_CODESIGN_IDENTITY="Sunshine Enhanced Local Dev"

cmake --build cmake-build-dev.noindex --target sunshine
```

### 4. 一键安装到 `/Applications` 并启动

```bash
scripts/macos_dev_install.sh
```

### 5. 安装 / 卸载虚拟扬声器与麦克风驱动（可选，推荐）

脚本会将应用内打包的 `SunshineEnhancedSpeaker.driver` 与 `SunshineEnhancedMicrophone.driver` 安装至 `/Library/Audio/Plug-Ins/HAL` 并重启 Core Audio：

```bash
# 安装虚拟音频驱动
sudo scripts/macos_install_virtual_speaker.sh

# 如需卸载
sudo scripts/macos_install_virtual_speaker.sh --uninstall
```

### 6. 打包 DMG

```bash
# 用本地自签名证书签名（推荐自用）：更新版本后，已授予的权限仍然有效
APPLE_CODESIGN_IDENTITY="Sunshine Enhanced Local Dev" scripts/macos_build.sh --skip-notarize

# 没有证书时使用临时签名：每次更新后都要重新授予权限
scripts/macos_build.sh --skip-codesign
```

生成的 DMG 位于 `build/cpack_artifacts/`。不同签名方式在其他 Mac 上的表现：

| 签名方式 | 下载后首次打开 |
| :--- | :--- |
| 自签名或临时签名 | macOS 会提示无法验证开发者，需前往「系统设置 → 隐私与安全性」点击「仍要打开」 |
| Developer ID 签名并公证 | 没有安全警告 |

正式分发时，配置 `APPLE_CODESIGN_IDENTITY="Developer ID Application: ..."` 与钥匙串 `notarytool-password` 后直接运行 `scripts/macos_build.sh`。

> 本地打包会带上 Homebrew 的动态库，因此只能在不低于本机系统版本的 macOS 上运行。需要支持 macOS 15 及以上时，请使用 GitHub Actions 的 `ci-macos` 工作流打包。

### 7. 运行测试套件

```bash
# 运行 CMake / C++ / Objective-C++ 与集成组件测试
ctest --test-dir cmake-build-dev.noindex --output-on-failure

# 单独运行 SwiftUI 原生应用与 HostKit 单元测试
swift test --package-path macos/SunshineEnhanced
```

---

## 相关文档

| 文档 | 内容简介 |
| :--- | :--- |
| [USB 有线串流指南](docs/usb_stream_tunnel.md) | 通过 `usbmuxd` 使用数据线直连 iPad（VoidLink）的配置与排障 |
| [macOS 原生触控指南](docs/macos_touch.md) | 为 `SunshineEnhancedTouch.app` 签名并启用原生虚拟 HID 多点触控（macOS 27+） |
| [原生 SwiftUI 应用开发说明](macos/SunshineEnhanced/README.md) | `HostKit` / `AppUI` 架构、前后端进程通信协议与离线 Fake Service 调试 |
| [完整配置项参考](docs/configuration.md) | 服务端配置参数详表 |

---

## 致谢与上游项目

本项目建立在开源游戏串流社区长期积累的成果之上，向以下上游及依赖项目与全体贡献者致以诚挚感谢：

- [**Sunshine**](https://github.com/LizardByte/Sunshine) — 开源自托管游戏串流服务端的奠基之作
- [**Apollo**](https://github.com/ClassicOldSong/Apollo) — 引入虚拟显示器管理与客户端细粒度权限体系
- [**Vibepollo**](https://github.com/Nonary/Vibepollo) — 提供丰富的工程基线与前沿特性探索
- [**BlackHole**](https://github.com/ExistentialAudio/BlackHole) — 提供简洁高效的 Core Audio 虚拟音频驱动基础

---

## 开源协议

本项目采用 **GNU General Public License v3.0（`GPL-3.0-only`）** 开源协议发布，详见 [LICENSE](LICENSE) 与第三方声明 [NOTICE](NOTICE)。
