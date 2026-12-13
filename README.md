<div align="center">

<img src="docs/images/readme/app-icon.png" alt="Sunshine Enhanced for Mac 图标" width="118" />

# Sunshine Enhanced for Mac

**把你的 Mac 变成零妥协的原生低延迟游戏与桌面串流主机**

触控与 Apple Pencil 增强 · 智能虚拟显示器 · 动态显隐虚拟音频 · USB 有线直连 iPad · 原生 SwiftUI 控制台

[![macOS](https://img.shields.io/badge/macOS-15%2B%20%28Apple%20Silicon%29-000000?logo=apple&logoColor=white)](#系统要求与权限)
[![Touch](https://img.shields.io/badge/Touch-智能手势%20%2F%20Apple%20Pencil%20%2F%20原生HID-FF9F0A)](#触控与-apple-pencil)
[![UI](https://img.shields.io/badge/UI-SwiftUI%20%28简体中文%20%2F%20EN%29-0A84FF?logo=swift&logoColor=white)](#原生控制台)
[![Codec](https://img.shields.io/badge/VideoToolbox-H.264%20%2F%20HEVC%20HDR%20%2F%20AV1-30D158)](#低延迟编码)
[![License](https://img.shields.io/badge/License-GPL--3.0--only-blue.svg)](LICENSE)

[🚀 核心功能](#功能) · [🖥️ 原生控制台](#原生控制台) · [📋 系统要求](#系统要求与权限) · [📦 安装](#安装) · [🛠️ 从源码构建](#从源码构建) · [🧩 系统架构](#系统架构) · [📚 文档](#相关文档) · [🙏 致谢](#致谢)

<br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/home-dark.png" />
  <img src="docs/images/readme/home-light.png" alt="主页：iPad Pro 通过 USB 以 120 fps 串流，下方是帧率、码率和主机延迟曲线" />
</picture>

</div>

Sunshine Enhanced for Mac 是一个只为 macOS 打造的串流主机，兼容 [Moonlight](https://moonlight-stream.org/) 与 VoidLink 客户端。它基于 Sunshine、Apollo 与 Vibepollo，去掉了浏览器管理页面和 Windows、Linux 部分，改用原生 SwiftUI 应用与菜单栏管理后台的串流服务。

它主要围绕 Mac 和 iPad 的搭配：iPad 可以通过 USB 数据线连接，成为 Mac 的副屏或接管整块桌面；手指、Apple Pencil 和屏幕键盘的输入，都按 macOS 的操作习惯转换。

<details>
<summary><strong>English</strong></summary>

<br />

Sunshine Enhanced for Mac is a game and desktop streaming host for macOS only, for Moonlight and VoidLink clients. It builds on Sunshine, Apollo and Vibepollo, drops the browser console and the Windows and Linux code, and manages its service from a native SwiftUI app and menu bar panel (Simplified Chinese and English).

It is made for using an iPad with a Mac: wired streaming over USB (`usbmuxd`), virtual displays that extend or replace the Mac's desktop depending on how the device connects, touch and Apple Pencil input that behaves like macOS expects, on-demand virtual audio devices, and a synchronous VideoToolbox encoder (`H.264`, `HEVC` 10-bit HDR, `AV1`). Licensed under `GPL-3.0-only`.

</details>

---

## 功能

### iPad 当作 Mac 的屏幕

串流开始时，服务按设备请求的分辨率和刷新率创建一块虚拟显示器，可以设置任意 HiDPI 缩放：在高分辨率的 iPad 上，文字清晰，控件也更好用手指点。串流结束或暂停超时后，原来的显示器排列会恢复。

<table>
  <tr>
    <td align="center" width="33%" valign="top">
      <img src="src_assets/macos/assets/desktop-auto.png" alt="桌面（自动）" width="168" /><br />
      <strong>桌面（自动）</strong><br />
      <sub>根据连接方式选择：USB 或家庭 Wi-Fi 时扩展，从外面远程连接时替换主屏。</sub>
    </td>
    <td align="center" width="33%" valign="top">
      <img src="src_assets/macos/assets/desktop-extend.png" alt="桌面 · 扩展" width="168" /><br />
      <strong>桌面 · 扩展</strong><br />
      <sub>iPad 作为副屏，放在 Mac 屏幕旁边，每台设备记住自己的位置。</sub>
    </td>
    <td align="center" width="33%" valign="top">
      <img src="src_assets/macos/assets/desktop-replace.png" alt="桌面 · 替换主屏" width="168" /><br />
      <strong>桌面 · 替换主屏</strong><br />
      <sub>关闭 Mac 的物理显示器，菜单栏和程序坞移到 iPad 上，结束后自动恢复。</sub>
    </td>
  </tr>
</table>

「显示器」页集中管理这些设置：拖动 iPad 调整位置，查看每台设备的虚拟显示器、这台 Mac 的显示器和默认设置。

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/displays-dark.png" />
  <img src="docs/images/readme/displays-light.png" alt="显示器页：Studio Display 右侧是正在串流的 iPad Pro，下方是各设备的虚拟显示器" />
</picture>

### 触控与 Apple Pencil

- **按落点识别手势**（[`touch_gesture.h`](src/platform/macos/touch_gesture.h)）：在内容区单指滚动，带惯性；在文本和列表里横向划选；在标题栏、滑块、滚动条和 Dock 上直接拖动。双指可以缩放、旋转、滚动和右键，多指滑动可以切换桌面、打开调度中心和 App Exposé。
- **触控反馈**（[`touch_feedback.h`](src/platform/macos/touch_feedback.h)）：轻点时出现圆环；长按变色，表示进入拖动；继续按住会切换提示，松手弹出右键菜单。
- **Apple Pencil**：压感、倾角、悬停和侧键单独传给 Mac，可以当数位板用。VoidLink 的笔还会传笔身的旋转角度，触控板的缩放和旋转手势也能直接用。
- **屏幕键盘**（[`text_input_policy.h`](src/platform/macos/text_input_policy.h)）：可以直接输入中文和 Emoji，也支持 iPad 键盘的快捷键。
- **macOS 27 原生触控**（[说明](docs/macos_touch.md)）：用开发证书为触控助手签名后，每块串流屏幕都会成为系统识别的触摸屏。没有签名，或系统低于 macOS 27 时，自动使用上面的手势识别。

### USB 有线连接

VoidLink 可以通过 macOS 的 `usbmuxd` 走数据线串流，不受 Wi-Fi 干扰和信道拥挤影响，在 120 Hz、高码率下更稳定。配置和排障见 [USB 有线串流指南](docs/usb_stream_tunnel.md)。

### 声音与麦克风

内置两个基于 [BlackHole](https://github.com/ExistentialAudio/BlackHole) 的虚拟音频设备，[补丁](third-party/patches/blackhole-dynamic-visibility.patch)让它们只在串流时出现在系统的声音列表里：

- **iPad (Sunshine Enhanced)**：Mac 的声音通过它传到设备上播放。
- **iPad Microphone (Sunshine Enhanced)**：设备的麦克风成为 Mac 的输入设备，可以用来开会、录音和语音聊天。

设备断开或服务退出时，它们会自动释放，不会留在系统里。

### 低延迟编码

编码器（[`vt_encoder.mm`](src/platform/macos/vt_encoder.mm)）把 ScreenCaptureKit 采集到的画面直接交给 `VTCompressionSession`，同步等每一帧编码完成：

- 每帧采集后立即编码，没有排队，静止画面也不会拖着上一帧不放。
- 设备请求关键帧时，下一帧就是关键帧，丢包后恢复得更快。
- 记录每一帧实际的编码时间，就是主页上的「主机延迟」。
- 串流中可以随时调整码率，立即生效。
- 支持 H.264、HEVC（包括 10-bit HDR）和 AV1。

---

## 原生控制台

应用管理着后台服务，支持简体中文和英文、浅色和深色外观，可以开机自动启动。首次打开时有 4 步引导：授予权限、安装虚拟音频设备、确认连接方式、配对第一台设备。按 `⌘K` 可以搜索页面、设置、设备和常用操作。

<table>
  <tr>
    <td align="center" width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/apps-dark.png" />
        <img src="docs/images/readme/apps-light.png" alt="应用页" width="100%" />
      </picture>
      <br /><strong>应用</strong><br />
      <sub>设备上看到的应用和封面，封面可以用图片或应用图标生成。拖动卡片调整顺序；可以设置在应用启动前后运行的命令，包括「快捷指令」。</sub>
    </td>
    <td align="center" width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/devices-dark.png" />
        <img src="docs/images/readme/devices-light.png" alt="设备页" width="100%" />
      </picture>
      <br /><strong>设备</strong><br />
      <sub>每台设备有自己的缩放、分辨率、布局、输入权限，以及连接和断开时运行的命令；打开一个开关，所有设备就使用相同的选项。</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/doctor-dark.png" />
        <img src="docs/images/readme/doctor-light.png" alt="诊断与网络页" width="100%" />
      </picture>
      <br /><strong>诊断与网络</strong><br />
      <sub>显示 Mac 到设备的连接路径，可以分别 ping 路由器和设备，找出是哪一段丢包。发现的问题排在最前面，每项都带修复按钮；可以导出去除隐私信息的诊断包。</sub>
    </td>
    <td align="center" width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/history-dark.png" />
        <img src="docs/images/readme/history-light.png" alt="串流历史页" width="100%" />
      </picture>
      <br /><strong>串流历史</strong><br />
      <sub>按天列出每次串流，旁边是最近 14 天按设备和连接方式的统计。打开一次串流，可以看到帧率、码率和主机延迟曲线，以及被判定为「有波动」的原因。</sub>
    </td>
  </tr>
</table>

<table>
  <tr>
    <td width="36%" align="center" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/readme/menubar-dark.png" />
        <img src="docs/images/readme/menubar-light.png" alt="菜单栏面板" width="300" />
      </picture>
    </td>
    <td valign="top">
      <strong>主页与菜单栏</strong>
      <ul>
        <li>平时显示 Mac 的状态、显示器排列和已配对的设备，可以快速切换保持唤醒、Mac 声音和设备麦克风。</li>
        <li>串流时显示帧率、码率和主机延迟，可以拖动调整目标码率，调整 UI 缩放和丢包保护，设置计时器，或者让设备刷新画面。</li>
        <li>设备开始串流和最后一台设备断开时会发通知，可以关闭。</li>
      </ul>
      <strong>测试工具箱</strong>
      <ul>
        <li>延迟时钟、触控与 Apple Pencil 画板、帧率流畅度与音画同步，会直接在对应的屏幕上打开。</li>
        <li>麦克风测试显示 Mac 收到的音量。</li>
      </ul>
    </td>
  </tr>
</table>

---

## 系统要求与权限

| 项目 | 说明 |
| :--- | :--- |
| 系统 | macOS 15 (Sequoia) 及以上，仅支持 Apple 芯片 |
| 屏幕录制 | 必需，用于采集画面 |
| 辅助功能 | 必需，用于模拟鼠标、键盘和触控输入 |
| 本地网络 | 必需，用于 Bonjour 发现和局域网连接 |
| 系统音频录制 | 需要时授予，用于把 Mac 的声音传给设备 |
| 客户端 | [Moonlight](https://moonlight-stream.org/)（各平台）；或在 iPad、iPhone 上使用 VoidLink，支持 USB 连接和完整的触控、Apple Pencil 输入 |

随时可以在「工具 → 诊断与网络」里检查权限、虚拟音频设备和端口。

---

## 安装

1. 从 [Releases](https://github.com/Dey410/SunshineEnhancedforMac/releases/latest) 下载 `SunshineEnhanced-macOS-arm64.dmg`，打开后把 **Sunshine Enhanced for Mac** 拖进「应用程序」。
2. 本应用没有经过 Apple 公证，第一次打开时 macOS 会提示无法验证开发者。前往「系统设置 → 隐私与安全性」，在页面底部点「仍要打开」。
3. 跟着首次打开时的引导，授予[所需权限](#系统要求与权限)、安装虚拟音频设备、确认连接方式。
4. 在 iPad、iPhone 或其他设备上打开 Moonlight 或 VoidLink，添加这台 Mac，再在 Mac 上的应用里输入设备显示的 4 位 PIN，完成配对。

应用会自动检查 GitHub 上的新版本。从 v1.1.0 起，安装包都用同一张证书签名，更新后已授予的权限会保留。从更早的版本或自己打包的版本升级，可能需要重新授权一次；如果权限开关显示已打开，应用却仍提示没有权限，先在列表里用「−」删掉旧条目，再重新添加。

想自己编译，见下面的「从源码构建」。

---

## 从源码构建

### 1. 安装依赖

需要 Xcode（包含 Swift 6 工具链）和 [Homebrew](https://brew.sh/)：

```bash
brew install cmake ninja pkgconf icu4c@78 miniupnpc openssl@3 opus
```

> 用 `scripts/macos_build.sh` 打包 DMG 时还需要 `llvm`，脚本的 `deps` 步骤会检查并安装。

### 2. 获取源码

```bash
git clone --recurse-submodules https://github.com/Dey410/SunshineEnhancedforMac.git
cd SunshineEnhancedforMac
```

### 3. 配置与编译

> 建议在「钥匙串访问」里创建一个本地的代码签名证书（例如 `Sunshine Enhanced Local Dev`），并传给 `APPLE_CODESIGN_IDENTITY`。签名身份不变，重新编译后就不用重新授予屏幕录制和辅助功能权限。

```bash
cmake -B cmake-build-dev.noindex -S . -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DICU_ROOT="$(brew --prefix icu4c@78)" \
  -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
  -DOpus_ROOT_DIR="$(brew --prefix opus)" \
  -DAPPLE_CODESIGN_IDENTITY="Sunshine Enhanced Local Dev"

cmake --build cmake-build-dev.noindex --target sunshine
```

### 4. 安装到「应用程序」并启动

```bash
scripts/macos_dev_install.sh
```

### 5. 安装虚拟音频设备（推荐）

脚本把应用里的 `SunshineEnhancedSpeaker.driver` 和 `SunshineEnhancedMicrophone.driver` 安装到 `/Library/Audio/Plug-Ins/HAL`，并重启 Core Audio：

```bash
sudo scripts/macos_install_virtual_speaker.sh
```

卸载：

```bash
sudo scripts/macos_install_virtual_speaker.sh --uninstall
```

### 6. 打包 DMG

用本地证书签名，更新版本后已授予的权限仍然有效：

```bash
APPLE_CODESIGN_IDENTITY="Sunshine Enhanced Local Dev" scripts/macos_build.sh --skip-notarize
```

没有证书时使用临时签名，每次更新后都要重新授予权限：

```bash
scripts/macos_build.sh --skip-codesign
```

DMG 生成在 `build/cpack_artifacts/`。不同签名方式在其他 Mac 上的表现：

| 签名方式 | 下载后首次打开 |
| :--- | :--- |
| 自签名或临时签名 | 提示无法验证开发者，需要在「系统设置 → 隐私与安全性」点击「仍要打开」 |
| Developer ID 签名并公证 | 没有安全警告 |

正式发布请推送版本 tag，交给 CI 打包，见下面的「8. 发布新版本」。本地也能用 Developer ID 签名并公证：设置 `APPLE_CODESIGN_IDENTITY="Developer ID Application: ..."`，在钥匙串里保存 `notarytool-password`，然后运行 `scripts/macos_build.sh`。

> 本地打包会带上 Homebrew 的动态库，因此只能在不低于本机系统版本的 macOS 上运行。要支持 macOS 15 及以上，请用 GitHub Actions 的 `ci-macos` 工作流打包。

### 7. 运行测试

```bash
# C++、Objective-C++ 与集成测试
ctest --test-dir cmake-build-dev.noindex --output-on-failure

# SwiftUI 应用与 HostKit 测试
swift test --package-path macos/SunshineEnhanced
```

### 8. 发布新版本

推送 `v` 开头的版本 tag 后，CI 会用 `release` 环境里的证书签名，打包支持 macOS 15 及以上的 DMG。配好公证信息时还会提交公证并装订。最后建一个附带 `SunshineEnhanced-macOS-arm64.dmg` 的草稿 Release，写好说明后手动发布。应用的更新检查只认已发布的 Release 和这个文件名。

```bash
git tag -a v1.1.0 -m "Sunshine Enhanced for Mac v1.1.0"
git push origin v1.1.0
```

**第一次发布前，设置签名证书（只做一次）：**

1. 打开「钥匙串访问 → 证书助理 → 创建证书」：名称填 `Sunshine Enhanced`，身份类型选「自签名根证书」，证书类型选「代码签名」，勾选「让我覆盖默认值」并把有效期改长（例如 3650 天）。
2. 在「我的证书」里把它导出为 `.p12` 文件，设置一个导出密码。
3. 创建只有版本 tag 能用的 `release` 环境，存入三个 Secret。第二条 `gh secret set` 会提示你粘贴导出密码：

```bash
gh api -X PUT repos/Dey410/SunshineEnhancedforMac/environments/release \
  -F 'deployment_branch_policy[protected_branches]=false' \
  -F 'deployment_branch_policy[custom_branch_policies]=true'
gh api -X POST repos/Dey410/SunshineEnhancedforMac/environments/release/deployment-branch-policies \
  -f name='v*' -f type=tag
base64 -i SunshineEnhanced.p12 | gh secret set APPLE_DEVELOPER_ID_APPLICATION_CERTIFICATE_BASE64 --env release
gh secret set APPLE_DEVELOPER_ID_APPLICATION_CERTIFICATE_P12_PASSWORD --env release
gh secret set APPLE_CODESIGN_IDENTITY --env release --body "Sunshine Enhanced"
```

存好后删除 `.p12` 文件。之后不要再换证书：macOS 按签名记住用户授予的权限，换了证书，所有用户都得重新授权一次。本地打包也用这个证书，自己 Mac 上的权限就能在本地版和发布版之间通用。

**以后换成 Developer ID：** 加入 Apple Developer Program 后，把这三个 Secret 换成 Developer ID Application 证书（`APPLE_CODESIGN_IDENTITY` 填 `Developer ID Application: 名字 (TEAMID)`），再在 `release` 环境里加上 `APPLE_ID`、`APPLE_TEAM_ID` 和 `APPLE_NOTARYTOOL_PASSWORD`。CI 会自动启用 hardened runtime、提交公证并装订。换证书的那一版，用户需要重新授权一次。

### 系统架构

```mermaid
flowchart LR
    subgraph App["Sunshine Enhanced for Mac.app（SwiftUI · Swift 6）"]
        UI["AppUI<br/>主窗口 / 菜单栏 / 工具 / 设置"]
        HK["HostKit<br/>进程管理 / 本地路由表 / 证书指纹校验"]
        UI <--> HK
    end

    subgraph Service["串流服务（C++23 / Objective-C++）"]
        API["本地 HTTPS 管理接口<br/>127.0.0.1 + Token + SHA-256 Pin"]
        CAP["ScreenCaptureKit 采集"]
        VT["VideoToolbox 同步编码<br/>H.264 / HEVC HDR / AV1"]
        VD["虚拟显示器与自动布局"]
        AU["虚拟扬声器与麦克风"]
        USB["usbmuxd USB 通道<br/>+ 局域网 / IPv6"]
        CAP --> VT --> USB
        VD --> CAP
        AU --> USB
    end

    subgraph Clients["客户端"]
        VL["VoidLink（iPad / iPhone）<br/>USB / Wi-Fi / 触控与 Apple Pencil"]
        ML["Moonlight（各平台）<br/>局域网 / 远程"]
    end

    HK <-- "Socket Pair（--native-host-fd）<br/>生命周期 · 事件 · 路由表" --> Service
    HK <-- "本地 HTTPS" --> API
    USB <--> VL
    USB <--> ML
```

---

## 相关文档

| 文档 | 内容 |
| :--- | :--- |
| [USB 有线串流指南](docs/usb_stream_tunnel.md) | 用数据线连接 iPad（VoidLink）的配置与排障 |
| [macOS 原生触控](docs/macos_touch.md) | 为触控助手签名，开启 macOS 27 的原生多点触控 |
| [原生应用开发说明](macos/SunshineEnhanced/README.md) | `HostKit` / `AppUI` 的结构、与服务的通信协议，以及用假服务调试界面 |
| [配置项参考](docs/configuration.md) | 服务的全部配置项 |

---

## 致谢

本项目建立在开源串流社区多年的工作之上，感谢以下项目和它们的贡献者：

- [Sunshine](https://github.com/LizardByte/Sunshine)：开源的自托管游戏串流服务
- [Apollo](https://github.com/ClassicOldSong/Apollo)：虚拟显示器管理与按设备划分的权限
- [Vibepollo](https://github.com/Nonary/Vibepollo)：本项目的代码基础
- [BlackHole](https://github.com/ExistentialAudio/BlackHole)：虚拟音频驱动
- VoidLink 输入兼容参考了 [voidlink-c](https://github.com/TrueZhuangJia/voidlink-c) 和 [CanvasHost](https://github.com/The-Fried-Fish/CanvasHost)，详见 [NOTICE](NOTICE)

---

## 开源协议

本项目以 [GNU General Public License v3.0](LICENSE)（`GPL-3.0-only`）发布，第三方声明见 [NOTICE](NOTICE)。
