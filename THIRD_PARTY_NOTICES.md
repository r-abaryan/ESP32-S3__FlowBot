# Work of others that FlowBot uses

FlowBot is made by FlowSynt and free to use under the MIT licence (`LICENSE`).
It stands on the work below, which belongs to its authors and keeps its own
licence. The bundle that CI builds carries their licence texts in `licenses/`.

## In the firmware

| What | By | Licence |
|---|---|---|
| [ESP-IDF](https://github.com/espressif/esp-idf) 5.3.2, with FreeRTOS, lwIP, Mbed TLS, wpa_supplicant and others | Espressif Systems, and the authors that its [list of copyrights](https://github.com/espressif/esp-idf/blob/v5.3.2/docs/en/COPYRIGHT.rst) names | Apache 2.0; the parts have their own |
| [esp_websocket_client](https://components.espressif.com/components/espressif/esp_websocket_client) 1.9.0 | Espressif Systems | Apache 2.0 |
| [LVGL](https://github.com/lvgl/lvgl) 8.3.11, which draws on the screen | LVGL Kft | MIT |
| The screen's two gamma tables in `firmware/main/board_drivers.c`, from [Adafruit_ILI9341](https://github.com/adafruit/Adafruit_ILI9341) | Limor "ladyada" Fried for Adafruit Industries | BSD, see below |
| The settings that start the microphone's chip in `firmware/main/board_drivers.c`, changed from [es8311](https://github.com/espressif/esp-bsp/tree/master/components/es8311) 1.0.0 | Espressif Systems | Apache 2.0 |

## Only for building and testing on a computer

| What | By | Licence |
|---|---|---|
| [SDL 2](https://www.libsdl.org), the simulator's window | Sam Lantinga and contributors | zlib |
| [OpenSSL](https://www.openssl.org), encryption in `flowbot_device` | The OpenSSL Project Authors | Apache 2.0 |

## Ideas and facts, not code

- The board's pins and parts come from [LCDWIKI's page and schematic](https://www.lcdwiki.com/2.8inch_ESP32-S3_Display) of the ES3C28P.
- How the screen and the touch chip behave on real boards comes from the [Tessera project](https://github.com/MaxGramser/homeassistant_espscreen/pull/485) and [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32/pull/2179).
- Pairing with a short code follows [RFC 8628](https://www.rfc-editor.org/rfc/rfc8628), whose letters the codes use. The connection is a WebSocket, [RFC 6455](https://www.rfc-editor.org/rfc/rfc6455).
- The random numbers for blinking use George Marsaglia's [xorshift](https://www.jstatsoft.org/article/view/v008i14).

## Notice from Adafruit_ILI9341

> This is the documentation for Adafruit's ILI9341 driver for the Arduino platform.
>
> This library works with the Adafruit 2.8" Touch Shield V2 (SPI)
> http://www.adafruit.com/products/1651
>
> Adafruit 2.4" TFT LCD with Touchscreen Breakout w/MicroSD Socket - ILI9341
> https://www.adafruit.com/product/2478
>
> 2.8" TFT LCD with Touchscreen Breakout Board w/MicroSD Socket - ILI9341
> https://www.adafruit.com/product/1770
>
> 2.2" 18-bit color TFT LCD display with microSD card breakout - ILI9340
> https://www.adafruit.com/product/1770
>
> TFT FeatherWing - 2.4" 320x240 Touchscreen For All Feathers
> https://www.adafruit.com/product/3315
>
> These displays use SPI to communicate, 4 or 5 pins are required to interface (RST is optional).
>
> Adafruit invests time and resources providing this open source code, please support Adafruit and open-source hardware by purchasing products from Adafruit!
>
> This library depends on Adafruit_GFX (https://github.com/adafruit/Adafruit_GFX) being present on your system. Please make sure you have installed the latest version before using this library.
>
> Written by Limor "ladyada" Fried for Adafruit Industries.
>
> BSD license, all text here must be included in any redistribution.
