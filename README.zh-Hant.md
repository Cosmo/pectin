<h1 align="center">
  <a href="assets/pectin.svg#gh-light-mode-only"><img src="assets/pectin-black.svg" alt="pectin" width="216"></a>
  <a href="assets/pectin.svg#gh-dark-mode-only"><img src="assets/pectin-white.svg" alt="pectin" width="216"></a>
</h1>

<p align="center"><b>在 Raspberry Pi 上執行 macOS。</b><br>手掌大小的電腦，也能用上你熟悉的 Mac 桌面。</p>

<p align="center">
  <a href="README.md">English</a> ·
  <a href="README.zh-Hans.md">简体中文</a> ·
  繁體中文
</p>

<p align="center">
  <a href="#開始使用">開始使用</a> ·
  <a href="#已測試的機型">已測試的機型</a> ·
  <a href="#不支援的功能">不支援的功能</a> ·
  <a href="docs/">文件</a> ·
  <a href="https://github.com/Cam396/ProjectMalum">Project Malum</a>（姊妹專案）
</p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/overview-dark.webp">
  <img src="assets/readme/overview.webp" alt="Pectin 在 Raspberry Pi 上執行 macOS，支援 Metal、雙螢幕、Wi-Fi、藍牙和 40 針 GPIO 排針，最高 120 fps，開放原始碼，也能輕鬆切回原本的系統">
</picture>

Pectin 讓 macOS 直接在 Raspberry Pi 5、Compute Module 5 或 Raspberry Pi 500+ 上執行，不用開虛擬機器。macOS 有自己的開機磁碟，拔掉它就能回到原本的系統。

