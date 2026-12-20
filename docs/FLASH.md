# ESP32-P4 音乐播放器 0.1.0 测试固件

用于 SmartArduino ESPP4-A DevKit v1.1、5 英寸 ST7102 / ST7123 兼容触控、16 MB Flash。目标 ESP32-P4 芯片版本 v3.1 至 v3.99。**未经实板验证。** 只适用于这块开发板，其他 ESP32-P4 板卡需要重新适配，不要把它刷到别的板子上。

烧录会更换引导、分区表和应用。板上已有 PXA、小智等系统时，先备份原固件，核对模组、芯片版本和目标串口。以下命令供确认后手动执行，使用 ESP-IDF 5.5.3 环境中的 esptool（4.12.0 或更高）。在解压目录打开 PowerShell，将 COMxx 替换为 UART-DEBUG 口的实际串口。

备份原固件（16 MB，约需几分钟），以后想恢复时把这个文件写回 0x0：

```powershell
python -m esptool --chip esp32p4 --port COMxx --baud 460800 read_flash 0 0x1000000 backup.bin
```

烧录：

```powershell
python -m esptool --chip esp32p4 --port COMxx chip_id
python -m esptool --chip esp32p4 --port COMxx --baud 460800 write_flash "@flash_args"
```

必须保持压缩包原目录结构。参数为 DIO、80 MHz、16 MB，无需执行全片擦除。

| 偏移量 | 文件 |
| --- | --- |
| 0x2000 | bootloader/bootloader.bin |
| 0x9000 | partition_table/partition-table.bin |
| 0x10000 | music.bin |

恢复原固件：

```powershell
python -m esptool --chip esp32p4 --port COMxx --baud 460800 write_flash 0 backup.bin
```

## 首次使用

1. 把 MP3 或 WAV 放进 FAT32 格式 TF 卡的 `Music` 文件夹，插卡，在喇叭接口接一只喇叭。
2. 上电后应看到“音乐库”和歌曲列表。没有卡时显示“没有检测到 TF 卡”，插卡后点“重新扫描”。
3. 点一首歌，确认喇叭出声、进度在走、触摸四角都能点到。

固件不联网，不保存任何账号信息，只在 NVS 里记住音量和播放模式。固件不会格式化或写入 TF 卡。

遇到问题请带上串口日志到 https://github.com/SmartArduino/esp32-p4-music-player/issues 反馈。
