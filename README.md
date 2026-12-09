# FolderLauncher

Лёгкий лаунчер приложений и папок для Windows: **Win32 + C++20**, без WPF и .NET.
Тёмная панель, сетка плиток с превью папок, поиск, закреплённые элементы,
горячая клавиша, трей и автозапуск.

> A lightweight native Windows launcher (Win32/C++20) with a dark glass UI,
> folder previews, search, pinned apps and global hotkey.

![FolderLauncher](docs/screenshot.png)

## Возможности

**Интерфейс**

- Тёмная панель со скруглениями, тенью и прозрачностью.
- Сетка плиток, превью папок 2×2, адаптивная компоновка, прокрутка колесом.
- Чёткий текст на DirectWrite, иконки в высоком качестве (WIC/GDI+).
- Док закреплённых элементов с названиями по наведению и перетаскиванием.

**Навигация и запуск**

- Папки и вложенные папки, поиск по всем элементам.
- Клавиатура: стрелки, `Enter`, `Esc`, `Backspace`.
- Запуск программ, команд с аргументами, URL, файлов и папок.
- Store/UWP-приложения по AUMID (Microsoft Teams, Instagram и т.п.).
- **Ctrl + клик** или **Ctrl + Enter** — запуск от имени администратора (UAC).

**Управление**

- Правый клик: запуск, администратор, переименовать, закрепить,
  переместить (иерархические подменю), выше/ниже, удалить.
- Кнопка **+**: файл, папка, приложение из Windows, новая папка.
- Импорт содержимого меню «Пуск»: папки, ярлыки и приложения Microsoft Store.
- Перетаскивание файлов из Проводника.
- Перетаскивание плиток со сдвигом, как на телефоне; бросок на иконку папки
  переносит элемент внутрь.
- Настройки: горячая клавиша, автозапуск, импорт из меню «Пуск», путь к конфигу.

## Горячие клавиши

| Действие | Клавиши |
|---|---|
| Показать / скрыть лаунчер | `Alt+Space` (настраивается) |
| Запустить выбранное | `Enter` |
| Запустить от администратора | `Ctrl+Enter`, `Ctrl+клик` |
| Навигация по плиткам | стрелки |
| Назад / закрыть | `Esc`, `Backspace` |

Если `Alt+Space` занята, приложение подберёт свободную комбинацию:
`Ctrl+Alt+Space`, `Ctrl+Shift+Space`, `Ctrl+Alt+L`.

## Установка

Готовый `FolderLauncher.exe` можно положить в любую папку и запустить — установка
не нужна. Автозапуск включается в настройках (шестерёнка в шапке или трей).

Или собрать из исходников:

```cmd
build.cmd
```

`build.cmd` использует MinGW-w64 из `C:\w64devkit` (путь можно поправить в файле).
Готовый exe: `build\FolderLauncher.exe`, рабочая копия копируется в
`dist\FolderLauncher.exe`.

Ручная сборка:

```cmd
set PATH=C:\w64devkit\bin;%PATH%
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_CXX_COMPILER=C:/w64devkit/bin/g++.exe ^
  -DCMAKE_MAKE_PROGRAM=C:/w64devkit/bin/mingw32-make.exe
cmake --build build --config Release -j 4
```

Требования: Windows 10/11 x64, CMake ≥ 3.20, MinGW-w64 (GCC 13+).

## Конфигурация

Файл: `%APPDATA%\FolderLauncher\config.json`. Создаётся при первом запуске.
Открыть можно из настроек.

```json
{
  "hotkey": "Alt+Space",
  "startWithWindows": true,
  "items": [
    {
      "type": "folder",
      "name": "Браузеры",
      "items": [
        { "type": "app", "name": "Chrome", "path": "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe" }
      ]
    },
    { "type": "aumid", "name": "Microsoft Teams", "aumid": "MSTeams_8wekyb3d8bbwe!MSTeams" },
    { "type": "url", "name": "GitHub", "target": "https://github.com/" },
    { "type": "command", "name": "PowerShell", "command": "powershell.exe", "args": "-NoLogo" }
  ]
}
```

Типы элементов: `app`, `folder`, `command`, `url`, `aumid`.
Закреплённые элементы помечаются `"pinned": true` и полем `"pinOrder"`.
Для `aumid` можно указать `"args"` — они передаются приложению при активации
(например, Windows Terminal с `"args": "cmd.exe"`).

## Импорт из меню «Пуск»

В настройках есть кнопка **«Импортировать из меню «Пуск»…»**. Она читает ярлыки
из `%APPDATA%\Microsoft\Windows\Start Menu\Programs` и
`%ProgramData%\Microsoft\Windows\Start Menu\Programs`, сохраняя структуру папок,
и добавляет приложения Microsoft Store. Скрытые ярлыки, деинсталляторы и
`Startup` пропускаются.

Перед импортом предлагается два режима:

- **Дополнить** — к текущему содержимому корня добавляется новое; элементы
  с такими же названиями не дублируются, папки с совпадающими названиями
  объединяются.
- **Заменить** — корень становится как меню «Пуск». Закреплённые элементы
  сохраняются: найденные в новом наборе остаются на своих местах, остальные
  добавляются в конец.

Перед импортом создаётся резервная копия конфига: `config.backup.json`.

## Память

- private commit: **~30 МБ** после запуска;
- private working set (колонка «Память» в диспетчере задач): обычно **20–40 МБ**;
- после прокрутки списка приложений рабочий набор сбрасывается при закрытии окна.

Иконки загружаются лениво и кэшируются; при активном просмотре множества папок
память немного растёт.

## Структура

```
src/main.cpp        весь лаунчер: UI, конфиг, иконки, хоткей, трей
app.rc, assets/     иконка приложения
CMakeLists.txt      сборка (MinGW-w64)
build.cmd, run.cmd  сборка и запуск
third_party/        nlohmann/json (MIT)
```

## Лицензия

MIT. См. [LICENSE](LICENSE). Сторонние библиотеки — [third_party/README.md](third_party/README.md).
