中文 | [English](README_EN.md)

# ESP32-P4 音乐播放器

**一块 ESP32-P4 开发板加一块 5 寸触摸屏，做成带封面和滚动歌词的桌面音乐终端。** TF 卡里的歌、网络电台、iPhone 隔空播放都从板上的喇叭出声；手机或电脑上的 Spotify、iPhone 上正在播放的音乐，可以拿它当遥控屏。

<p align="center"><img src="docs/playing.png" width="230" alt="播放页：封面、歌名、三行歌词、进度条和播放按钮"> <img src="docs/stations.png" width="230" alt="音源切换栏和电台列表"> <img src="docs/spotify.png" width="230" alt="Spotify 遥控页"> <img src="docs/lyrics.png" width="230" alt="全屏歌词"></p>
<p align="center"><sub>界面程序在电脑上的渲染结果，歌曲和封面是演示数据，不是真机照片。</sub></p>

**开发板资料站：** [网页烧录这个固件（测试版）](https://p4a.doit.am/flash/?app=music) · [项目介绍](https://p4a.doit.am/apps/music/) · [接线和上手教程](https://p4a.doit.am/docs/)

## 五种音源

屏幕顶部一排按钮切换音源，播放页顶部始终写明声音从哪来、从哪出。

| 音源 | 声音从哪出 | 说明 |
| --- | --- | --- |
| **本地** | 板载喇叭 | TF 卡里的 MP3 和 WAV，带封面、滚动歌词、顺序 / 单曲 / 随机 |
| **电台** | 板载喇叭 | MP3 格式的网络电台（HTTP / HTTPS），显示电台发来的歌名，可在 TF 卡上添加自己的电台 |
| **隔空** | 板载喇叭 | AirPlay 1 接收：在 iPhone、iPad 或 Mac 的隔空播放列表里选“P4 Music”，显示歌名、封面和进度 |
| **Spotify** | 手机、电脑或音箱 | 遥控屏：显示账号正在播放的歌曲、封面和同步歌词，可暂停、切歌、拖进度、调音量 |
| **iPhone** | 手机或耳机（如 AirPods） | 蓝牙遥控屏：显示 iPhone 正在播放的歌名和进度，可暂停、切歌、调音量 |

本地播放的细节：

| 功能 | 做法 |
| --- | --- |
| **MP3 和 WAV** | MP3（MPEG-1/2/2.5 Layer III，CBR 和 VBR）、WAV（8/16/24/32 位 PCM 和 32 位浮点），板上直接解码 |
| **滚动歌词** | 读取同名 `.lrc` 文件，当前句高亮，点封面切到全屏歌词 |
| **专辑封面** | 依次找同名 `.jpg`、文件夹里的 `cover.jpg` / `folder.jpg`、MP3 内嵌封面 |
| **中文不乱码** | 歌名、歌手、歌词支持 UTF-8、UTF-16 和 GBK；字库含简体全集、常用繁体和日文假名 |
| **出错不死机** | 没插卡、坏文件、播放中拔卡都有提示，可以重新扫描；不会格式化你的卡 |

> **状态：** ESP-IDF v5.5.3 下编译通过；解码、电台码流解析、Spotify 和 iPhone 的协议解析、界面点击流程都有电脑上的自动测试，电台解码还用真实电台的码流核对过。**已在 P4-A 开发板上实际运行（2027-01-02）：** 触摸界面、读取 TF 卡曲库、播放和暂停、封面和同步歌词、2.4G / 5G Wi-Fi 扫描都正常，连着 Wi-Fi 时也能读卡播放。喇叭出声和音质、长时间播放、电台播放、隔空播放、Spotify 登录、iPhone 蓝牙遥控还没有实机测试记录。请把它当作测试固件，问题请提 [issue](../../issues)。逐项测试记录见 [docs/TESTING.md](docs/TESTING.md)。

**没有做的：** Spotify 独立音箱（Spotify Connect）、AirPlay 2、把声音直接发到蓝牙耳机、CarPlay。原因见[下文](#没有做的功能和原因)。

## 硬件

- **ESPP4-A 开发板**（ESP32-P4 DevKit v1.1）和配套 5 寸 MIPI-DSI 触摸屏。
- 一只小喇叭，接在板上的喇叭接口（板载 ES8311 + NS4150 功放，单声道）。
- 一张 FAT32 格式的 TF 卡（只听电台或当遥控屏时可以不插）。
- USB-C 线或 5 V 电源。

购买：[淘宝](https://item.taobao.com/item.htm?id=1095988190697)（国内）· [Doiting store](https://www.doiting.com/product/esp32-p4-development-board-with-espp4-a-module-dual-core-risc-v-dual-band-wi-fi-6-bluetooth-5-4-mipi/)（海外）。

其他 ESP32-P4 板卡需要自己改板级配置（`main/board.c` 和 `third_party/ESPP4-A` 里的板级定义）。

## 准备 TF 卡

把音乐放进卡上的 `Music` 文件夹，可以再分三层子文件夹。没有 `Music` 文件夹时扫描整张卡。

```text
Music/
├── 夏夜的风.mp3
├── 夏夜的风.lrc        同名歌词（可选）
├── 夏夜的风.jpg        同名封面（可选）
└── 某张专辑/
    ├── 01 第一首.mp3
    ├── 02 第二首.wav
    └── cover.jpg       整个文件夹共用的封面（可选）
```

- 列表按文件名排序，`2.mp3` 排在 `10.mp3` 前面。播放页优先显示文件里的标签（ID3v1、ID3v2.2 到 2.4），没有标签时显示文件名。
- 最多列出 2000 首。
- 封面要用基线（baseline）JPEG，渐进式 JPEG 会显示默认图。
- 不支持 exFAT，64 GB 以上的卡请格式化成 FAT32。

## 安装

**直接烧录：** 从 [Releases](../../releases) 下载固件包，按包内的 [烧录说明](docs/FLASH.md) 操作。

**自己编译：** 需要 ESP-IDF v5.5 或更高版本（这里用 v5.5.3 构建）。

```sh
git clone --recursive https://github.com/SmartArduino/esp32-p4-music-player
cd esp32-p4-music-player
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

ESP32-P4 v3.x 芯片烧录需要 esptool 4.12.0 或更高版本（在 ESP-IDF 环境里 `pip install -U esptool`）。烧录会覆盖板上原有固件，要保留的话先按 [烧录说明](docs/FLASH.md) 备份。

## 使用

### 本地音乐

1. **插卡开机**：自动扫描，显示音乐库。右上角的刷新按钮重新扫描（换卡后点它）。
2. **点一首歌**开始播放，进入播放页。
3. **点封面**切换全屏歌词，再点一下回来。
4. **拖进度条**跳转，**拖音量条**调音量。右上角切换顺序、单曲循环、随机。音量和播放模式会记住。
5. **左上角**回到列表，底部的小播放条可以暂停，点它回到播放页。

### 连接 Wi-Fi

点右上角的齿轮，选择网络并输入密码（2.4 GHz 和 5 GHz 都可以）。网络会记住，下次开机自动连接。设置页会显示板子的地址，登录 Spotify 时要用。

### 网络电台

点“电台”，再点一个电台。内置了几个 MP3 电台（Radio Paradise、Radio Swiss），都是海外电台，能否连上取决于你的网络。

添加自己的电台：在 TF 卡根目录建一个 `radio.txt`，每行一个，名称和地址用逗号隔开，然后在“本地”页点刷新。

```text
# 名称,地址
我的电台,http://example.com:8000/stream.mp3
```

只支持 MP3 格式的码流。AAC 和 HLS（`.m3u8`）电台会提示“这个电台不是 MP3 格式”，国内不少电台属于这一类。`.m3u` 和 `.pls` 播放列表会取其中第一个地址。直播没有进度可拖，暂停后再播放会回到直播的当前位置。

### 隔空播放（AirPlay）

板子和手机连同一个 Wi-Fi，在 iPhone、iPad 或 Mac 的隔空播放列表里选“P4 Music”。开始投放后屏幕自动切到“隔空”，显示歌名、封面和进度。板上的播放、上一首、下一首会传回手机。

这是 AirPlay 1，不是 AirPlay 2：不能多房间同步，声音比手机上晚一两秒（看视频会对不上口型）。

### Spotify 遥控

板子不播放 Spotify 的声音。它显示你的账号在别的设备上正在播放什么，并控制那台设备。

1. 在 [Spotify 开发者后台](https://developer.spotify.com/dashboard)创建一个应用，Redirect URI 填 `http://127.0.0.1:8888/callback`，勾选 Web API。
2. 用手机或电脑的浏览器打开 `http://<板子的地址>/`，填入应用的 Client ID，按页面上的三步完成登录。授权后浏览器会跳到一个打不开的页面，这是正常的，把地址栏里的地址粘贴回设置页即可。
3. 在屏幕上点“Spotify”。先在手机或电脑上开始播放，屏幕就会跟上。

暂停、切歌、拖进度和调音量需要 Spotify Premium。歌词来自 [LRCLIB](https://lrclib.net)，查不到时只显示封面和歌名。登录凭据保存在板子的闪存里，设置页没有密码保护，只在你信任的局域网里使用。

### iPhone 遥控（蓝牙）

点“iPhone”，然后在 iPhone 的 设置 → 蓝牙 里连接“P4 Music”并同意配对。之后 iPhone 上任何 App 播放的音乐（声音照常从手机或 AirPods 出来），歌名和进度会显示在屏幕上，可以暂停、切歌、调音量。

蓝牙只传歌名和控制命令，不传声音，所以没有封面和歌词，也不能拖进度。换手机时在设置页点“忘记已配对的 iPhone”，并在手机的蓝牙设置里忽略此设备。

## 已知限制

- 板载喇叭是单声道，左右声道各取一半混在一起播放。
- 本地文件不支持 FLAC、AAC、OGG、APE；电台只支持 MP3。
- VBR 的 MP3 拖动进度后，时间显示可能有零点几秒到一两秒的偏差。
- 两首歌之间有短暂停顿（没有无缝播放）。
- 隔空播放的音量由手机控制，延迟没有做补偿。
- 同一时间只有一个音源：切换音源会停掉当前播放。

## 没有做的功能和原因

| 功能 | 原因 |
| --- | --- |
| Spotify 独立音箱（Spotify Connect） | 公开的实现（cspot）基于逆向协议，上游有曲目无法加载的未解决报告，许可证也与本项目不兼容 |
| AirPlay 2、多房间同步 | 公开的 ESP32 实现是 GPL-3.0，不能并入 Apache-2.0 工程 |
| 直接给 AirPods 等蓝牙耳机播歌 | 需要经典蓝牙（A2DP），ESPP4-A 模组的无线部分只有 Wi-Fi 和低功耗蓝牙，要另接一块经典蓝牙板 |
| CarPlay | 需要 Apple 的 MFi 认证芯片和授权，不是开源固件能合法提供的 |
| LE Audio | 需要定制无线芯片固件，且 AirPods 不支持 |

## 测试

```sh
bash test/run.sh        # 在 Linux 或 WSL 里运行，需要 GCC、CMake、Ninja、libpng-dev、Python 3
```

先跑解码、标签、歌词、曲库、电台码流、iPhone 和 Spotify 协议解析的单元测试（带 AddressSanitizer），再用真实的 `main/ui.c` 在电脑上渲染界面，模拟触摸点击并生成 `docs/` 里的截图。Spotify 的测试要用 ESP-IDF 里的 cJSON 源码，找不到时会跳过并说明。

## 路线图

下面这些还没有做，欢迎参与：

- 在真机上把五种音源逐项验证一遍
- FLAC 和 AAC 解码（AAC 能让更多电台可用）
- 电台目录搜索（Radio Browser）
- 把播放器做成 [PXA](https://github.com/SmartArduino/pxa-workspace) 应用

## 相关项目

- [ESPP4-A](https://github.com/SmartArduino/ESPP4-A)：开发板资料、驱动和示例
- [PXA](https://github.com/SmartArduino/pxa-workspace)：给 ESP32 设备用的应用系统，[pxa.doit.am](https://pxa.doit.am)
- [esp32-p4-mijia-panel](https://github.com/SmartArduino/esp32-p4-mijia-panel)：米家中控屏
- [esp32-p4-home-hub](https://github.com/SmartArduino/esp32-p4-home-hub)：精简版智能家居网关
- [esp32-p4-ha-panel](https://github.com/SmartArduino/esp32-p4-ha-panel)：Home Assistant 面板，带摄像头推流
- [esp32-p4-airscope](https://github.com/SmartArduino/esp32-p4-airscope)：双频 Wi-Fi 分析仪和 BLE 扫描
- [xiaozhi-esp32-p4-a](https://github.com/SmartArduino/xiaozhi-esp32-p4-a)：小智 AI 语音助手
- [esp32-p4-live-voice](https://github.com/SmartArduino/esp32-p4-live-voice)：用 OpenAI Live API 实时语音和画面对话，Wi-Fi 和 API Key 在网页上用蓝牙配置（非官方，还没有上板测试）
- [esp32-p4-cast](https://github.com/SmartArduino/esp32-p4-cast)：无线投屏接收器，支持安卓手机镜像、浏览器共享电脑屏幕、照片，以及隔空播放和 DLNA 音乐（已编译通过，还没有上板测试）
- [esp32-p4-matter-panel](https://github.com/SmartArduino/esp32-p4-matter-panel)：Matter 中控屏，用板上的摄像头扫码添加设备，在局域网内控制灯、窗帘、空调、门锁和传感器（已编译通过，还没有上板测试）
- [tessera-deck](https://github.com/SmartArduino/tessera-deck/tree/espp4-a)：电脑的触摸快捷键面板，用 USB 连接（移植自 MIT 开源项目，已编译通过，还没有上板测试）
- [tiny386](https://github.com/SmartArduino/tiny386/tree/espp4-a/esp/espp4a)：带屏幕键盘的 DOS 电脑，开机就是 FreeDOS，不用插卡（已编译通过，还没有上板测试）
- [esp32flight](https://github.com/SmartArduino/esp32flight/tree/espp4-a)：桌面航班雷达，显示附近飞机的航线、高度和机型（已编译通过，还没有上板测试）
- [draftling](https://github.com/SmartArduino/draftling/tree/espp4-a)：专心写作机，接键盘写 Markdown，支持拼音输入（已编译通过，还没有上板测试）
- [esp32-usb-to-airprint](https://github.com/SmartArduino/esp32-usb-to-airprint/tree/espp4-a)：让 USB 打印机支持 AirPrint 无线打印（已编译通过，还没有上板测试）
- [esp32-p4-airscope-pro](https://github.com/SmartArduino/esp32-p4-airscope-pro)：Wi-Fi 信道占用分析和抓包，存成 Wireshark 文件（已编译通过，还没有上板测试）
- [awesome-esp32-p4](https://github.com/SmartArduino/awesome-esp32-p4)：ESP32-P4 项目列表

## 致谢与许可

- MP3 解码用 [minimp3](https://github.com/lieff/minimp3)（CC0）。
- 隔空播放接收用 philippe44 为 [squeezelite-esp32](https://github.com/sle118/squeezelite-esp32) 写的 RAOP 组件（MIT）和 Apple 的 ALAC 解码器（Apache-2.0），取自 [p4-speaker](https://github.com/aviralverma-8877/p4-speaker) 整理过的版本。
- 界面用 [LVGL](https://github.com/lvgl/lvgl)（MIT），字库取自思源黑体（SIL OFL 1.1）。
- 功能设计参考过 [Aurora Player](https://github.com/UNIZERSION/aurora-player)、[ESP32-MiniWebRadio](https://github.com/schreibfaul1/ESP32-MiniWebRadio)、[MusicStation](https://github.com/ralihachev/MusicStation)、[Tab5Spotify](https://github.com/New-Kringster/Tab5Spotify)、[tab5-apple-music](https://github.com/75davide75/tab5-apple-music) 和 [esp32-p4-webradio](https://github.com/dmatking/esp32-p4-webradio)，没有使用它们的代码。

本项目以 Apache-2.0 许可发布，第三方内容见 [NOTICE](NOTICE)。请只播放你有权播放的音乐。

本项目与 Apple、Spotify 没有关联，也没有经过它们的认证。AirPlay、iPhone、AirPods、CarPlay 是 Apple Inc. 的商标，Spotify 是 Spotify AB 的商标。隔空播放接收是社区对 AirPlay 1 协议的兼容实现，其中包含各类开源接收端通用的一把密钥（见 NOTICE）；用于商业产品前请自行评估。
