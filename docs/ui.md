# Интерфейс плагинов: `desktop.ui`

Модуль `desktop.ui` даёт плагину собственные окна и страницы, пункты меню и
доступ к интерфейсу Telegram. Базовые поверхности доступны с SDK 2. Для правил
штатных меню, информационных строк, кнопок панелей и контекста встраивания
укажи `__desktop_sdk__ = 6`.

Все функции можно вызывать из любого потока: из `on_plugin_load`, хука или
фоновой задачи. Вызов только ставит команду в очередь, клиент выполняет её в
главном потоке. Обработчики событий интерфейса всегда вызываются в главном
потоке; обработчик может быть coroutine-функцией, тогда он запускается как
управляемая задача плагина.

Всё, что плагин создал или изменил, принадлежит ему и снимается при
выгрузке: окна закрываются, правила и декорации удаляются, цвета и скрытые
элементы возвращаются.

## Элементы

Содержимое окна — дерево элементов.

| Элемент | Назначение |
| --- | --- |
| `Column(*children, gap=None, enabled=None)` | Элементы друг под другом с необязательным интервалом |
| `Card(*children, gap=None, background=None, padding=None, radius=None, bordered=False, enabled=None)` | Карточка с фоном и отступами в текущей теме клиента (`padding` 0..32, `radius` 0..24, `bordered=True` добавляет тонкую нейтральную рамку) |
| `Divider()` | Тонкий разделитель |
| `Dot(tone="positive", size=7, color=None)` | Круглый индикатор статуса (`size` 4..24; `tone`: `normal`, `muted`, `accent`, `positive`, `attention`, `warning`) |
| `Progress(value=0.0)` | Шкала со значением от 0 до 1 |
| `Row(*children, align="center", spacing=8, wrap=False, enabled=None)` | Элементы в строку; `align` — `top`, `center`, `bottom` |
| `Text(text, align="left", *, tone="normal", bold=False, size="body", mono=False, selectable=False, color=None)` | Текст; `align` — `left`, `center`, `right`; `size` — `caption`, `body`, `subtitle`, `title` |
| `Button(text, on_click=None, *, variant="primary", detail="", selected=False, colors=None, radius=None)` | Нативная кнопка без рамок, `on_click()` |
| `Input(text="", placeholder="", on_change=None, *, search=False)` | Поле ввода, `on_change(text)` |
| `Switch(text, value=False, on_toggle=None, *, style="checkbox")` | Чекбокс (`style="checkbox"`) или круглый нативный тумблер (`style="toggle"`), `on_toggle(value)` |
| `Toggle(text="", value=False, on_toggle=None)` | Нативный круглый переключатель Telegram (с текстом — строка настроек с тумблером справа; без текста — компактный тумблер) |
| `Slider(value=0, on_change=None, minimum=0, maximum=255, label="")` | Нативный ползунок, `on_change(value)` получает целое число |
| `Image(path, height=0)` | Картинка из файла |
| `Spacer(height)` | Отступ |
| `Canvas(height, commands=(), on_click=None)` | Собственная отрисовка, `on_click(x, y)` |
| `WebView(html="", height=320, on_message=None)` | Опциональный изолированный офлайн-HTML (только в `Section` и `Window`, до 2 МБ) |

`Row(..., wrap=True)` переносит элементы на следующую строку при нехватке
ширины. Это подходит для группы кнопок или меток.

### Текст и кнопки (SDK 5)

`Text` поддерживает `bold`, `mono` (моноширинный шрифт), `selectable`
(выделение и копирование мышью), `size` (`caption`, `body`, `subtitle`,
`title`) и `tone` (`normal`, `muted`, `accent`, `positive`, `attention`).

Все варианты `Button` оформлены в нативном стиле Telegram **без рамок** и
автоматически адаптируются к любой тёмной и светлой теме клиента:

