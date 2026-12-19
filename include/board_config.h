#pragma once
// Board pin map and hardware settings for the Elecrow DLE06235B / LCDwiki ES3C35P.
// Pin map and panel notes derived from AndyGJorgensen/hosyond-esp32-s3-3.5-touchscreen-starter
// (MIT, see THIRD_PARTY.md), which took them from the vendor schematic.

// ---- Display: Sitronix ST77922 (display + touch in one chip), 4-line QSPI ----
#define LCD_NATIVE_W    320       // native portrait width
#define LCD_NATIVE_H    480       // native portrait height
// 0 = portrait 320x480 (this app), 1 = landscape upside down, 2 = portrait upside down, 3 = landscape.
// The ST77922 has no axis-swap bit, so anything but 0 is rotated in software.
#define LCD_ROTATION    0
#define LCD_MADCTL      0x00      // 0x40 mirrors X, 0x80 mirrors Y, 0x08 swaps red/blue
#define LCD_SPI_HZ      80000000  // QSPI clock (vendor value); drop to 40000000 if the image is corrupted
#define LCD_CHUNK_BYTES 32768     // max bytes per QSPI transaction (internal DMA bounce buffer)

#define LCD_PIN_CS   10
#define LCD_PIN_SCK  12
#define LCD_PIN_D0   11
#define LCD_PIN_D1   13
#define LCD_PIN_D2   14
#define LCD_PIN_D3   9
#define LCD_PIN_TE   42
// LCD reset is tied to the chip reset (CHIP_PU): a USB/software reset does NOT re-init the panel.
// Press the RESET button to test a true cold init.

#define LCD_PIN_BL            41  // backlight, active HIGH, PWM-dimmable
#define BACKLIGHT_DEFAULT_PCT 100
#define BACKLIGHT_PWM_CHANNEL 7
#define BACKLIGHT_PWM_FREQ    5000

// ---- Shared I2C bus: ST77922 touch (0x55) + ES8311 audio codec (0x18) + header P4 ----
#define I2C_PIN_SDA     38
#define I2C_PIN_SCL     39
#define I2C_BUS_HZ      400000
#define TOUCH_I2C_ADDR  0x55
#define TP_PIN_INT      47
#define TP_PIN_RST      48
#define TOUCH_MIRROR_X  0
#define TOUCH_MIRROR_Y  0

// ---- microSD: 4-bit SDMMC, 10K pull-ups, no card-detect pin ----
#define SD_MOUNT_POINT "/sdcard"
#define SD_FREQ_KHZ    20000      // 20 MHz default speed; 40000 for high speed once proven
#define SD_MAX_FILES   8
#define SD_RETRY_MS    5000
#define SD_PIN_CLK     5
#define SD_PIN_CMD     4
#define SD_PIN_D0      6
#define SD_PIN_D1      7
#define SD_PIN_D2      2
#define SD_PIN_D3      3

// ---- Battery: 1-cell LiPo through a 100K/100K divider; TP4054 charger, no status pins ----
#define BAT_ADC_PIN      8
#define BAT_ADC_RATIO    2.0f
#define BAT_CAL_OFFSET_V 0.02f

// ---- RGB LED (WS2812B) ----
#define RGB_LED_PIN    40
#define RGB_LED_LEVEL  40   // per-channel brightness, 0-255

// ---- Buttons and headers ----
#define BOOT_BTN_PIN   0    // active LOW
#define UART0_TX_PIN   43   // header P2: later used for UART recovery of receivers (v2)
#define UART0_RX_PIN   44
#define EXT_IO45_PIN   45   // header P3 (strapping pin)
#define EXT_IO46_PIN   46   // header P3 (strapping pin)

// ---- Audio (not used in M0) ----
#define AUDIO_EN_PIN    1   // SC8002B amp enable, active LOW
#define ES8311_I2C_ADDR 0x18

// Reserved: GPIO19/20 native USB, GPIO26-32 flash, GPIO33-37 octal PSRAM
