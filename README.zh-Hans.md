<h1 align="center">
  <a href="assets/pectin.svg#gh-light-mode-only"><img src="assets/pectin-black.svg" alt="pectin" width="216"></a>
  <a href="assets/pectin.svg#gh-dark-mode-only"><img src="assets/pectin-white.svg" alt="pectin" width="216"></a>
</h1>

<p align="center"><b>在树莓派上运行 macOS。</b><br>一台巴掌大的电脑，也能用上你熟悉的 Mac 桌面。</p>

<p align="center">
  <a href="README.md">English</a> ·
  简体中文 ·
  <a href="README.zh-Hant.md">繁體中文</a>
</p>

<p align="center">
  <a href="#快速上手">快速上手</a> ·
  <a href="#已测试的机型">已测试的机型</a> ·
  <a href="#不支持的功能">不支持的功能</a> ·
  <a href="docs/">文档</a> ·
  <a href="https://github.com/Cam396/ProjectMalum">Project Malum</a>（姊妹项目）
</p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/overview-dark.webp">
  <img src="assets/readme/overview.webp" alt="Pectin 在树莓派上运行 macOS，支持 Metal、双显示器、Wi-Fi、蓝牙和 40 针 GPIO 排针，最高 120 fps，开源，也很容易切回原来的系统">
</picture>

Pectin 让 macOS 直接运行在 Raspberry Pi 5、Compute Module 5 或 Raspberry Pi 500+ 上，无需虚拟机。macOS 有自己独立的启动盘，想换回原来的系统，拔掉这块盘就行。