| `variant` | Назначение и внешний вид |
| --- | --- |
| `"primary"` | Основное акцентное действие (сплошная акцентная заливка, белый текст) |
| `"tonal"` | Мягкая нейтральная кнопка (лёгкая тонированная заливка, обычный текст) |
| `"tonal_accent"` | Мягкая акцентная кнопка (полупрозрачная акцентная заливка и акцентный текст) |
| `"text"` | Прозрачная акцентная текстовая кнопка (подсветка при наведении) |
| `"text_muted"` | Прозрачная приглушённая текстовая кнопка для второстепенных действий |
| `"text_danger"` | Прозрачная красная текстовая кнопка для опасных действий |
| `"danger"` | Мягкая красная тонированная кнопка для удаления или сброса |
| `"action_row"` | Кликабельная строка на всю ширину: подпись слева, акцентное действие `detail="..."` справа |
| `"link"` | Кликабельная строка на всю ширину со стрелкой `›` справа |
| `"choice"` | Кнопка выбора / вкладка (`selected=True/False`, опциональный `detail="..."`) |
| `"chip"` | Компактная капсульная плашка-тег |
| `"code"` | Моноширинная кнопка для копирования команд, адресов и токенов |
| `"settings_row"` | Строка для встраивания напрямую в экран настроек Telegram |

При необходимости для отдельных элементов можно задать точечные HEX-цвета `#RRGGBB`:
`Button(..., colors={"text": "#86A7C5", "background": "#293C4A", "hover_text": ..., "hover_background": ..., "ripple": ...})`,
`Button(..., radius=8)` (целое `0..64` в логических пикселях, `0` — прямые углы),
`Text(..., color="#86A7C5")`, `Dot(..., color="#4DC76B")` и `Card(..., background="#1C2732")`.
Через `update(node, colors=None)` / `color=None` / `radius=None` возвращается базовый стиль темы.

У любого элемента внутри `Row` есть `width` (пиксели или `"fit"` — по
содержимому, включая вложенные `Row`, `Column`, `Card`, `Choice`, `Toggle` и `Dot`)
и `stretch` (доля свободного места, по умолчанию 1).

```python
ui.Row(
    ui.Spacer(0, stretch=1),
    ui.Text("По центру", width="fit"),
    ui.Spacer(0, stretch=1),
)
```

### Офлайн `WebView` (SDK 5)

`ui.WebView(html="", height=320, on_message=None)` предназначен для сложных
дашбордов, графиков или визуальных редакторов и разрешён **только внутри
`Section` и `Window`** (в `Dialog`, `ChatBar`, `Insert` и `Overlay` бросает
`ValueError`).

- Страница работает со строгим офлайн-CSP (`default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; img-src data:;`) — сетевые запросы и внешняя навигация заблокированы.
- В `:root` автоматически передаются и обновляются при смене темы CSS-переменные:
  `--tg-bg`, `--tg-surface`, `--tg-elevated`, `--tg-text`, `--tg-muted`,
  `--tg-accent`, `--tg-green`, `--tg-red`, `--tg-divider`.
- Обмен данными JS ↔ Python:
  - из JS в Python: `window.ovygram.postMessage(payload)` → `on_message(payload)`;
  - из Python в JS: `surface.post_message(webview, payload)` → `window.ovygram.onMessage(fn)`.
- Заменить HTML на лету можно через `surface.update(webview, html=...)`.

### Отрисовка

Команды для `Canvas`, декораций чатов и сообщений:

| Команда | Что рисует |
| --- | --- |
| `fill_rect(x, y, width, height, color, radius=0)` | Прямоугольник |
| `line(x1, y1, x2, y2, color, width=1)` | Линию |
| `ellipse(x, y, width, height, color)` | Эллипс |
| `text(x, y, value, color, size=13)` | Текст, `y` — базовая линия |

Цвет — `#rrggbb` или `#aarrggbb`. Отрицательные `x` и `y` отсчитываются от
правого и нижнего края: `fill_rect(-28, 8, 20, 20, ...)` — квадрат у правого
края. У холста до 2000 команд, у декорации до 64.

## Поверхности

