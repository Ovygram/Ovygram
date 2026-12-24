# Предпросмотр интерфейса Ovygram без аккаунта

Отдельная сборка Linux открывает нативные Qt-виджеты Telegram, те же карточки
и диалоги установки, которые использует Ovygram. Профили и данные придуманы
для проверки. Скриншот можно получить в облаке без входа в Telegram и без
подключения к личному компьютеру.

## Первый запуск в Codex Cloud

Выполните команды в корне репозитория на Debian 13 x86-64 с компилятором C++20,
CPython 3.13, `uv`, `pkg-config` и `bubblewrap`.

```sh
tools/ovygram/ui-preview --setup
tools/ovygram/ui-preview --build-only
```

Подготовка скачивает инструменты и Qt 6.11 в `out/ui-preview-tools` от имени
текущего пользователя. Сборка кэшируется в `out/ui-preview`. Оба пути можно
переопределить через `OVYGRAM_UI_PREVIEW_DEPS` и
`OVYGRAM_UI_PREVIEW_BUILD_DIR`. Число рабочих процессов задаёт
`OVYGRAM_UI_PREVIEW_JOBS`. Для другой Linux-среды установите CMake 3.25–3.31,
Ninja, Qt 6.11 с заголовками CorePrivate и GuiPrivate и модулем Qt Image Formats, Boost, GLib,
GObject Introspection, Pango, KCoreAddons, OpenSSL и заголовки JPEG, LZ4,
xxHash, Vulkan, OpenGL и zlib. Qt можно указать через `CMAKE_PREFIX_PATH`.
Используются закреплённые подмодули репозитория.

## Проверка окон клиента

```sh
tools/ovygram/ui-preview --scenario list-before --height 1000 --screenshot /tmp/plugin-list-before.png
tools/ovygram/ui-preview --scenario list-after --height 1000 --screenshot /tmp/plugin-list-after.png
tools/ovygram/ui-preview --scenario list-after --check
tools/ovygram/ui-preview --scenario list-recovery --lang ru --height 1000 --screenshot /tmp/plugin-list-recovery.png
tools/ovygram/ui-preview --scenario list-recovery --check
tools/ovygram/ui-preview --scenario safe-mode-startup --lang ru --screenshot /tmp/safe-mode-startup.png
tools/ovygram/ui-preview --scenario safe-mode-startup --check
tools/ovygram/ui-preview --scenario details --check --screenshot /tmp/plugin-details.png
tools/ovygram/ui-preview --scenario install-new --check --screenshot /tmp/install-new.png
tools/ovygram/ui-preview --scenario install-update --check --screenshot /tmp/install-update.png
tools/ovygram/ui-preview --scenario install-multiple --check
tools/ovygram/ui-preview --scenario install-long --check
tools/ovygram/ui-preview --scenario long --check
tools/ovygram/ui-preview --scenario proxies --check
tools/ovygram/ui-preview --scenario plugin-main-menu --lang ru --click 'Плагины' \
  --screenshot /tmp/plugin-main-menu.png
tools/ovygram/ui-preview --scenario plugin-main-menu-long --height 360 --check
tools/ovygram/ui-preview --scenario plugin-message-menu --lang ru --screenshot /tmp/plugin-message-menu.png
tools/ovygram/ui-preview --scenario plugin-message-menu --lang en --check
tools/ovygram/ui-preview --scenario profile-info-user --lang ru --check --screenshot /tmp/profile-info.png
tools/ovygram/ui-preview --scenario profile-info-group --lang en --check
tools/ovygram/ui-preview --scenario profile-info-channel --lang en --check
tools/ovygram/ui-preview --scenario message-info --lang ru --click 'Информация' \
  --check --screenshot /tmp/message-info.png
tools/ovygram/ui-preview --scenario message-info-protected --lang en --click 'Information' --check
tools/ovygram/ui-preview --scenario hidden-messages --lang ru --check
tools/ovygram/ui-preview --scenario hidden-messages-menu --lang ru --screenshot /tmp/hidden-messages-menu.png
tools/ovygram/ui-preview --scenario settings-autosave --check
tools/ovygram/ui-preview --scenario settings-reset --check
tools/ovygram/ui-preview --scenario keyword-rules --lang ru --check
tools/ovygram/ui-preview --scenario keywords --lang en --check
tools/ovygram/ui-preview --scenario extra-features --lang ru --check
tools/ovygram/ui-preview --scenario extra-features-linux --lang en --check
tools/ovygram/ui-preview --scenario extra-features-warning --lang ru --check
tools/ovygram/ui-preview --scenario install-update --theme light --scale 125 \
  --width 1000 --height 760 --click 'Подробности файла' --screenshot /tmp/file-details.png
```

