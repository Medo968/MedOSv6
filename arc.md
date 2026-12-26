MedOS_v4/
├── CMakeLists.txt
├── partitions.csv
├── sdkconfig.defaults
├── main/
│   ├── CMakeLists.txt
│   └── main.c
└── components/
    ├── ring0_kernel/
    │   ├── CMakeLists.txt
    │   ├── kernel.h
    │   ├── kernel.c
    │   ├── wifi_sta_ap.c
    │   ├── wifi_sta_ap.h
    │   ├── terminal.c
    │   └── terminal.h
    ├── ring1_builtins/
    │   ├── CMakeLists.txt
    │   ├── builtins.h
    │   ├── builtins.c
    │   ├── ring1_loader.c
    │   └── drivers/
    │       ├── esp32.medo
    │       ├── arduino_nano.medo
    │       ├── l298n.medo
    │       ├── ultrasonic.medo
    │       ├── rgb_led.medo
    │       ├── i2c_lcd.medo
    │       └── servo.medo
    ├── ring2_medo/
    │   ├── CMakeLists.txt
    │   ├── medo_interpreter.h
    │   ├── medo_interpreter.c
    │   ├── medo_lexer.c
    │   ├── medo_parser.c
    │   ├── medo_eval.c
    │   └── medo_types.c
    ├── ring2_medomax/
    │   ├── CMakeLists.txt
    │   ├── medomax_interpreter.h
    │   ├── medomax_interpreter.c
    │   ├── medomax_lexer.c
    │   ├── medomax_parser.c
    │   ├── medomax_eval.c
    │   └── medomax_types.c
    └── web_ide/
        ├── CMakeLists.txt
        ├── web_ide.h
        ├── web_ide.c
        └── web_ide_html.h