| Класс | Где показывается |
| --- | --- |
| `Dialog(content, title="", width=0, footer_action=None)`, `show_dialog(...)` | Модальное окно внутри Telegram с прокручиваемым телом |
| `Window(content, title="", width=420, height=480, max_content_width=None)` | Отдельное окно с прокруткой и необязательным ограничением ширины содержимого |
| `Section(content, title="", max_content_width=None)` | Страница в основной колонке вместо чата с необязательным ограничением ширины |
| `ChatBar(chat, content)` | Полоса над сообщениями одного чата |
| `Overlay(widget, canvas)` | Холст поверх любого виджета Telegram |

Передай отдельную `Button` в `footer_action`, чтобы поставить её в нижний
ряд рядом с «Отмена». «Отмена» и крестик закрывают окно. Действие кнопки
вызывается её обработчиком.

У всех есть `on_close` и методы:

- `show()` — показать, возвращает саму поверхность;
- `update(node, **props)` — изменить `text` у `Text`, `Button`, `Input`, `Switch`/`Toggle`,
  `value` у `Switch`/`Toggle`, `Slider` и `Progress`, `tone`/`color` у `Text` и `Dot`,
  `detail`/`selected` у `Button`, `background`/`bordered` у `Card`, `enabled`/`visible`,
  `commands` у `Canvas`, `html` у `WebView`;
- `draw(canvas, commands)` — перерисовать холст;
- `post_message(webview, payload)` — отправить JSON-сообщение в `WebView`;
- `close()` — закрыть. После закрытия `update()` бросает `ObjectDestroyed`.

Изменения, сделанные через `update()`, не возвращаются в `on_change` и
`on_toggle`, поэтому обработчик может менять своё же поле без зацикливания.
У вложенных `Column`, `Card`, `Row` и `Button` параметр `visible` задаёт
начальную видимость, а `enabled` включает или отключает блок. Динамически
меняйте их через `update(node, visible=..., enabled=...)`. Скрытые элементы не
занимают место. Кнопка `Button(variant="choice")` представляет строку выбора
(`detail`, `selected=True`), а `Button(variant="action_row", detail="...")` —
строку действия. Поле `Input(search=True)` использует стиль поиска.

```python
class CounterPlugin(BasePlugin):
    def on_plugin_load(self):
        self.count = 0
        self.label = ui.Text("Нажатий: 0")
        self.window = ui.Window(ui.Column(
            self.label,
            ui.Button("Нажать", on_click=self.on_click),
        ), title="Счётчик").show()

    def on_click(self):
        self.count += 1
        self.window.update(self.label, text=f"Нажатий: {self.count}")
```

**Section** открывается в активном окне и участвует в истории переходов:
пользователь может открыть чат и вернуться кнопкой «Назад». Раздел
закрывается вызовом `close()`, при выгрузке плагина или когда история окна
его отбрасывает (например, при переходе к чату из списка); тогда вызывается
`on_close`.

**ChatBar** виден, пока этот чат открыт в окне, и остаётся до `close()`,
даже если пользователь уходит в другие чаты.

**Overlay** следует за размером виджета. Без `on_click` у холста клики
проходят сквозь него.

## Меню

```python
ui.add_menu_item("message", "Скопировать текст",
                 lambda menu: ui.set_clipboard(menu.message.text))
```

`add_menu_item(menu, text, callback, kinds=None)` добавляет пункт после
пунктов Telegram:

| `menu` | Меню |
| --- | --- |
| `"main"` | Сворачиваемая группа «Плагины» в боковом главном меню |
| `"chat"` | «⋮» в верхней панели чата и контекстное меню чата в списке |
| `"profile"` | Меню профиля пользователя, группы или канала |
| `"message"` | Контекстное меню сообщения |
| `"send"` | Правый клик по кнопке отправки |

Группа «Плагины» появляется при наличии зарегистрированных пунктов и при
открытии бокового меню свёрнута.

`callback(menu)` получает `MenuContext` с полями `account_id`, `chat`
(`Chat`) и `message` (`Message`); для главного меню `chat` и `message` —
`None`. `kinds` ограничивает пункты чатов и сообщений типами чатов: `user`,
`chat` (обычная группа), `channel` (каналы и супергруппы). Пункт появляется
при следующем открытии меню. Результат имеет `remove()`.

