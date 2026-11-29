/*
 * esp32-s3-cam 板级参数（GOOUUU ESP32-S3-CAM + ST7789 240x320 + INMP441 + MAX98357A + 锂电池检测）。
 *
 * 来源 A：资料包核心板原理图（CAM开发板引脚图片1.png）
 * 来源 B：资料包面包板接线图（CAM开发接线图2.jpg / CAM开发板接线图2.jpg）
 * 来源 C：资料包参考源码（xiaozhi-esp32-main226 / CAM203DL）与上游小智 v2.6.0
 *         main/boards/bread-compact-wifi-s3cam/config.h、power_manager.h
 * 来源 D：2026-11-29 实板串口与 esptool 探测（ESP32-S3 rev v0.2, 16 MB Quad Flash,
 *         8 MB Octal PSRAM, OV3660 PID=0x3660 @ 0x3c, GPIO3/GPIO14 电量检测）
 * 修改任何一项都要在注释里更新来源，不能只改数字。
 */

#pragma once

/* 屏幕 ST7789，SPI3，240x320 竖屏 IPS，RGB565。来源 B、C（226/203 sdkconfig） */
#define PODONE_LCD_WIDTH         240
#define PODONE_LCD_HEIGHT        320
#define PODONE_LCD_MOSI_GPIO     20   /* 注意：复用 ESP32-S3 USB D+，烧录/调试走 CH340 TTL 口 */
#define PODONE_LCD_CLK_GPIO      19   /* 注意：复用 ESP32-S3 USB D-，烧录/调试走 CH340 TTL 口 */
#define PODONE_LCD_DC_GPIO       47
#define PODONE_LCD_RST_GPIO      21
#define PODONE_LCD_CS_GPIO       45
#define PODONE_LCD_BL_GPIO       38   /* PWM 背光，高电平有效 */
#define PODONE_LCD_SPI_MODE      0
#define PODONE_LCD_INVERT_COLOR  true

/* 音频 I2S（Simplex 模式）：INMP441 录音 + MAX98357A 播放，无硬件回采参考。来源 B、C */
#define PODONE_AUDIO_IN_HZ       16000
#define PODONE_AUDIO_OUT_HZ      24000
#define PODONE_MIC_WS_GPIO       1
#define PODONE_MIC_SCK_GPIO      2
#define PODONE_MIC_DIN_GPIO      42
#define PODONE_SPK_DOUT_GPIO     39
#define PODONE_SPK_BCLK_GPIO     40
#define PODONE_SPK_LRCK_GPIO     41

/* 摄像头 DVP 8-bit 并行接口（板载 24-pin FPC，支持 OV3660 / OV2640 自动识别）。来源 A、C、D */
#define PODONE_CAM_D0_GPIO       11
#define PODONE_CAM_D1_GPIO       9
#define PODONE_CAM_D2_GPIO       8
#define PODONE_CAM_D3_GPIO       10
#define PODONE_CAM_D4_GPIO       12
#define PODONE_CAM_D5_GPIO       18
#define PODONE_CAM_D6_GPIO       17
#define PODONE_CAM_D7_GPIO       16
#define PODONE_CAM_XCLK_GPIO     15
#define PODONE_CAM_PCLK_GPIO     13
#define PODONE_CAM_VSYNC_GPIO    6
#define PODONE_CAM_HREF_GPIO     7
#define PODONE_CAM_SIOD_GPIO     4    /* SCCB SDA */
#define PODONE_CAM_SIOC_GPIO     5    /* SCCB SCL */
#define PODONE_CAM_PWDN_GPIO     -1   /* GPIO_NUM_NC */
#define PODONE_CAM_RESET_GPIO    -1   /* GPIO_NUM_NC */
#define PODONE_CAM_XCLK_HZ       20000000

/* 电源与电量检测（外接锂电池充放电电路）。来源 C（226 DL power_manager.h）、D */
#define PODONE_BAT_CHG_GPIO      3    /* 低电平表示充电中，开启内部上拉 */
#define PODONE_BAT_ADC_UNIT      ADC_UNIT_2
#define PODONE_BAT_ADC_CHANNEL   ADC_CHANNEL_3  /* GPIO14 */

/* 板载指示灯与按键。来源 A、C */
#define PODONE_LED_GPIO          48   /* 板载 WS2812B RGB LED */
#define PODONE_BOOT_GPIO         0
