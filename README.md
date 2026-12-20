中文 | [English](README_EN.md)

# ESP32-P4 音乐播放器

**一块 ESP32-P4 开发板加一块 5 寸触摸屏，做成带封面和滚动歌词的桌面音乐播放器。** 把歌拷进 TF 卡，插卡开机就能听，不用手机、不用联网、不用另装软件。

<p align="center"><img src="docs/playing.png" width="300" alt="播放页：封面、歌名、三行歌词、进度条和播放按钮"> <img src="docs/lyrics.png" width="300" alt="全屏歌词"> <img src="docs/library.png" width="300" alt="音乐库列表和底部迷你播放条"></p>
<p align="center"><sub>界面程序在电脑上的渲染结果，歌曲和封面是演示数据，不是真机照片。</sub></p>

| 功能 | 做法 |
| --- | --- |
| **MP3 和 WAV** | MP3（MPEG-1/2/2.5 Layer III，CBR 和 VBR）、WAV（8/16/24/32 位 PCM 和 32 位浮点），板上直接解码 |
| **滚动歌词** | 读取同名 `.lrc` 文件，当前句高亮，点封面切到全屏歌词 |
| **专辑封面** | 依次找同名 `.jpg`、文件夹里的 `cover.jpg` / `folder.jpg`、MP3 内嵌封面 |
| **中文不乱码** | 歌名、歌手、歌词支持 UTF-8、UTF-16 和 GBK；字库含简体全集、常用繁体和日文假名 |
| **触摸操作** | 曲库列表、上一首 / 下一首、拖动进度、音量、顺序 / 单曲 / 随机 |
| **出错不死机** | 没插卡、坏文件、播放中拔卡都有提示，可以重新扫描；不会格式化你的卡 |

> **状态：** ESP-IDF v5.5.3 下编译通过；解码、标签、歌词、曲库扫描和界面点击流程有电脑上的自动测试。**还没有在开发板上运行过，喇叭实际出声、屏幕和 TF 卡都没有实机验证。** 请把它当作第一版测试固件，问题请提 [issue](../../issues)。逐项测试记录见 [docs/TESTING.md](docs/TESTING.md)。

## 硬件

- **ESPP4-A 开发板**（ESP32-P4 DevKit v1.1）和配套 5 寸 MIPI-DSI 触摸屏。
- 一只小喇叭，接在板上的喇叭接口（板载 ES8311 + NS4150 功放，单声道）。
- 一张 FAT32 格式的 TF 卡。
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

1. **插卡开机**：自动扫描，显示音乐库。右上角的按钮重新扫描（换卡后点它）。
2. **点一首歌**开始播放，进入播放页。顶部一行写明声音从哪来、从哪出。
3. **点封面**切换全屏歌词，再点一下回来。
4. **拖进度条**跳转，**拖音量条**调音量。右上角切换顺序、单曲循环、随机。音量和播放模式会记住。
5. **左上角**回到音乐库，底部的小播放条可以暂停，点它回到播放页。

## 已知限制

- 板载喇叭是单声道，左右声道各取一半混在一起播放。
- 不支持 FLAC、AAC、OGG、APE。
- VBR 的 MP3 拖动进度后，时间显示可能有零点几秒到一两秒的偏差。
- 两首歌之间有短暂停顿（没有无缝播放）。
- 不联网：没有在线歌词、电台和流媒体。

## 测试

```sh
bash test/run.sh        # 在 Linux 或 WSL 里运行，需要 GCC、CMake、Ninja、libpng-dev、Python 3
```

先跑解码、标签、歌词和曲库的单元测试（带 AddressSanitizer），再用真实的 `main/ui.c` 在电脑上渲染界面，模拟触摸点击并生成 `docs/` 里的截图。

## 路线图

下面这些还没有做，欢迎参与：

- FLAC 和 AAC 解码
- 网络电台（开发板支持 2.4 GHz 和 5 GHz Wi-Fi）
- 当作遥控屏显示手机上正在播放的歌曲（Spotify、Apple Music）
- AirPlay 音箱
- 把播放器做成 [PXA](https://github.com/SmartArduino/pxa-workspace) 应用

## 相关项目

- [ESPP4-A](https://github.com/SmartArduino/ESPP4-A)：开发板资料、驱动和示例
- [PXA](https://github.com/SmartArduino/pxa-workspace)：给 ESP32 设备用的应用系统，[pxa.doit.am](https://pxa.doit.am)
- [esp32-p4-mijia-panel](https://github.com/SmartArduino/esp32-p4-mijia-panel)：米家中控屏
- [esp32-p4-home-hub](https://github.com/SmartArduino/esp32-p4-home-hub)：精简版智能家居网关
- [esp32-p4-ha-panel](https://github.com/SmartArduino/esp32-p4-ha-panel)：Home Assistant 面板，带摄像头推流
- [esp32-p4-airscope](https://github.com/SmartArduino/esp32-p4-airscope)：双频 Wi-Fi 分析仪和 BLE 扫描
- [xiaozhi-esp32-p4-a](https://github.com/SmartArduino/xiaozhi-esp32-p4-a)：小智 AI 语音助手
- [awesome-esp32-p4](https://github.com/SmartArduino/awesome-esp32-p4)：ESP32-P4 项目列表

## 致谢与许可

- MP3 解码用 [minimp3](https://github.com/lieff/minimp3)（CC0）。
- 界面用 [LVGL](https://github.com/lvgl/lvgl)（MIT），字库取自思源黑体（SIL OFL 1.1）。
- 功能设计参考过 [Aurora Player](https://github.com/UNIZERSION/aurora-player)、[ESP32-MiniWebRadio](https://github.com/schreibfaul1/ESP32-MiniWebRadio) 和 [MusicStation](https://github.com/ralihachev/MusicStation)，没有使用它们的代码。

本项目以 Apache-2.0 许可发布，第三方内容见 [NOTICE](NOTICE)。请只播放你有权播放的音乐。
