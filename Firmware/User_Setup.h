// Конфигурация для Raspberry Pi Pico 2 (RP2350) и дисплея ST7735S (128x160)
#define USER_SETUP_INFO "Pico2_ST7735_Setup"

// 1. Драйвер дисплея и тип матрицы
#define ST7735_DRIVER
#define ST7735_BLACKTAB     // Тип платы/смещения для вашего экрана

// 2. Разрешение экрана
#define TFT_WIDTH  128
#define TFT_HEIGHT 160

#define TFT_SPI_PORT 0

// 4. Конфигурация пинов для Raspberry Pi Pico 2 (SPI0)
#define TFT_MISO -1
#define TFT_MOSI 7
#define TFT_SCLK 6
#define TFT_CS   5
#define TFT_DC   8
#define TFT_RST  4
#define TFT_BL   9
#define TFT_BACKLIGHT_ON HIGH

// 5. Подключаемые шрифты
#define LOAD_GLCD   // Стандартный системный шрифт 8x8 (Font 1)
#define LOAD_FONT2  // Малый шрифт высотой 16 пикселей
// #define LOAD_FONT4  // Средний шрифт высотой 26 пикселей (раскомментируйте при необходимости)
// #define LOAD_GFXFF  // Поддержка шрифтов Adafruit_GFX

// 6. Частота шины SPI
#define SPI_FREQUENCY  27000000