Pectin 仍在實驗階段。下列結果適用於 **macOS 27.2.1 (26B131)**。有閒置的儲存裝置，就可以[開始試用](#開始使用)。

## 連接埠

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/io-dark.webp">
  <img src="assets/readme/io.webp" alt="Raspberry Pi 5 的連接介面包括支援 GPIO、UART、I2C 和 SPI 的 40 針排針、可連接 NVMe SSD 的 PCIe 介面、兩個 HDMI 埠、四個 USB 埠、乙太網路埠、相機接頭、Wi-Fi 和藍牙，以及 microSD 卡槽">
</picture>

本頁的結果適用於 Pi 5，表格中另有註明機型的列除外。

| 功能 | 狀態 | 說明 |
| --- | --- | --- |
| USB | 可用 | 使用 [Apple 自家的 USB 驅動程式](docs/apple-usb.md)。 |
| GPIO | 可用 | 支援輸入、輸出、上拉和下拉電阻，以及邊緣觸發中斷。 |
| UART、I²C 和 SPI | 開發中 | macOS 目前可使用 UART0、I²C1 和 SPI0，之後還會支援更多介面。 |
| 相機 | 可用¹ | 將 Camera Module 2 (IMX219) 接到 CAM0，就能在 QuickTime 裡使用。 |

## 螢幕

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/displays-dark.webp">
  <img src="assets/readme/displays.webp" alt="一台 Pi 可接兩台螢幕，支援 4K 60 Hz、1440p 144 Hz 及 120 Hz 的超寬螢幕，也能隨時熱插拔">
</picture>

| 功能 | 狀態 | 說明 |
| --- | --- | --- |
| 雙螢幕 | 可用 | 例如同時接上 **4K 60 Hz 和 1440p 144 Hz** 的螢幕。 |
| 顯示器設定 | 可用 | 可在「系統設定」調整解析度、更新率和縮放比例，也支援 120 Hz 的超寬螢幕。 |
| 熱插拔 | 可用 | 沒接螢幕時，macOS 會使用虛擬的 1080p 桌面。 |
| HDMI 音訊 | 部分可用 | 開機後可能找不到 HDMI 音訊輸出。 |

## 圖形

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/graphics-dark.webp">
  <img src="assets/readme/graphics.webp" alt="Metal 圖形由 VideoCore VII GPU 加速，最高 120 fps，支援 HiDPI 和 Liquid Glass">
</picture>

搭配高更新率的螢幕，最高可達 [120 fps](https://github.com/Cosmo/pectin/commit/890c130)。

| 功能 | 狀態 | 說明 |
| --- | --- | --- |
| 桌面圖形 | 可用 | 支援 GPU 加速，兩台螢幕都使用硬體游標。拖曳大視窗時，畫面有時還是會卡一下。 |
| Metal App | 部分可用 | Pi 5 和 CM5 支援算繪和運算。相容性因 App 而異，編譯新的著色器時可能會停頓一下。 |
| Safari | 部分可用 | 有些圖示可能不會顯示，[Issue #29](https://github.com/Cosmo/pectin/issues/29) 提供了暫時的解法。 |
| HEVC 播放 | 可用 | 支援硬體解碼。 |

## 網路

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/network-dark.webp">
  <img src="assets/readme/network.webp" alt="支援 WPA3 和 WPA2 的 Wi-Fi，以及 Gigabit 乙太網路、藍牙和 SSH">
</picture>

| 功能 | 狀態 | 說明 |
| --- | --- | --- |
| Wi-Fi | 可用¹ | 可用 macOS 的 Wi-Fi 選單連線至採用 WPA2-Personal 或 WPA3-Personal 的網路。 |
| 藍牙 | 可用 | 有時要試幾次才能開啟。 |
| Gigabit 乙太網路和 SSH | 可用 | 三款機型皆可使用。 |

## 儲存

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/storage-dark.webp">
  <img src="assets/readme/storage.webp" alt="可從 NVMe、USB 或 microSD 開機。NVMe 速度超過 500 MB/s，每套系統各用一個儲存裝置，換個裝置就能切換系統">
</picture>

| 功能 | 狀態 | 說明 |
| --- | --- | --- |
| USB | 可用 | 可從 SSD、NVMe 外接盒或 SD 讀卡機開機。 |
| NVMe | 可用 | 三款機型都能從 NVMe SSD 開機。Pi 5 搭配 PCIe HAT 時，讀取速度超過 500 MB/s。可在 Stats 查看磁碟的健康狀態和溫度。控制器須支援 4 KiB 的記憶體分頁。 |
| 內建 microSD 讀卡機 | 可用 | 也能用來啟動 macOS。 |
| eMMC | 測試中 | 在 Compute Module 5 上測試。 |
| 網路開機 | 測試中 | 透過乙太網路開機。 |

## 散熱

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/cooling-dark.webp">
  <img src="assets/readme/cooling.webp" alt="閒置時安靜，忙起來最高可達 2.4 GHz。風扇依照 config.txt 裡的曲線運轉，數值可在 Stats 裡查看">
</picture>

| 功能 | 狀態 | 說明 |
| --- | --- | --- |
| 自動調整時脈 | 可用 | 依負載在 1.5 到 2.4 GHz 之間調整。 |
| 風扇 | 可用 | 依 Raspberry Pi 的[風扇設定](docs/cooling.md)自動調整轉速。 |
| 監測 | 可用 | Stats 會顯示溫度、時脈和風扇轉速。 |

## 直接在 Pi 上執行

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/system-dark.webp">
  <img src="assets/readme/system.webp" alt="Raspberry Pi 5 的系統資訊：四核心 BCM2712、8 GB LPDDR4X、RP1 Gigabit 乙太網路和 CYW43455 Wi-Fi">
</picture>

這是 8 GB 版 Pi 5 上顯示的系統資訊。

| 機型 | Raspberry Pi 5 |
| --- | --- |
| **晶片** | Broadcom BCM2712，4 核心 |
| **記憶體** | 8 GB LPDDR4X |
| **圖形** | Broadcom BCM2712，支援 Metal |
| **Wi-Fi** | Broadcom CYW43455，802.11 a/b/g/n/ac |
| **乙太網路** | Raspberry Pi RP1，1 Gb/s |
| **音訊** | HDMI，2 聲道，48 kHz |
| **讀卡機** | 內建 SD 讀卡機 |

¹ 曾在較早的建置版本上實測。測試數據和限制請見[硬體測試結果](docs/status.md)。

## 不支援的功能

- Apple Pay、受 FairPlay 保護的媒體，以及其他需要 Apple [安全隔離區（Secure Enclave）](docs/keystore.md#security-model-and-tradeoffs)的功能
- 神經網路引擎（Neural Engine），Pi 沒有這項硬體

## 已測試的機型

| 機型 | 測試時的記憶體 | 開機磁碟 |
| --- | --- | --- |
| **Raspberry Pi 5** | 8 GB | USB SSD 或 microSD 卡 |
| 裝在 CM5 IO Board 上的 **Compute Module 5** | 4 GB | PCIe NVMe SSD 或 USB SSD¹ |
| **Raspberry Pi 500+** | 16 GB | 內建 NVMe SSD、插在 USB 讀卡機裡的 SD 卡，或 USB SSD |

請參考 [USB 開機的限制](docs/apple-usb.md#usb-startup)和[硬體測試結果](docs/status.md)。

## 開始使用

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/readme/start-dark.webp">
  <img src="assets/readme/start.webp" alt="只需一行指令：./pectin-prepare。適用於 Pi 5、500+ 和 CM5，想切回原本的系統也很簡單">
</picture>

你需要一塊支援的板子、一台搭載 Apple 晶片的 Mac，以及閒置的 USB 儲存裝置、NVMe SSD 或 SD 卡，容量至少 32 GB。**準備過程會清除所選裝置上的所有資料。** 先看[安裝工具指南](tools/prepare/README.md)，再執行下列指令。

```sh
./pectin-prepare
```

安裝工具會從 Apple 下載 macOS，驗證後寫入開機磁碟。把開機磁碟接到 Pi，再接上電源開機。[第一次開機](tools/prepare/README.md#first-startup)可能要等 15 分鐘。

如果你的 Pi 已經裝好 macOS，請依照[執行階段元件建置指南](docs/runtime.md)操作。

[40 針排針與腳位配置](docs/header.md) · [螢幕](docs/displays.md) · [金鑰庫](docs/keystore.md) · [Rosetta 2](docs/rosetta.md) · [UART 除錯](docs/uart.md) · [散熱與風扇控制](docs/cooling.md) · [開發工具](tools/README.md)

## Malum 與 Pectin

*Malum* 是拉丁文的「蘋果」，Pectin 則是蘋果裡的果膠。

三個人、兩個專案，目標都是讓 macOS 直接在 Raspberry Pi 上執行。

[Cam396](https://github.com/Cam396) 發起了 [Project Malum](https://github.com/Cam396/ProjectMalum)，[Cosmo](https://github.com/Cosmo) 發起了 [Pectin](https://github.com/Cosmo/pectin)，[Jeff Geerling](https://github.com/geerlingguy) 則協助開發兩個專案。Jeff 對 Raspberry Pi 很熟，帶來了不少硬體，也動手做了些大膽的實驗，像是[在 Pi 上裝一張 AMD 顯示卡](https://github.com/Cosmo/pectin/issues/13)。

我們幾乎從一開始就保持聯絡，彼此分享程式碼、點子和測試結果。其中一個專案找到好用的做法，另一個也常會跟著採用。

**該選哪一個？** 兩個專案都能讓你用到真正的 macOS 桌面，也都希望用起來就像是 Apple 專為 Pi 做的一樣。Malum 有更多選項，可以照自己的需求調整。Pectin 已經選好預設設定，用起來更省事。兩個專案各用自己的開機磁碟，所以可以都試試看。

**為什麼要分成兩個儲存庫？** 這樣就能同時試不同的做法，把效果最好的留下來。

## 致謝

Pectin 以 **Cam396** 的工作為基礎。他的 [Project Malum](https://github.com/Cam396/ProjectMalum) 示範了如何調整 Apple 的核心快取（kernelcache），讓它能在 Raspberry Pi 上使用。其他貢獻者請見[致謝名單](ACKNOWLEDGMENTS.md)。

## 授權

Pectin 的原創程式碼與文件採用 [MIT 授權條款](LICENSE)。第三方元件仍依各自的條款授權。請參考[致謝與授權聲明](ACKNOWLEDGMENTS.md)和[執行階段元件的散布說明](docs/runtime.md#runtime-distribution)。

Pectin 是獨立專案，與 Apple 或 Raspberry Pi 均無隸屬或關聯。Mac 和 macOS 是 Apple Inc. 的商標。Raspberry Pi 是 Raspberry Pi Ltd. 的商標。