В меню сообщения `MenuContext` также содержит `menu="message"`, дескриптор
исходного `window` и `topic_id` (или `None`). При открытии меню над выделением
`selected_messages` содержит пары `MenuMessageRef(chat_id, message_id)` для
выделенных сообщений, а `selected_text` — выделенный фрагмент, если клиент
разрешает его копирование. Идентификаторы чатов у выбранных сообщений могут
отличаться от ID открытого чата, например после миграции группы.

`ui.add_menu_info(menu, text, on_open=callback)` добавляет информационную строку.
Без `on_open` она показывает постоянный текст. При наличии обработчика
`text` отображается сразу, а обычная или асинхронная функция получает
`MenuContext` и возвращает новую подпись. `None` сохраняет исходную подпись.
Ответ для закрытого меню отбрасывается. Стрелки пропускают информационную строку.

`ui.add_menu_submenu(menu, text, [(label, callback), ...])` добавляет подменю с
действиями. Действия получают контекст исходного меню. Поддерживаются
`message`, `chat`, `profile` и `send`.

В обеих реализациях истории штатные пункты меню сообщения имеют стабильные
ID из `ui.MESSAGE_MENU_ACTIONS`: `reply`, `copy_text`, `copy_link`, `forward`,
`edit`, `pin`. Последний относится к закреплению и откреплению. Telegram
решает, какие из этих действий доступны для конкретного сообщения.

```python
ui.modify_menu_item("message", "forward", hide=True)
ui.modify_menu_item("message", "copy_text", text="Скопировать в буфер", before="reply")
ui.add_menu_info("message", "Личная заметка · Есть", after="copy_text")
```

`ui.POPUP_MENU_ACTIONS` содержит ID остальных поддерживаемых штатных пунктов.
В меню отправки доступны `silent`, `schedule` и `when_online`. В меню чата
доступны `open_profile`, `pin` и `edit_contact`, в меню профиля — `edit_contact`.
Контекст содержит чат, окно и тему, если она есть. Правила профиля и чата
применяются в нативных всплывающих меню профиля, верхней панели и списка чатов.

`modify_menu_item()` также принимает `on_click` для замены обработчика и `kinds`
для фильтрации по типу чата. Переименование и перемещение сохраняют исходный
обработчик. `before` и `after` доступны также в `add_menu_item()` и
`add_menu_info()`. Если якоря нет, новый пункт добавляется в конец. При
перемещении штатного пункта отсутствующий якорь сохраняет его позицию.

Сначала применяются изменения штатных пунктов, затем добавляются строки
плагинов. Правила каждого этапа выполняются в порядке регистрации. После
`remove()` или выгрузки плагина его правила исчезают при следующем открытии меню.
`ui.open_settings(window=menu.window, field="mode")` открывает страницу
текущей установки плагина в исходном окне и переводит фокус к указанному полю,
если оно доступно. Если поле находится в подразделе, открывается подраздел.

## Свои кнопки в панелях Telegram

`add_panel_button(panel, text, callback, *, tooltip="", width=40, priority=0,
enabled=True, visible=True, chat=None, kinds=None)` создаёт нативную кнопку:

| `panel` | Место |
| --- | --- |
| `"chat.top_bar"` | Верхняя панель открытого чата, перед штатными кнопками справа |
| `"compose"` | Строка ввода, после кнопок вложения/отправителя и перед текстовым полем |

```python
self.panel_button = ui.add_panel_button(
    "chat.top_bar", "★", self.on_panel_click, tooltip="Действие плагина")

def on_panel_click(self, panel):
    self.log(f"Нажатие: аккаунт {panel.account_id}, чат {panel.chat.id}")
    self.panel_button.update(text="✓", tooltip="Выполнено")
```

Обработчик получает `PanelContext(account_id, chat, panel)` с настоящим
аккаунтом и чатом окна, в котором нажали кнопку. Поддерживается `async def`.
Без фильтров кнопка доступна во всех подходящих открытых чатах; `chat=Chat`
ограничивает её конкретным чатом и аккаунтом, `kinds=["user", "chat", "channel"]`
— типами чатов. Это те же типы, что у пунктов меню.