Pectin 还处于实验阶段。以下结果适用于 **macOS 27.2.1 (26B131)**。手头有闲置的存储设备，就可以[开始试用](#快速上手)。

## 接口

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/io-dark.webp">
  <img src="assets/readme/io.webp" alt="Raspberry Pi 5 的接口包括支持 GPIO、UART、I2C 和 SPI 的 40 针排针、可接 NVMe SSD 的 PCIe 接口、两个 HDMI 接口、四个 USB 接口、以太网接口、摄像头接口、Wi-Fi 和蓝牙，以及 microSD 卡槽">
</picture>

本页的结果适用于 Pi 5，表格中注明其他机型的行除外。

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| USB | 可用 | 使用 [Apple 自带的 USB 驱动](docs/apple-usb.md)。 |
| GPIO | 可用 | 支持输入、输出、上拉和下拉电阻，以及边沿触发中断。 |
| UART、I²C 和 SPI | 开发中 | macOS 目前可用 UART0、I²C1 和 SPI0，后续还会支持更多接口。 |
| 摄像头 | 可用¹ | 将 Camera Module 2 (IMX219) 接到 CAM0，即可在 QuickTime 中使用。 |

## 显示器

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/displays-dark.webp">
  <img src="assets/readme/displays.webp" alt="一台 Pi 可接两台显示器，支持 4K 60 Hz、1440p 144 Hz 和 120 Hz 超宽屏，也可以随时热插拔">
</picture>

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| 双显示器 | 可用 | 例如同时连接 **4K 60 Hz 和 1440p 144 Hz** 的显示器。 |
| 显示设置 | 可用 | 可在“系统设置”中调整分辨率、刷新率和缩放，也支持 120 Hz 超宽屏。 |
| 热插拔 | 可用 | 未连接显示器时，macOS 会使用虚拟的 1080p 桌面。 |
| HDMI 音频 | 部分可用 | 启动后可能找不到 HDMI 音频输出。 |

## 图形

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/graphics-dark.webp">
  <img src="assets/readme/graphics.webp" alt="Metal 图形由 VideoCore VII GPU 加速，最高 120 fps，支持 HiDPI 和 Liquid Glass">
</picture>

使用高刷新率显示器时，帧率最高可达 [120 fps](https://github.com/Cosmo/pectin/commit/890c130)。

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| 桌面图形 | 可用 | 支持 GPU 加速，两台显示器都使用硬件光标。拖动大窗口时仍可能卡顿。 |
| Metal 应用 | 部分可用 | Pi 5 和 CM5 支持渲染和计算。兼容性因应用而异，编译新的着色器时可能短暂停顿。 |
| Safari | 部分可用 | 有些图标可能不显示。[Issue #29](https://github.com/Cosmo/pectin/issues/29) 里有临时解决办法。 |
| HEVC 播放 | 可用 | 支持硬件解码。 |

## 网络

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/network-dark.webp">
  <img src="assets/readme/network.webp" alt="支持 WPA3 和 WPA2 的 Wi-Fi，以及千兆以太网、蓝牙和 SSH">
</picture>

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| Wi-Fi | 可用¹ | 可从 macOS 的 Wi-Fi 菜单连接 WPA2-Personal 和 WPA3-Personal 网络。 |
| 蓝牙 | 可用 | 可能要试几次才能打开。 |
| 千兆以太网和 SSH | 可用 | 三款机型均可用。 |

## 存储

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/storage-dark.webp">
  <img src="assets/readme/storage.webp" alt="可以从 NVMe、USB 或 microSD 启动。NVMe 速度超过 500 MB/s，每个系统用一块独立的盘，换盘就能切换系统">
</picture>

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| USB | 可用 | 可从 SSD、NVMe 硬盘盒或 SD 读卡器启动。 |
| NVMe | 可用 | 三款机型都能从 NVMe SSD 启动。Pi 5 使用 PCIe HAT 时，读取速度超过 500 MB/s。可在 Stats 中查看硬盘健康状态和温度。控制器必须支持 4 KiB 内存页。 |
| 内置 microSD 读卡器 | 可用 | 也可以用来启动 macOS。 |
| eMMC | 测试中 | 在 Compute Module 5 上测试。 |
| 网络启动 | 测试中 | 通过以太网启动。 |

## 散热

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/cooling-dark.webp">
  <img src="assets/readme/cooling.webp" alt="空闲时安静，忙起来最高可达 2.4 GHz。风扇按 config.txt 中的曲线运转，读数可在 Stats 中查看">
</picture>

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| 自动调频 | 可用 | 按负载在 1.5 到 2.4 GHz 之间调整。 |
| 风扇 | 可用 | 按树莓派的[风扇设置](docs/cooling.md)自动调节。 |
| 监控 | 可用 | Stats 可显示温度、时钟频率和风扇转速。 |

## 在 Pi 上原生运行

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/system-dark.webp">
  <img src="assets/readme/system.webp" alt="Raspberry Pi 5 的系统信息：四核 BCM2712、8 GB LPDDR4X、RP1 千兆以太网和 CYW43455 Wi-Fi">
</picture>

以下是 8 GB 版 Pi 5 上显示的系统信息。

| 机型 | Raspberry Pi 5 |
| --- | --- |
| **芯片** | Broadcom BCM2712，4 核 |
| **内存** | 8 GB LPDDR4X |
| **图形** | Broadcom BCM2712，支持 Metal |
| **Wi-Fi** | Broadcom CYW43455，802.11 a/b/g/n/ac |
| **以太网** | Raspberry Pi RP1，1 Gb/s |
| **音频** | HDMI，双声道，48 kHz |
| **读卡器** | 内置 SD 读卡器 |

¹ 曾在较早的构建版本中实测。测试数据和限制见[硬件测试结果](docs/status.md)。

## 不支持的功能

- Apple Pay、受 FairPlay 保护的媒体，以及其他需要 Apple [安全隔区（Secure Enclave）](docs/keystore.md#security-model-and-tradeoffs)的功能
- 神经网络引擎（Neural Engine），Pi 没有这项硬件

## 已测试的机型

| 机型 | 测试时的内存 | 启动盘 |
| --- | --- | --- |
| **Raspberry Pi 5** | 8 GB | USB SSD 或 microSD 卡 |
| 装在 CM5 IO Board 上的 **Compute Module 5** | 4 GB | PCIe NVMe SSD 或 USB SSD¹ |
| **Raspberry Pi 500+** | 16 GB | 内置 NVMe SSD、插在 USB 读卡器里的 SD 卡，或 USB SSD |

参见 [USB 启动限制](docs/apple-usb.md#usb-startup)和[硬件测试结果](docs/status.md)。

## 快速上手

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/start-dark.webp">
  <img src="assets/readme/start.webp" alt="一条命令：./pectin-prepare。适用于 Pi 5、500+ 和 CM5，切回原来的系统也很容易">
</picture>

你需要一块受支持的板子、一台配备 Apple 芯片的 Mac，以及一个闲置的 USB 存储设备、NVMe SSD 或 SD 卡，容量至少为 32 GB。**准备过程会清除所选设备上的所有数据。** 先阅读[安装工具指南](tools/prepare/README.md)，然后运行下面的命令。

```sh
./pectin-prepare
```

安装工具会从 Apple 下载 macOS，验证后写入启动盘。把启动盘接到 Pi 上，再通电开机。[首次启动](tools/prepare/README.md#first-startup)可能要等一刻钟。

如果你的 Pi 已经装好 macOS，请按[运行时组件构建指南](docs/runtime.md)操作。

[40 针排针和引脚定义](docs/header.md) · [显示器](docs/displays.md) · [密钥库](docs/keystore.md) · [Rosetta 2](docs/rosetta.md) · [UART 调试](docs/uart.md) · [散热与风扇控制](docs/cooling.md) · [开发工具](tools/README.md)

## Malum 与 Pectin

*Malum* 在拉丁语里是“苹果”，Pectin 则是苹果里的果胶。

三个人、两个项目，目标都是让 macOS 直接跑在树莓派上。

[Cam396](https://github.com/Cam396) 发起了 [Project Malum](https://github.com/Cam396/ProjectMalum)，[Cosmo](https://github.com/Cosmo) 发起了 [Pectin](https://github.com/Cosmo/pectin)，[Jeff Geerling](https://github.com/geerlingguy) 则参与两个项目的开发。Jeff 很熟悉树莓派，带来了不少硬件，还做了些大胆的实验，比如[给 Pi 装一块 AMD 显卡](https://github.com/Cosmo/pectin/issues/13)。

我们几乎从一开始就保持联系，互相分享代码、点子和测试结果。一个项目里好用的做法，往往也会用到另一个项目里。

**该选哪个？** 两个项目都能让你用上真正的 macOS 桌面，也都想让它用起来就像 Apple 专门为 Pi 做的一样。Malum 留给你的调整选项更多。Pectin 已经选好了默认设置，上手更省事。两个项目各用各的启动盘，可以都试试。

**为什么要分成两个仓库？** 这样我们可以同时尝试不同的想法，把效果最好的做法留下来。

## 致谢

Pectin 建立在 **Cam396** 的工作之上。他的 [Project Malum](https://github.com/Cam396/ProjectMalum) 展示了如何让 Apple 的内核缓存（kernelcache）适配树莓派。其他贡献者见[致谢名单](ACKNOWLEDGMENTS.md)。

## 许可证

Pectin 的原创代码和文档采用 [MIT 许可证](LICENSE)。第三方组件仍遵循各自的条款。参见[致谢与许可声明](ACKNOWLEDGMENTS.md)及[运行时组件分发说明](docs/runtime.md#runtime-distribution)。

Pectin 是一个独立项目，与 Apple 或 Raspberry Pi 均无关联。Mac 和 macOS 是 Apple Inc. 的商标。Raspberry Pi 是 Raspberry Pi Ltd. 的商标。
