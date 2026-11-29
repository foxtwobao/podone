#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

// 小智上游代码用的宏名。数值全部取自上一级的 config.h（每项注明了来源），这里只改名，不写新数字。

#include <driver/gpio.h>

#include "../config.h"

#define AUDIO_INPUT_SAMPLE_RATE  PODONE_AUDIO_IN_HZ
#define AUDIO_OUTPUT_SAMPLE_RATE PODONE_AUDIO_OUT_HZ

#define AUDIO_I2S_METHOD_SIMPLEX
#define AUDIO_I2S_MIC_GPIO_WS   static_cast<gpio_num_t>(PODONE_MIC_WS_GPIO)
#define AUDIO_I2S_MIC_GPIO_SCK  static_cast<gpio_num_t>(PODONE_MIC_SCK_GPIO)
#define AUDIO_I2S_MIC_GPIO_DIN  static_cast<gpio_num_t>(PODONE_MIC_DIN_GPIO)
#define AUDIO_I2S_SPK_GPIO_DOUT static_cast<gpio_num_t>(PODONE_SPK_DOUT_GPIO)
#define AUDIO_I2S_SPK_GPIO_BCLK static_cast<gpio_num_t>(PODONE_SPK_BCLK_GPIO)
#define AUDIO_I2S_SPK_GPIO_LRCK static_cast<gpio_num_t>(PODONE_SPK_LRCK_GPIO)

#define BUILTIN_LED_GPIO        static_cast<gpio_num_t>(PODONE_LED_GPIO)
#define BOOT_BUTTON_GPIO        static_cast<gpio_num_t>(PODONE_BOOT_GPIO)
#define TOUCH_BUTTON_GPIO       GPIO_NUM_NC
#define VOLUME_UP_BUTTON_GPIO   GPIO_NUM_NC
#define VOLUME_DOWN_BUTTON_GPIO GPIO_NUM_NC

#define CAMERA_PIN_D0    static_cast<gpio_num_t>(PODONE_CAM_D0_GPIO)
#define CAMERA_PIN_D1    static_cast<gpio_num_t>(PODONE_CAM_D1_GPIO)
#define CAMERA_PIN_D2    static_cast<gpio_num_t>(PODONE_CAM_D2_GPIO)
#define CAMERA_PIN_D3    static_cast<gpio_num_t>(PODONE_CAM_D3_GPIO)
#define CAMERA_PIN_D4    static_cast<gpio_num_t>(PODONE_CAM_D4_GPIO)
#define CAMERA_PIN_D5    static_cast<gpio_num_t>(PODONE_CAM_D5_GPIO)
#define CAMERA_PIN_D6    static_cast<gpio_num_t>(PODONE_CAM_D6_GPIO)
#define CAMERA_PIN_D7    static_cast<gpio_num_t>(PODONE_CAM_D7_GPIO)
#define CAMERA_PIN_XCLK  static_cast<gpio_num_t>(PODONE_CAM_XCLK_GPIO)
#define CAMERA_PIN_PCLK  static_cast<gpio_num_t>(PODONE_CAM_PCLK_GPIO)
#define CAMERA_PIN_VSYNC static_cast<gpio_num_t>(PODONE_CAM_VSYNC_GPIO)
#define CAMERA_PIN_HREF  static_cast<gpio_num_t>(PODONE_CAM_HREF_GPIO)
#define CAMERA_PIN_SIOD  static_cast<gpio_num_t>(PODONE_CAM_SIOD_GPIO)
#define CAMERA_PIN_SIOC  static_cast<gpio_num_t>(PODONE_CAM_SIOC_GPIO)
#define CAMERA_PIN_PWDN  static_cast<gpio_num_t>(PODONE_CAM_PWDN_GPIO)
#define CAMERA_PIN_RESET static_cast<gpio_num_t>(PODONE_CAM_RESET_GPIO)
#define XCLK_FREQ_HZ     PODONE_CAM_XCLK_HZ

#define DISPLAY_BACKLIGHT_PIN           static_cast<gpio_num_t>(PODONE_LCD_BL_GPIO)
#define DISPLAY_MOSI_PIN                static_cast<gpio_num_t>(PODONE_LCD_MOSI_GPIO)
#define DISPLAY_CLK_PIN                 static_cast<gpio_num_t>(PODONE_LCD_CLK_GPIO)
#define DISPLAY_DC_PIN                  static_cast<gpio_num_t>(PODONE_LCD_DC_GPIO)
#define DISPLAY_RST_PIN                 static_cast<gpio_num_t>(PODONE_LCD_RST_GPIO)
#define DISPLAY_CS_PIN                  static_cast<gpio_num_t>(PODONE_LCD_CS_GPIO)

#define DISPLAY_WIDTH                   PODONE_LCD_WIDTH
#define DISPLAY_HEIGHT                  PODONE_LCD_HEIGHT
#define DISPLAY_MIRROR_X                false
#define DISPLAY_MIRROR_Y                false
#define DISPLAY_SWAP_XY                 false
#define DISPLAY_INVERT_COLOR            PODONE_LCD_INVERT_COLOR
#define DISPLAY_RGB_ORDER               LCD_RGB_ELEMENT_ORDER_RGB
#define DISPLAY_OFFSET_X                0
#define DISPLAY_OFFSET_Y                0
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false
#define DISPLAY_SPI_MODE                PODONE_LCD_SPI_MODE

#define BATTERY_CHARGING_PIN static_cast<gpio_num_t>(PODONE_BAT_CHG_GPIO)

#endif  // _BOARD_CONFIG_H_