Возвращается `PanelButton`: `update(text=..., tooltip=..., width=...,
priority=..., enabled=..., visible=...)`, `show()`, `hide()`, `remove()`.
При выгрузке экземпляра его кнопки и обработчики удаляются; после удаления
`update()` вызывает `ObjectDestroyed`.

`width` — желаемая ширина 32–160 логических пикселей; круглая кнопка не бывает
уже своей высоты. Выше `priority` — раньше получает место; при равенстве
сохраняется порядок добавления. Допустимый приоритет: −10000…10000.
Подпись — до 32 единиц UTF-16, подсказка — до 256. Лимиты: 16 кнопок
на экземпляр и 64 во всём клиенте.

Кнопки участвуют в штатной раскладке. Они занимают не более трети ширины
панели и скрываются при нехватке места, сохраняя место штатным элементам.
Верхняя панель скрывает их при поиске, выделении сообщений и переходах;
строка ввода — при записи, скрытом поле и режимах без дополнительных кнопок.
Внешний вид и эти переходы нужно проверить в собранном клиенте по
[чек-листу](ui-checklist.md).

## Элементы Telegram

Встроенные кнопки с постоянными именами (`ui.ELEMENTS`):

| Имя | Элемент |
| --- | --- |
| `chat.top_bar.call`, `.search`, `.info`, `.menu` | Кнопки верхней панели чата |
| `compose.attach`, `compose.emoji`, `compose.send`, `compose.field` | Строка ввода |

```python
ui.element("chat.top_bar.call").hide()
ui.element("chat.top_bar.search").on_click(self.on_search, replace=True)
```

`hide()` / `show()` — скрытая кнопка не оставляет пустого места (кроме
`compose.attach`, под которую Telegram резервирует ширину).
`on_click(callback, replace=False)` — обработчик нажатия; с `replace=True`
Telegram нажатие не получает. `off_click()` снимает обработчик.

## Любой виджет через Qt

- `await widget_tree(depth=8, root=None)` — дерево виджетов активного окна:
  `handle`, `cls` (класс C++), `visible`, `geometry`, а также `name`,
  `accessible`, `element` и `children`, если есть. Пример
  `widget_inspector` показывает его по Ctrl+Shift+I.
- `await get_property(widget, name)`, `set_property(widget, name, value)` —
  свойства Qt. Telegram может перезаписать значение при следующей раскладке.
- `hide_widgets(**selector)` — скрывает подходящие виджеты сейчас и при
  каждом показе; родитель не перераскладывается.
- `on_widget_click(callback, replace=False, **selector)` — нажатия.
- `on_key(sequence, callback, replace=False, element=None)` — сочетание
  вроде `"Ctrl+Alt+K"`; с `replace=True` выигрывает у сочетаний Telegram, с
  `element` работает только при фокусе в этом элементе.

Селектор: `cls`, `ancestor` (класс любого родителя), `name` (objectName),
`accessible` (зависит от языка интерфейса), `element`, `index` (номер среди
подходящих соседей). Нужен хотя бы один из `cls`, `name`, `accessible`,
`element`. Правило действует и на виджеты, созданные позже.

### Сигналы и слоты: `desktop.native`

Для того, чего нет в `desktop.ui`, — низкоуровневый доступ к Qt-объектам:

- `native.on_window(callback)` — `callback(event)` при показе и скрытии
  окон, диалогов и всплывающих меню; `event` — словарь с `event`
  (`shown`/`hidden`), `handle`, `cls`, `kind` (`window`, `dialog`, `popup`,
  `other`) и `title`;
- `native.connect(widget, signal, callback)` — `callback(*args)` при каждом
  сигнале, например `"windowTitleChanged"`; соединение живёт до `remove()`,
  уничтожения виджета или выгрузки;
- `await native.methods(widget)` — сигналы, слоты и методы виджета;
- `await native.invoke(widget, name, *args)` — вызов слота или
  invokable-метода, возвращает результат.

