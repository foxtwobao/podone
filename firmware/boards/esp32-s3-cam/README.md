# esp32-s3-cam

GOOUUU ESP32-S3-CAM 带摄像头套件（面包板 / 整机版），Podone 首个带摄像头视觉能力的板型。

## 硬件

- 主控：ESP32-S3-N16R8（实板探测为 ESP32-S3 QFN56 rev v0.2），16 MB Quad Flash，8 MB Octal PSRAM，40 MHz 晶振。
- 屏幕：ST7789 240×320 竖屏 IPS，SPI3（40 MHz），RGB565，反色开启，PWM 背光接 GPIO38。无触摸。
  - **注意**：屏幕 SPI 的 `CLK=GPIO19`、`MOSI=GPIO20` 复用了 ESP32-S3 原生 USB D-/D+ 引脚，因此烧录与串口日志必须使用板载 **CH340 TTL USB-C 口**（macOS 通常识别为 `/dev/cu.usbserial-*`），不要用 OTG 口。
- 摄像头：板载 24-pin FPC DVP 并行接口，支持 OV3660 / OV2640 自动识别（实板探测为 `OV3660 PID=0x3660 @ 0x3c`）。QVGA（320×240）RGB565 帧缓冲放 PSRAM；固件启动时按 `PID` 自动为 OV3660 开启 `vflip=1`。
- 音频：Simplex I²S，INMP441 麦克风（16000 Hz，WS=1 / SCK=2 / DIN=42）+ MAX98357A 功放（24000 Hz，DOUT=39 / BCLK=40 / LRCK=41）。无硬件回采参考信号，关闭设备端 AEC。
- 电池与供电：外接锂电池充放电检测电路，充电状态接 GPIO3（低电平有效、内部上拉），电池分压 ADC 接 GPIO14（`ADC_UNIT_2` / `ADC_CHANNEL_3`）。
- 其他：板载 WS2812B RGB LED 接 GPIO48，BOOT 按键接 GPIO0。无 IMU、无触摸屏。

所有引脚均核对过核心板原理图、面包板接线图、参考源码（`xiaozhi-esp32-main226` / `CAM203DL`）及实板串口启动日志，详见 `config.h`。

## 交互与摄像头能力

- 显示与表情复用 `components/podone/eyes`（`EyeDisplay` + `PodoneWifiUi`），通过 `EyeScreen::Rect240x320(false)` 启用 240×320 竖屏矩形无触控布局：
  - 待机/聆听/思考/说话沿用零文字大眼睛、声波嘴部动画与边缘呼吸光环；
  - 激活码与配网二维码自动切到竖屏适配布局（180×180 二维码居中，手机直接扫码配网）；
  - 拍照时在屏幕居中展示摄像头画面预览（5 秒后自动恢复大眼睛）。
- 视觉 MCP 工具：通过 `Board::GetCamera()` 自动挂载上游 `self.camera.take_photo`（同时声明 `me.xiaozhi/vision` 扩展能力），语音询问“看看这是什么”即可抓拍并上传视觉模型解析；同时保留 `self.system.reconfigure_wifi` 与 `self.screen.play_animation`。
- 按键（BOOT / GPIO0）：
  - **单击**：唤醒屏幕 / 关闭配网界面 / 启动期进配网 / 切换对话状态；
  - **长按**：唤醒屏幕并进入扫码配网模式；
  - **待机双击**：本地抓拍一帧摄像头预览到屏幕，方便验证镜头对焦与翻转方向。

## 与 waveshare-1.75c 的差异

| 项目 | waveshare-1.75c | esp32-s3-cam |
| --- | --- | --- |
| 屏幕 | CO5300 466×466 圆屏 QSPI | ST7789 240×320 竖屏 SPI3 |
| 触摸 / IMU | CST9217 + QMI8658 | 无 |
| 音频 | ES8311 + ES7210（硬件 AEC） | INMP441 + MAX98357A（Simplex，无 AEC） |
| 摄像头 | 无 | DVP OV3660 / OV2640（`self.camera.take_photo`） |
| 电源管理 | AXP2101 PMIC | GPIO3 充电检测 + GPIO14 ADC2 测电 |
| 烧录口 | 原生 USB-JTAG (`/dev/cu.usbmodem*`) | CH340 TTL (`/dev/cu.usbserial*`) |

## 构建与烧录

ESP-IDF v6.0.3，目标 `esp32s3`。在仓库根目录执行：

```bash
# 构建 lab 测试固件（OTA: http://pod.lab.home.arpa/xiaozhi/ota/）
firmware/scripts/build.sh esp32-s3-cam

# 构建并烧录（注意指定 CH340 串口）
PORT=/dev/cu.usbserial-2110 firmware/scripts/build.sh esp32-s3-cam flash

# 构建 prod 生产固件（OTA: https://pod.bot.agentone.work/xiaozhi/ota/）
firmware/scripts/build.sh --profile prod esp32-s3-cam
```

产物在 `firmware/build/esp32-s3-cam-lab/`（或 `esp32-s3-cam-prod/`）。唤醒词与 `waveshare-1.75c` 一致，为自定义“你好波波”（Multinet7，拼音 `ni hao bo bo`，阈值 20）。
