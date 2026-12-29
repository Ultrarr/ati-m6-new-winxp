# Драйвер ATI Mobility Radeon (M6)

Новый драйвер для Windows 98 и, пока без Direct3D и OpenGL, для Windows XP.
В эмуляторе для Windows 98 работают рабочий стол, DirectDraw, Direct3D и OpenGL, в
том числе на настоящей Windows 98 SE. Для Windows XP рабочий стол, DirectDraw и видео проверены на ReactOS,
**на настоящей Windows XP он ещё не запускался, на ноутбуках не запускались оба.**

[Как работает драйвер M6](docs/ARCHITECTURE.md) — от прокрутки окна до показа кадра игры, со схемами и ссылками на исходники.

## Быстрый старт

Рабочая ветка проекта — `main`. После клонирования проверьте текущую ветку.
В PowerShell начните с `.\m6.ps1 doctor`, в Linux — с `python3 m6.py doctor`.
Подкоманда `host` запускает быстрые проверки, `package` собирает оба ZIP.

- [Настройка и запуск отдельных тестов](docs/DEVELOPMENT.md)
- [Памятка для агентов](AGENTS.md)
- [Проверки в CI и журналы](docs/CI.md)
- [docs/DRIVER.md](docs/DRIVER.md): части драйвера, сборка, что проверено
- [docs/WINXP.md](docs/WINXP.md): драйвер для Windows XP
- [docs/CHIP.md](docs/CHIP.md): что умеет чип в DirectX 8.1 и OpenGL, штатный драйвер и наш
- [docs/APPROX.md](docs/APPROX.md): чем приближённо заменить то, чего чип не умеет
- [docs/LAPTOP.md](docs/LAPTOP.md): что можно проверить только на ноутбуке

Драйвер для M1 (Rage Mobility) — в `ati-m1-new-win98`; этот сделан по его
образцу.