Имена здесь — внутренние имена Telegram и Qt, они меняются между версиями.
Вызов произвольных методов может сломать клиент, как и любой код плагина.
Пример `native_events` пишет в журнал открытие окон и меню.

### Контекст встраивания

`ui.Placement(factory, name="profile.before_media", with_context=True)`
передаёт фабрике `PlacementContext` с `handle`, `name`, `window`,
`account_id`, `chat` и `topic_id`. В профиле `chat` относится к открытой
карточке. Стабильные точки `profile.actions`, `profile.before_media`
и `profile.content` расположены под шапкой профиля, перед общими медиа
и в конце содержимого соответственно. Существующая фабрика без
`with_context` продолжает получать строковый дескриптор.

## Строка ввода

| Функция | Что делает |
| --- | --- |
| `await compose_text()` | Текст поля или `None` |
| `await compose_state()` | `{text, cursor, selection_start, selection_end}` |
| `set_compose_text(text)` | Заменить текст |
| `insert_compose_text(text)` | Вставить у курсора |
| `replace_compose_text(start, end, text, select=False)` | Заменить диапазон, `select` выделяет вставку |
| `on_compose_change(callback)` | `callback(state)` при правке пользователем |

Позиции — индексы Python-строки `state["text"]`, эмодзи считается одним
символом. Правки, сделанные этими функциями, в `on_compose_change` не
приходят. Пример `math_autocomplete` подсказывает результат выражения.

Обработчик `on_compose_change` и контекст нативной кнопки `compose` могут
получить `snapshot` из исходного редактора и его `window`. Передавай снимок
в `set_draft` / `suggest_draft`, чтобы результат асинхронной работы применялся
к тому же полю и только пока черновик совпадает.

### Редактор и вложения в SDK 4

| Функция | Что делает |
| --- | --- |
| `await editor_snapshot(chat, kind="message")` | Снимок видимого редактора указанного чата или `None`. `kind="album"` выбирает открытое окно предпросмотра вложений |
| `await set_draft(snapshot, text, tags=())` | Заменить текст и его теги `{offset, length, id}` |
| `await suggest_draft(snapshot, text)` | Вставить подсказку в текущий курсор или выделение и выделить вставку. Поле должно быть в фокусе |
| `await editor_reply(snapshot, message_id=None)` | Ответить на загруженное сообщение текущего чата или снять ответ |
| `await editor_edit(snapshot, message_id)` | Открыть редактирование загруженного сообщения, которое разрешено редактировать |
| `await choose_attachments(snapshot)` | Открыть штатный выбор файлов |
| `await reorder_attachments(snapshot, order)` | Переставить все файлы открытого предпросмотра по индексам с нуля |
| `await set_attachment_caption(snapshot, index, caption)` | Задать подпись отдельного файла, если формат отправки поддерживает её |

Передавайте снимок целиком. Клиент проверяет аккаунт, чат, редактор, ревизию и
выделение перед изменением. Если пользователь продолжил ввод, сменил чат или
закрыл редактор, операция завершается ошибкой. Получите новый снимок перед
следующим изменением. Диапазоны тегов заданы в единицах UTF-16 текста, а
`selection` хранит позиции в документе Qt, где встроенный объект занимает
одну позицию. Предпросмотр возвращает список `files` с именами, размерами,
подписями и признаками спойлера. Подтверждение отправки остаётся в штатном окне.

## Список чатов и сообщения

- `decorate_chat(chat, commands=(), background=None, account=None, *, footer_height=0)` —
  рисование поверх строки чата; `chat="*"` с `account` — все чаты аккаунта.
- `hide_chats([chat, ...])` — скрыть чаты из списка и папок. Поиск их
  находит, закрепление сохраняется.
- `decorate_message(message, commands=(), background=None, *, footer_height=0)` — рисование
  поверх пузыря сообщения.

При `footer_height=0` фон рисуется поверх текста. Полупрозрачный цвет
(`#22ff9800`) сохраняет текст читаемым. Высота от 1 до 256 выделяет область
под конкретной строкой или сообщением и ограничивает рисование этой областью.
У декораций есть `update(commands, background)` и `remove()`. Выгрузка
плагина также убирает его декорации и освобождает занятое ими место.

