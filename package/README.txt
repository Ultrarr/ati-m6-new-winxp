Драйвер ATI Mobility Radeon (M6) для Windows 98 (atim6)

ЭТО ПРОБНАЯ ВЕРСИЯ. Она проверена в эмуляторе QEMU, в том числе на настоящей
Windows 98 SE. На настоящем ноутбуке её ещё никто не запускал. Возможно, что
Windows с ней не загрузится. Как вернуться назад, написано ниже: прочтите до
установки.

Для каких карт: 1002:4C59 и 1002:4C5A (Mobility Radeon M6), настольные
Radeon 7000 1002:5159 и 1002:515A. Половину чипа в эмуляторе мы написали сами,
по открытым драйверам, поэтому ошибки на настоящем чипе здесь вероятнее, чем у
драйвера для M1.

ПЕРЕД УСТАНОВКОЙ

1. Сохраните важные файлы с ноутбука.
2. В режиме MS-DOS сделайте копию реестра и настроек:
     md C:\COPY
     attrib -r -h -s C:\WINDOWS\SYSTEM.DAT
     attrib -r -h -s C:\WINDOWS\USER.DAT
     copy C:\WINDOWS\SYSTEM.DAT C:\COPY
     copy C:\WINDOWS\USER.DAT C:\COPY
     copy C:\WINDOWS\SYSTEM.INI C:\COPY
     copy C:\WINDOWS\WIN.INI C:\COPY
3. На старом драйвере запустите TESTS\D3BENCH.EXE и TESTS\GDITEST.EXE и
   сохраните журналы C:\D3BENCH.LOG и C:\GDITEST.LOG: с ними будем сравнивать.

УСТАНОВКА

1. Скопируйте папку DRIVER на жёсткий диск, например в C:\ATIM6.
2. Экран -> Свойства -> Настройка -> Дополнительно -> Адаптер -> Изменить.
3. Выберите показ списка всех драйверов, затем "Установить с диска" и папку
   C:\ATIM6.
4. Выберите "ATI Mobility Radeon M6 (atim6)". Windows может предупредить, что нынешний
   драйвер подходит лучше, и предложить кнопку "Нет" (No). Нажмите "Да" (Yes),
   иначе новый драйвер не встанет.
5. Перезагрузите ноутбук.

ЕСЛИ ЧТО-ТО ПОШЛО НЕ ТАК

Экран портится, но Windows работает: верните прежний драйвер тем же путём.

Windows не загружается: включите ноутбук, держите F8 (или Ctrl) и выберите
"Safe mode" (защита от сбоев). Там верните прежний драйвер.

Не помогло: в том же меню выберите "Command prompt only" и верните копии:
     attrib -r -h -s C:\WINDOWS\SYSTEM.DAT
     attrib -r -h -s C:\WINDOWS\USER.DAT
     copy C:\COPY\SYSTEM.DAT C:\WINDOWS
     copy C:\COPY\USER.DAT C:\WINDOWS
     copy C:\COPY\SYSTEM.INI C:\WINDOWS
     copy C:\COPY\WIN.INI C:\WINDOWS

Пропал или портится указатель мыши: в C:\WINDOWS\SYSTEM.INI в раздел
[display] добавьте строку HwCursor=0 и перезагрузите ноутбук.

ПРОВЕРКА

Программы из папки TESTS пишут журналы в корень C:\. Полный список того, что
проверить, в файле docs/LAPTOP.md в репозитории. Для начала:
     GDITEST.EXE             окна: верно ли рисует и как быстро
     GDITEST.EXE /M          картинки в видеопамяти
     GDITEST.EXE /D          окна и DirectDraw вперемешку
     DDTEST.EXE /B 16        DirectDraw
     DOSVGA.COM              запустить из окна DOS: не портит ли BIOS карты рабочий
                             стол; затем DOSVGA.COM /F, полный экран
     D3DTEST.EXE             Direct3D, 92 сцены
     GLTEST.EXE              OpenGL: верны ли картинки
     GLBENCH.EXE             скорость OpenGL
     D3DOLD.EXE              Direct3D для игр времён DirectX 3 и 5
     OVTEST.EXE              видео поверх экрана: 10 картинок из красной, зелёной,
                             синей и белой четвертей, смотреть глазами
     CUBETEST.EXE            Direct3D, кубические и проецируемые текстуры, только на
                             настоящей Windows 98
     D3BENCH.EXE             скорость Direct3D

На Windows 98 SE D3DTEST пишет FAIL во многих сценах, даже когда чип рисует верно:
сравнение идёт с программным рисованием Microsoft, оно в них другое.

ЛИЦЕНЗИЯ

Драйвер основан на vmdisp9x, лицензия MIT: файл LICENSE.TXT.
