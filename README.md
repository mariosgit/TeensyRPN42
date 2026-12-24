# What ???

Trying to compile Free42 on a Teensy4 / STM32F4xx.

It's a PlatformIO project, copied some code from free42 into lib and trying to compile it...

# Status

Running.

Works with double precision on a STM32F405 on the included PCB.

```
╒══════════════════════════════════════════════════════════════════════════════════════════════════════════════════╕
│                                                                                                                  │
│                                                                                                                  │
│             ▄▀▀▀▄       ▄▀▀▀▄ ▄▀▀▀▄ ▄▀▀▀▄ ▀▀▀▀█  ▄█   ▀▀▀▀█ ▄▀▀▀▄   ▄█  ▀▀▀▀█ ▄▀▀▀▄ ▄▀▀▀▄ ▄▄▄▄         ▄█        │
│ ▀▄ ▄▀ ▄       ▄▄▀       ▀▄▄▄█   ▄▄▀  ▄▄▄▀   ▄▀    █     ▄▀  █ ▄▀█ ▄▀ █    ▄▀    ▄▄▀  ▄▄▄▀ █▄▄   ▄▄▄▄    █        │
│   █   ▄     ▄▀     ▄▄      ▄▀ ▄▀    ▄   █  █      █    █    █▀  █ ▀▀▀█▀  █    ▄▀    ▄   █ █▄▄▄          █        │
│   ▀         ▀▀▀▀▀  ▀▀    ▀▀   ▀▀▀▀▀  ▀▀▀   ▀     ▀▀▀   ▀     ▀▀▀     ▀   ▀    ▀▀▀▀▀  ▀▀▀               ▀▀▀       │
│                    ▄█         ▀▀▀▀█ █▀▀▀▀  ▄▀▀  ▄▀▀▀▄ ▀▀▀▀█ ▄▀▀▀▄ █▀▀▀▀ █▀▀▀▀ ▄▀▀▀▄  ▄█   ▀▀▀▀█ ▄▄▄▄         ▄█  │
│ ▀▄ ▄▀ ▄     ▄▄▄▄    █           ▄▀  ▀▀▀▀▄ █▄▄▄   ▄▄▄▀   ▄▀   ▄▄▄▀ ▀▀▀▀▄ ▀▀▀▀▄ ▀▄▄▄▀   █     ▄▀  █▄▄   ▄▄▄▄    █  │
│  ▄▀▄  ▄             █    ▄▄    █    ▄   █ █   █ ▄   █  █    ▄   █ ▄   █ ▄   █ █   █   █    █    █▄▄▄          █  │
│ ▀   ▀              ▀▀▀   ▀▀    ▀     ▀▀▀   ▀▀▀   ▀▀▀   ▀     ▀▀▀   ▀▀▀   ▀▀▀   ▀▀▀   ▀▀▀   ▀                 ▀▀▀ │
╘══════════════════════════════════════════════════════════════════════════════════════════════════════════════════╛
```

# Software

* replaced scanf %e %g with own parser.
  * Todo: PIO_FRAMEWORK_ARDUINO_NANOLIB_FLOAT_SCANF ([from platformio stm32 page](https://docs.platformio.org/en/latest/platforms/ststm32.html))

* quad precission ?
  * checking free42(swissmicro build process..)
    * gcc111libbid-arm64.a - lib src is packaged with it. And available on github
    * there is scanf stuff in ```common/core_phloat.cc``` only when not ARM build ?
    * cmd line:
    ```
    arm-none-eabi-g++ -Os -DDM42_OLDHW -I../common -DRELEASE -MMD -Wall -Wno-misleading-indentation -Wno-parentheses -Wno-write-strings -Wno-maybe-uninitialized -Wno-unknown-pragmas -Wno-class-memaccess -Wno-sign-compare -fno-exceptions -fno-rtti -DVERSION="\"3.3.8\"" -DDECIMAL_CALL_BY_REFERENCE=1 -DDECIMAL_GLOBAL_ROUNDING=1 -DDECIMAL_GLOBAL_ROUNDING_ACCESS_FUNCTIONS=1 -DDECIMAL_GLOBAL_EXCEPTION_FLAGS=1 -DDECIMAL_GLOBAL_EXCEPTION_FLAGS_ACCESS_FUNCTIONS=1 -D_WCHAR_T_DEFINED  -fdata-sections -ffunction-sections -Wl,--gc-sections -ggdb -mthumb -march=armv7e-m -mfloat-abi=hard -mfpu=fpv4-sp-d16 -DARM -DBCD_MATH -c -o core_phloat.o ../common/core_phloat.cc
    ```

  * It builds with the intel lib but it's a bit (way too) large
    ```
    ld: region `RAM' overflowed by 798408 bytes
    ld: region `FLASH' overflowed by 2006716 bytes
    ```
* OnTop...
  * 38 color LEDs as key bg light (optional)
  * LED FX test page - hold shift+exit
  * Clock'n stuff - hold shift+up (no buzzer)
  * Gimmiks - hold shift+down

* Saves state to flash
  * Can load programs with tools/rpn42_prog.py

* Serial console (USB + J4 at 115200), `?` for help
  * `import`: paste a program listing, ends at `END` (Ctrl-D imports, Ctrl-C cancels); `list` prints programs as text
  * `keys`: terminal as keypad, `time`, `status`, `menu`, `clock`, `cpu`, `save`, `dfu`; ESC turns the event log off / on

# Hardware

Ideas...

* STM32 ? Nucleo-F411RE - is dev board 
  ```
  RAM:   [=         ]   9.7% (used 12704 bytes from 131072 bytes)
  Flash: [======    ]  62.7% (used 328636 bytes from 524288 bytes)
  ```
  Connect other board to Nucleo STLink programmer part:
  * Remove SB13/SB14 for TX/RX connection to Nucleo MCU
  * Connect SWD (SWO not needed) (Open Jumpers to Nucleo MCU)
  * Connect TX->RX Rx->TX

* Display ???
  * OLED ? 256x64
* Keys 
  * K.Choc low profile mechaniks
* Power ?
  * Single Lipo ? Cheap Charger...

Improve it ?

* Buzzer for the Alarm Clock ?
* Serial Flash or EEProm for states ?

## PCB Ordered 

commit: 9db91b7e23bbdf1880c24b6f514a0bee10d9d54c

## Costa ?

| What | Where | $$$ |
|---|---|---:|
| PCB | JLC 5x | 27/5 = 5.4 |
| OLED "OLED Display 2.8" 256*64" | AliEx | 22 |
| Keith Choc V1 | AliEx | ~30 |
| LEDs "WS2812 2020" 500x | AliEx | 22/13 = 1.7 |
| BOM all | Reichelt | 20 |
| 3D Print | ?? | ?? |
| | | |
| **Sum** | | ~100 |

# Refs

thomasokken's ingenious https://thomasokken.com/free42 

https://github.com/aswild/free42

And code on github: https://github.com/swissmicros/free42

OpenRPNCalc ? on github, uses CubeIDE 🤯 and own code..
