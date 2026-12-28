# Сборка и тесты M6

Запускайте команды из корня репозитория. Для первого знакомства достаточно Python 3.9+
и команды `python3 m6.py list`. Она показывает доступные тесты win98rw и ReactOS.
`python3 m6.py host` дополнительно требует GCC для хоста. Образы, QEMU и подмодули
для этих двух команд не нужны. [Список команд и карта исходников](../AGENTS.md).

## Windows

Подойдут 32-битный w64devkit (x86), Python 3 и Open Watcom 2. Если они уже в
`PATH` и задана переменная `WATCOM`, запустите команды ниже. Для установки в
нестандартные каталоги создайте рядом с `m6.ps1` файл `m6.local.json`.
Замените пути в примере своими. Каждое поле необязательно.

```json
{
  "python": "C:/Tools/Python/python.exe",
  "mingw": "C:/Tools/w64devkit",
  "watcom": "C:/Tools/watcom"
}
```

```powershell
git submodule update --init --recursive reference/vmdisp9x
.\m6.ps1 doctor
.\m6.ps1 host
.\m6.ps1 package
```

Параметр `mingw` указывает на каталог с подкаталогами `bin` и `include`. Обёртка
использует короткие имена путей Windows и восстанавливает переменные среды при выходе.
Если короткие имена отключены, разместите инструменты в путях без пробелов и кириллицы.
Держите компиляторы вне `driver/build`, чтобы их не затронул `make clean`.
При работе только с XP достаточно Python и w64devkit. Выполните `.\m6.ps1 xp`.

## Linux

Для Ubuntu с установленными Git, Python 3, GCC, GNU Make, sed, curl и xz
добавьте пакет `gcc-mingw-w64-i686`. Для одной XP можно сразу выполнить
`python3 m6.py xp`. Для обеих систем подготовьте подмодули и Open Watcom.

```sh
git submodule update --init --recursive reference/vmdisp9x
bash ci/watcom.sh watcom
export WATCOM="$PWD/watcom"
export PATH="$WATCOM/binl64:$PATH"
python3 m6.py doctor
python3 m6.py package -j 4
```

В CI используется та же команда `package`. Она собирает оба драйвера и тестовые
программы, проверяет файлы и создаёт `driver/build/atim6.zip` и `driver/build/atim6xp.zip`.
Для повседневной проверки без упаковки используйте `check`. Флаг `--rebuild` передаёт
`-B` в Make. Если редактировали только тесты, можно собрать конкретную программу
через `make -C bench D3DTEST.EXE`.

## Отдельные тесты в Linux

После `package` программы `RUNNER.EXE` и `XPRUN.EXE` находятся в `bench/`.
Подготовьте QEMU с моделью Radeon командой `bash tools/qemu/build.sh /tmp/m6-qemu`.
Зависимости, ссылки и проверка SHA-256 образов приведены в
[workflow](../.github/workflows/ci.yml) и [versions.env](../ci/versions.env).
Укажите путь к диску win98rw в `W98_IMAGE`, к распакованному LiveCD ReactOS в `ROS_ISO`.
Для win98rw нужны mtools, для ReactOS — 7z, genisoimage и hivexregedit.

```sh
python3 ci/emutest.py --qemu /tmp/m6-qemu/qemu-system-i386 --image "$W98_IMAGE" \
  --runner bench/RUNNER.EXE --driver driver/build --bench bench --out logs \
  --only gditest16,gditest32
python3 ci/xptest.py --qemu /tmp/m6-qemu/qemu-system-i386 --iso "$ROS_ISO" \
  --run bench/XPRUN.EXE --driver driver/build --bench bench --out logs-xp \
  --only xp_gdi16,xp_gdi32
```

Без `--only` запускается весь набор. Для списка имён у обоих скриптов есть `--list`.
Под `--out` выделите отдельный короткий путь для каждого прогона. Скрипты пересоздают
каталоги одноимённых тестов, а длина пути сокета QEMU ограничена.

При сбое откройте `logs/<тест>/e9.log` или `logs-xp/<тест>/serial.log`, затем
`qemu.out` и снимки `*.ppm`. В GitHub Actions ищите артефакты `logs`, `logs-xp`
и `atim6`. Охват тестов и ограничения эмуляции описаны в [CI.md](CI.md).
