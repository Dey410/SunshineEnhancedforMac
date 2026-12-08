<div align="center">

<img src="docs/images/readme/app-icon.png" alt="Sunshine Enhanced for Mac 图标" width="118" />

# Sunshine Enhanced for Mac

**把你的 Mac 变成零妥协的原生低延迟游戏与桌面串流主机**

原生 SwiftUI 控制台 · 同步 VideoToolbox 硬件编码 · 智能虚拟显示器 · 动态显隐虚拟音频 · USB 有线直连 iPad

[![macOS](https://img.shields.io/badge/macOS-15%2B%20%28Apple%20Silicon%20%2F%20Intel%29-000000?logo=apple&logoColor=white)](#系统要求与权限)
[![UI](https://img.shields.io/badge/UI-SwiftUI%20%28简体中文%20%2F%20EN%29-0A84FF?logo=swift&logoColor=white)](#界面一览)
[![Codec](https://img.shields.io/badge/VideoToolbox-H.264%20%2F%20HEVC%20HDR%20%2F%20AV1-30D158)](#原生同步-videotoolbox-硬件编码)
[![License](https://img.shields.io/badge/License-GPL--3.0--only-blue.svg)](LICENSE)

[✨ 界面一览](#界面一览) · [🚀 核心特性](#核心特性) · [🧩 系统架构](#系统架构) · [📋 系统要求](#系统要求与权限) · [🛠️ 构建与安装](#从源码构建与安装) · [📚 文档](#相关文档) · [🙏 致谢](#致谢与上游项目)

<br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/main-home-dark.png" />
  <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/main-home-light.png" />
  <img src="docs/images/readme/main-home-light.png" alt="Sunshine Enhanced for Mac 主窗口 — 实时 USB 120fps HEVC 串流与遥测监控" width="920" />
</picture>

<sub>主窗口实时串流视图：支持随 GitHub 深色 / 浅色模式自动切换预览，实时呈现屏幕排列、USB 有线 120 fps HEVC 遥测曲线与动态码率调节。</sub>

</div>

---

**Sunshine Enhanced for Mac**（`io.github.Dey410.sunshine-enhanced`）是一款专为 **macOS** 深度重塑的低延迟串流服务端，兼容 [Moonlight](https://moonlight-stream.org/) 与 **VoidLink** 客户端。

与跨平台串流服务端不同，本项目彻底移除了传统浏览器 Web UI 与非 macOS 历史包袱，改由**全原生 SwiftUI 应用与菜单栏控制中心**直接托管后台 C++ 串流引擎，并围绕 Mac + iPad 的高频使用场景，打造了**原生同步 VideoToolbox 编码**、**自动判断连接路径的虚拟显示器布局**、**按需动态显隐的虚拟扬声器与麦克风**以及**免 Wi-Fi 干扰的 USB 有线直连**。

<details>
<summary><strong>English Overview</strong></summary>

<br />

**Sunshine Enhanced for Mac** (`io.github.Dey410.sunshine-enhanced`) is a native macOS game and desktop streaming host built for Moonlight and VoidLink clients. It replaces the legacy browser Web UI with a native SwiftUI app & menu bar control panel (Simplified Chinese & English), introduces a synchronous native VideoToolbox hardware encoder (`H.264` / `HEVC 10-bit HDR` / `AV1`), smart virtual displays with automatic Extend/Replace layout, on-demand BlackHole-based virtual audio drivers, and wired USB streaming to iPad over `usbmuxd`. Licensed under `GPL-3.0-only`.

</details>

---

## 界面一览

> 以下配图均由当前版本原生 SwiftUI 界面直接渲染，**自动适配浅色与深色外观**。

### 菜单栏随手控 & `⌘K` 全局命令面板

<table>
  <tr>
    <td align="center" width="44%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/menubar-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/menubar-light.png" />
        <img src="docs/images/readme/menubar-light.png" alt="菜单栏控制面板" width="320" />
      </picture>
      <br />
      <strong>菜单栏常驻控制面板</strong><br />
      <sub>不用打开主窗口即可实时调节目标码率、UI 缩放、FEC 丢包保护、一键复制局域网 IP 或输入 4 位 PIN 配对设备。</sub>
    </td>
    <td align="center" width="56%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/command-palette-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/command-palette-light.png" />
        <img src="docs/images/readme/command-palette-light.png" alt="Command+K 全局命令面板" width="480" />
      </picture>
      <br />
      <strong><code>⌘K</code> 全局命令面板</strong><br />
      <sub>Spotlight 风格键盘直达任意页面、系统设置项、已配对设备与配对/诊断快捷操作，效率拉满。</sub>
    </td>
  </tr>
</table>

### 桌面屏幕排列与串流应用库

<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/main-apps-dark.png" />
    <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/main-apps-light.png" />
    <img src="docs/images/readme/main-apps-light.png" alt="应用与虚拟显示器屏幕排列视图" width="880" />
  </picture>
</div>

- 上半区提供**交互式虚拟显示器排列预览**，可按连接路径（USB 有线 / 家庭 Wi-Fi / 远程网络）实时预览扩展与替换行为，并为每个客户端记住独立的边缘方位（左 / 右 / 上 / 下）。
- 下半区原生管理 `apps.json` 应用库：支持一键**扫描 `/Applications` 导入 Mac 应用**、筛选搜索、拖拽排序、自定义启动前后命令（`prep-cmd`）以及单个入口的布局策略。

### 多设备独立权限与显示锁定

<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/main-devices-dark.png" />
    <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/main-devices-light.png" />
    <img src="docs/images/readme/main-devices-light.png" alt="已配对设备与细粒度权限管理" width="880" />
  </picture>
</div>

- 支持 **4 位 PIN 码**与 **3 分钟一次性配对码（OTP）**两种配对方式，按设备记录连接历史与配对时间。
- 可为每台设备独立配置 **UI 缩放倍率**、**布局锁定**（跟随入口 / 强制扩展 / 强制替换主屏）、**HDR 请求转为 10-bit SDR**（避免非 HDR 屏幕发灰），以及触控与 Apple Pencil、键鼠、手柄、剪贴板同步和远程休眠等细粒度权限。

### 一键体检诊断与串流测试工具箱

<table>
  <tr>
    <td align="center" width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/main-diagnostics-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/main-diagnostics-light.png" />
        <img src="docs/images/readme/main-diagnostics-light.png" alt="诊断与网络体检页面" />
      </picture>
      <br />
      <strong>诊断与网络体检</strong><br />
      <sub>自动扫描日志排查编码/虚拟屏/音频异常，集中展示局域网/公网地址、端口转发清单、权限与驱动状态，支持一键导出 ZIP 诊断包。</sub>
    </td>
    <td align="center" width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/main-toolbox-dark.png" />
        <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/main-toolbox-light.png" />
        <img src="docs/images/readme/main-toolbox-light.png" alt="原生串流测试工具箱" />
      </picture>
      <br />
      <strong>原生串流测试工具箱</strong><br />
      <sub>内置可拖至扩展屏独立显示的<strong>毫秒级延迟时钟</strong>、<strong>触控与 Apple Pencil 压感倾角画板</strong>、<strong>帧率与音画同步测试</strong>及<strong>虚拟麦克风电平自检</strong>。</sub>
    </td>
  </tr>
</table>

### 原生 macOS 系统设置

<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/settings-display-dark.png" />
    <source media="(prefers-color-scheme: light)" srcset="docs/images/readme/settings-display-light.png" />
    <img src="docs/images/readme/settings-display-light.png" alt="显示、虚拟显示器与 VideoToolbox 硬件编码设置" width="580" />
  </picture>
</div>

---

## 核心特性

### 智能虚拟显示器与三种布局模式

串流时按客户端需求动态创建虚拟显示器，支持**任意 HiDPI 缩放比例**（让高分辨率 iPad 显示清晰的 macOS 字体与控件），并在串流结束或暂停超时后安全恢复物理屏幕布局：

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

### 原生同步 VideoToolbox 硬件编码

针对 macOS 平台自研同步编码管线（[`src/platform/macos/vt_encoder.mm`](src/platform/macos/vt_encoder.mm)），直接将 ScreenCaptureKit 采集的 `CVPixelBuffer` 提交给 `VTCompressionSession` 并同步等待出包：

| 对比项 | 传统 FFmpeg `videotoolboxenc` 封装 | Sunshine Enhanced 原生同步 `vt_encoder` |
| :--- | :--- | :--- |
| **静态桌面尾帧延迟** | 非阻塞单次取帧，静止画面常残留尾帧到心跳间隔 | 每帧采集即同步出包，**零队列堆积** |
| **关键帧（IDR）响应** | 异步队列难以精准对齐请求帧 | 精准按需触发 IDR，丢包恢复更快 |
| **编码延迟遥测** | 难以准确反映真实硬件耗时 | 直接采集当帧真实编码耗时（毫秒级） |
| **串流中动态调码率** | 通常需要重启会话或响应滞后 | 主窗口与菜单栏滑块拖动即时生效 |
| **编码格式支持** | H.264 / HEVC | **H.264 / HEVC（含 10-bit HDR）/ AV1** |

### 动态显隐虚拟扬声器与麦克风

内置基于 [BlackHole](https://github.com/ExistentialAudio/BlackHole) 构建的两个 Core Audio HAL 驱动，通过构建期补丁（[`third-party/patches/blackhole-dynamic-visibility.patch`](third-party/patches/blackhole-dynamic-visibility.patch)）解决传统虚拟声卡常驻污染系统菜单的痛点：

- **虚拟扬声器**：`iPad (Sunshine Enhanced)`（`SunshineEnhancedSpeaker.driver`）—— 串流时自动现身并将声音路由至客户端。
- **虚拟麦克风**：`iPad Microphone (Sunshine Enhanced)`（`SunshineEnhancedMicrophone.driver`）—— 将客户端麦克风实时回传给 Mac，用于语音会议、录音或游戏开麦。
- **动态显隐与自动释放**：未串流时保持隐藏；客户端异常断开或服务退出时自动释放设备，不留“幽灵声卡”。

### USB 有线直连 iPad 与触控增强

- **USB 有线直连（VoidLink）**：基于 macOS `usbmuxd` 直连传输视频、音频与输入，摆脱 Wi-Fi 信道干扰与抖动，充分释放 120 Hz 高码率潜能。详见 [USB 有线串流指南](docs/usb_stream_tunnel.md)。
- **触控与 Apple Pencil**：默认支持 iPad 触控手势与快捷键模拟；在 **macOS 27+** 上还可配合自签名虚拟 HID 助手 `SunshineEnhancedTouch.app` 启用原生多点触控与压感倾角输入，详见 [macOS 原生触控指南](docs/macos_touch.md)。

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
git clone --recurse-submodules https://github.com/Dey410/SunshineEnhanced.git
cd SunshineEnhanced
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
# 本地未签名 DMG
scripts/macos_build.sh --skip-codesign
```

如需正式分发签名与 Apple 公证，配置 `APPLE_CODESIGN_IDENTITY="Developer ID Application: ..."` 与钥匙串 `notarytool-password` 后直接运行 `scripts/macos_build.sh`。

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
