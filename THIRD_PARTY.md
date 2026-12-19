# Third-party code

## hosyond-esp32-s3-3.5-touchscreen-starter (MIT)

- Source: https://github.com/AndyGJorgensen/hosyond-esp32-s3-3.5-touchscreen-starter
- License: MIT, Copyright (c) 2026 AndyGJorgensen. Full text in `src/board/LICENSE.starter-MIT`.
- Used: `src/board/{lcd_st77922,touch_st77922,lvgl_port,lvgl_mem_psram,backlight,rgb_led}.*`. Only include
  paths were adapted. The pin map and panel notes in `include/board_config.h` also come from it. The ST77922
  panel init table in `lcd_st77922.cpp` originates from the LCDwiki ES3C35P vendor example
  (`Example_01_Simple_test`).

## LVGL (MIT)

- https://github.com/lvgl/lvgl, pulled by PlatformIO (`lib_deps`).
