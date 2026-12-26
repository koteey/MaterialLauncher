# MaterialLauncher v2

Проект основан на [Launcher 3.1.0](https://github.com/bmorcelli/Launcher/releases/tag/3.1.0), коммит 20f41f0d315fefc6903cc4016ef72d571f5f475b. Рабочий профиль для E32R28T с резистивным экраном ILI9341 и контроллером XPT2046 — CYD-2432S028, ESP32 с 4 МБ флеш-памяти.

## Возможности

- Русский интерфейс, кириллический шрифт и переключаемая экранная клавиатура
- Установка приложений с SD и обновление существующего раздела при совпадении имени
- Передача файлов по USB через Material SD с подтверждением прошивки на экране
- Избранное, просмотр изображений, часы, калькулятор и веб-панель

## Обновление E32R28T от 26.12.2026

Добавлены процент заряда и предупреждение о разрядке, постраничное избранное, категории и SVG-иконки. [Скачать обновление и прочитать инструкцию](UPDATE-E32R28T.md). Для сохранения установленных приложений используйте только app-only BIN в проверенном разделе test, не полный образ по адресу 0x0.

## Установка

Полный образ MateralLauncherDev-v2.bin записывается с адреса `0x0`. Сохрани копию флеш-памяти до записи. Образ заменяет таблицу разделов, настройки и калибровку. При первом запуске коснись углов экрана по подсказкам.

## Сборка из PowerShell

Скачай исходники через `git clone --recurse-submodules https://github.com/koteey/MaterialLauncher.git` и перейди в папку MaterialLauncher.


В готовой копии проекта уже есть локальная среда. В чистой копии создай её командами `python -m venv .pio/cli` и `.pio/cli/Scripts/python.exe -m pip install platformio==6.2.0`.

```powershell
.pio/cli/Scripts/pio.exe run -e CYD-2432S028
```

Полный файл MateralLauncherDev-v2.bin появляется в корне проекта. Объединение выполняет support_files/merge.py. Для вывода кириллицы используется патч support_files/material-display.patch к закреплённой версии DisplayDrivers. При сборке из Git его проверяет support_files/check_submodules.py. Страницы WebUI упаковываются локально.

## Material SD

Утилита запускается командой `python tools/material_sd.py` с установленным pyserial. Для сборки EXE из Python 3.12 с PyInstaller и pyserial выполни `python -m PyInstaller --onefile --windowed --name MaterialSD tools/material_sd.py`. Файл появится в dist.

Протокол обмена M1 использует USB–UART, 115200 бод и блоки по 1024 байта. Передача проверяется по CRC32. Запись файла на SD идёт во временный файл, который переименовывается после проверки. Установка требует подтверждения на экране платы.

## Благодарности

Проект основан на [bmorcelli/Launcher](https://github.com/bmorcelli/Launcher). Сохранены [оригинальная документация](README.upstream.md) и [лицензия MIT](LICENSE).