## Прочее

- `set_colors({"windowBg": "#101820"})` / `reset_colors()` — цвета темы на
  лету; неизвестное имя отменяет весь вызов.
- `set_clipboard(text)` — буфер обмена.

## Примеры

| Пример | Что показывает |
| --- | --- |
| [`ui_widgets`](../tools/ovygram/examples/ui_widgets.ovyplugin) | Окно, холст, диалог |
| [`chat_bar`](../tools/ovygram/examples/chat_bar.ovyplugin) | Полоса в чате |
| [`section`](../tools/ovygram/examples/section.ovyplugin) | Страница плагина из главного меню |
| [`menus`](../tools/ovygram/examples/menus.ovyplugin) | Пункты в трёх меню |
| [`panel_buttons`](../tools/ovygram/examples/panel_buttons.ovyplugin) | Кнопки в верхней панели и строке ввода, контекст нажатия |
| [`top_bar`](../tools/ovygram/examples/top_bar.ovyplugin) | Скрытие и перехват кнопок, цвета |
| [`widget_inspector`](../tools/ovygram/examples/widget_inspector.ovyplugin) | Дерево виджетов, Ctrl+Shift+I |
| [`chat_style`](../tools/ovygram/examples/chat_style.ovyplugin) | Декорация чатов, Ctrl+Alt+U |
| [`highlight`](../tools/ovygram/examples/highlight.ovyplugin) | Декорация сообщений, скрытие чата, Ctrl+Alt+H |
| [`math_autocomplete`](../tools/ovygram/examples/math_autocomplete.ovyplugin) | Работа со строкой ввода |
| [`native_events`](../tools/ovygram/examples/native_events.ovyplugin) | События окон и сигналы Qt, Ctrl+Alt+N |

Все точки перехвата собраны в [справочнике](hooks.md). Проверка в клиенте —
по [чек-листу](ui-checklist.md).

Именованные действия позволяют вызывать один обработчик из кнопки, меню, трея, сочетания клавиш или локальной ссылки. [Именованные действия](plugin-actions.md)

## Встраивание элементов в SDK 4

Укажи `__desktop_sdk__ = 4`. Открой экран, наведи указатель на интересующую область
и нажми Ctrl+Shift+I с включённым примером `widget_inspector`. У каждого узла есть
`positions` со способами вставки. Для контейнеров `Ui::VerticalLayout` и
`QBoxLayout` доступно `inside`, для их непосредственных строк — `before` и
`after`. Элементы, которые Telegram рисует целиком вручную, могут иметь одно
общее представление в дереве.

`ui.Insert(target, content, position="inside").show()` размещает дерево элементов
у конкретного живого виджета. Методы `update` и `close` работают как у других
поверхностей. Для кнопок можно задать `enabled` и `tooltip`.
Для повторного встраивания при открытии экрана используй `Placement`.

```python
def on_plugin_load(self):
    self.placement = ui.Placement(
        lambda handle: ui.Button("Мои закладки", on_click=self.open_bookmarks),
        name="settings.main",
    )
```

Фабрика получает handle виджета и строит отдельное дерево для каждого окна.
`placement.remove()` снимает регистрацию и закрывает созданные строки.
Для однократной вставки можно взять узел из `widget_tree()`.
В инспекторе доступны имена `settings.main`, `search.field`, `search.calendar` и
`search.filters`. Последнее обозначает контейнер под выбором области поиска.
Для кнопки возле календаря используй `add_panel_button("search.actions", ...)`.
В панелях при нехватке места дополнительные действия доступны через кнопку «…»,
когда для неё хватает ширины. Порядок видимых кнопок определяется приоритетом.
Защищённые области приложения закрыты для встраивания.

[Пример кнопки в настройках](../tools/ovygram/examples/settings_button.ovyplugin) ·
[Пример поиска](../tools/ovygram/examples/search_links.ovyplugin)