`list-before` показывает прежние карточки. `list-after` открывает компактный
список на тех же тестовых данных через общие с клиентом виджеты.

С `DISPLAY` или `WAYLAND_DISPLAY` команда без `--check`, `--click` и
`--screenshot` оставляет окно открытым. В headless-среде
`--screenshot` сохраняет PNG с того же Qt-рендера. По умолчанию применяется
тема Telegram Night, для светлой темы используйте `--theme light`.
Язык интерфейса задаётся через `--lang` (например, `--lang en` или `--lang ru`;
неподдерживаемые коды вроде `--lang de` автоматически откатываются на английский
для системных окон и передаются плагинам).
`--width` и `--height` задают доступную область окна.

При каждой правке окна запускайте нужный сценарий для тем и размеров,
которых касается изменение. Проверьте связанные действия, раскройте
сворачиваемые строки, проверьте перенос и прокрутку на длинном тексте.
Приложите скриншоты в итоговом сообщении. Для нового окна добавьте сценарий
в `tools/ovygram/ui_preview/main.cpp` и вызывайте тот же построитель виджетов
из клиента и предпросмотра.

## Проверка интерфейса плагина

```sh
tools/ovygram/ui-preview --plugin tools/ovygram/examples/section.ovyplugin \
  --menu 'Раздел плагина' --click 'Нажать' --screenshot /tmp/plugin-section.png
tools/ovygram/ui-preview --plugin tools/ovygram/examples/note_draft.ovyplugin \
  --setting open_draft --click 'Сохранить' --screenshot /tmp/note-saved.png
tools/ovygram/ui-preview --plugin /abs/path/plugin.ovyplugin --screenshot /tmp/plugin-settings.png
tools/ovygram/ui-preview --plugin /abs/path/plugin.ovyzip --setting open_settings \
  --screenshot /tmp/plugin-window.png
tools/ovygram/ui-preview --scenario plugin-message-menu --plugin /abs/path/plugin.ovyplugin \
  --lang ru --screenshot /tmp/plugin-message-menu.png
tools/ovygram/ui-preview --scenario plugin-message-menu \
  --plugin tools/ovygram/examples/native_settings.ovyplugin --lang ru \
  --click 'Настройки чтения' --click 'Режим чтения' --click 'Компактный' \
  --screenshot /tmp/plugin-reading-mode.png
tools/ovygram/ui-preview --scenario plugin-message-menu \
  --plugin tools/ovygram/examples/native_settings.ovyplugin --lang en \
  --click 'Reading preferences' --click 'Advanced' --click 'Show message details' \
  --screenshot /tmp/plugin-reading-details.png
tools/ovygram/ui-preview --scenario settings-reset \
  --plugin tools/ovygram/examples/lifecycle.ovyplugin --lang ru \
  --click 'Сбросить настройки' --screenshot /tmp/plugin-settings-reset.png
```

Для условий меню выделения используйте `selection_menu.ovyplugin`. Текст,
несколько сообщений и запрет копирования задаются сценариями `plugin-selection-text`,
`plugin-selection-messages` и `plugin-selection-protected`.

```sh
tools/ovygram/ui-preview --scenario plugin-selection-text --lang ru \
  --plugin tools/ovygram/examples/selection_menu.ovyplugin \
  --click 'Показать выделенный текст' --screenshot /tmp/plugin-selection-text.png
tools/ovygram/ui-preview --scenario plugin-selection-protected --lang en \
  --plugin tools/ovygram/examples/selection_menu.ovyplugin \
  --screenshot /tmp/plugin-selection-protected.png
```

Без `--menu` и `--setting` открывается поверхность, которую плагин показывает
при запуске, или карточка с его декларативными настройками. `--menu` вызывает
пункт главного меню по подписи, а `--setting` — действие `Button` или `Link`
по ключу. Можно открыть `Section`, `Dialog` и `Window` и проверить их
локальные обработчики. `Section` в предпросмотре показан в отдельной панели.
`--scenario plugin-message-menu` с `--plugin` применяет правила плагина к
меню вымышленного сообщения в личном чате. `--click` вызывает действие по
подписи с этим сообщением в `MenuContext`. Повторяйте `--click` для перехода
через несколько окон и выбора значения. Для динамических строк и списков
проверьте появление результата, закрытие и повторное открытие окна.
Для способов открытия, связанных с реальным чатом, добавьте вызов того же
построителя из тестового пункта главного меню.

Плагин выполняется в обычном изолированном хосте без сети, с временным
профилем и вымышленным аккаунтом. Для плагина с зависимостями передайте
`--dependencies /abs/path/site-packages` с заранее подготовленными
совместимыми колёсами (например, каталогом от `pip install --target`).
Элементы, которые требуют живой переписки, серверных запросов или
настоящих системных окон Windows, проверяются отдельным сценарием клиента.
