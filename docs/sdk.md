# SDK аккаунтов, сообщений и хуков

SDK 6 входит в Ovygram 0.1.2 на базе Telegram Desktop 7.5.0.

## SDK 6

Укажи `__desktop_sdk__ = 6`, если плагин использует [поля настроек](#нативные-поля-настроек),
[правила меню и информационные строки](ui.md#меню), [кнопки панелей](ui.md#свои-кнопки-в-панелях-telegram)
или [контекст встраивания](ui.md#контекст-встраивания). Клиент принимает пакеты SDK 1–6.

## SDK 5

В метаданных плагина с возможностями SDK 5 укажи `__desktop_sdk__ = 5`.
Выпуск SDK 5 обновляет
`desktop.ui` под чистый нативный стиль Telegram без рамок:

- 13 чистых вариантов `Button` (`primary`, `tonal`, `tonal_accent`, `text`,
  `text_muted`, `text_danger`, `danger`, `action_row`, `link`, `choice`,
  `chip`, `code`, `settings_row`), удалены `palette="ovygram"`,
  `ui.get_style_palette()` и устаревшие/внутренние варианты (`secondary`,
  `subtle`, `proxy_selector` и т.д.);
- нативные элементы `ui.Toggle` / `ui.Switch(..., style="toggle")`, `ui.Dot`,
  типографика `ui.Text(size=..., mono=..., selectable=...)`, настройки
  `ui.Card(padding=..., radius=..., bordered=..., enabled=...)`, `enabled` на
  `Column`/`Row` и корректный `width="fit"` для вложенных контейнеров;
- опциональный изолированный офлайн `ui.WebView` для `Section` и `Window` с
  CSP без сети, CSS-переменными текущей темы Telegram и мостом `post_message`.

Подробнее см. [Интерфейс плагинов (`desktop.ui`)](ui.md).

## SDK 4

В метаданных плагина с функциями SDK 4 укажи `__desktop_sdk__ = 4`.
В Python можно проверить наличие операции, например `desktop.supports("ui.Toggle")`
или `desktop.supports("media.pick_file")`. Этот запрос проверяет установленный API.
Доступность функции операционной системы и наличие открытого окна проверяются при вызове.

`await client.navigate(chat, destination, item_id=0, window=None)` открывает
экран в окне аккаунта, которому принадлежит `chat`. Можно передать узел или
handle из дерева виджетов, чтобы выбрать конкретное окно. Доступны `chat`,
`profile`, `stories` и `back`. Для `message`, `topic`, `story` и `media`
нужен `item_id`. Для открытия фото или документа сообщение должно быть загружено.
При закрытии выбранного окна запрос возвращает ошибку.

[Встраивание интерфейса](ui.md) · [События и уведомления](hooks.md) ·
[Медиа и файлы](sdk-media.md) · [Действия](plugin-actions.md) ·
[Маршруты прокси](plugins.md#маршруты-прокси-в-sdk-4)

## Первый асинхронный запрос

```python
from base_plugin import BasePlugin
from desktop import client, tl

class ExamplePlugin(BasePlugin):
    def on_plugin_load(self):
        self.run_async(self.show_accounts())

    async def show_accounts(self):
        for account in await client.accounts():
            state = await client.rpc(account, tl.updates.getState())
            self.log(f"Аккаунт {account.id}, pts={state.pts}")
```

Добавь обязательные метаданные из [примера аккаунтов](../tools/ovygram/examples/account_events.ovyplugin).
Для описанного здесь базового API укажи `__desktop_sdk__ = 2`. Плагины SDK 1 продолжают
поддерживаться. Ранее выпущенный клиент с SDK 1 отклонит импорт SDK 2.
Плагин после импорта включается вручную. Вызовы идут через существующие сессии
клиента. У каждого запроса явно указан аккаунт, у `Chat`, `Message`, `User`,
`Attachment`, `Event` и `Progress` есть `account_id`.

`Account.id` — строковое значение `Main::Session::uniqueId()`. `Chat.id` использует
представление `PeerId` этого клиента. Получай его из событий и `get_chat`, сохраняя
сопровождающий ID аккаунта. Для самостоятельно созданных TL-запросов используются
обычные поля TL-схемы, включая `InputPeer` и `access_hash`.

## Доступные операции

| Python-метод | Результат и поведение |
| --- | --- |
| `await client.accounts()` | Список `Account` открытых сессий |
| `await client.current_chat(account)` | `Chat` последнего активного окна этого аккаунта или `None` |
| `await client.get_chat(account, chat_id)` | Снимок загруженного чата с `input_peer` |
| `await client.get_user(account, user_id)` | Снимок загруженного пользователя |
| `await client.get_loaded_message(chat, message_id)` | Снимок загруженного сообщения или `None` |
| `await client.get_message(chat, message_id)` | Загрузка сообщения из Telegram |
| `await client.history(chat, limit=50, offset_id=0)` | Страница истории, до 100 сообщений |
| `await client.send_message(chat, text, reply_to=None, silent=False, no_webpage=False)` | Отправка текста, результат TL `Updates` |
| `await client.edit_message(chat, message_id, text)` | Изменение текста |
| `await client.delete_messages(chat, ids, revoke=True)` | Удаление сообщений |
| `await client.forward_messages(source, target, ids, silent=False)` | Пересылка между чатами одного аккаунта |
| `await client.rpc(account, request, dc_id=0, timeout=60)` | Типизированный TL-ответ или `RpcError` |

`get_chat` и `get_user` читают загруженные данные. Для разрешения новых
пользователей и чатов можно вызвать соответствующий TL-метод, например
`contacts.resolveUsername`. Поля TL-ответа доступны как атрибуты Python-объекта.
`History` и `get_message` обрабатывают возвращённые сообщения в модели клиента.

`client_utils` экспортирует те же функции и операции с файлами. Ошибка RPC
содержит `code`, `name`, `description`. Выход из аккаунта завершает ожидающие
запросы ошибкой `ACCOUNT_CLOSED`. Переключение окна не меняет аккаунт запроса.

## TL-типы

`desktop.tl` содержит 2678 конструкторов и методов из закреплённой `api.tl`.
Файл `__init__.pyi` предоставляет объявления для редактора. Поля передаются
именованными аргументами. Флаги вычисляются из необязательных полей.

```python
request = tl.messages.getHistory(
    peer=chat.input_peer,
    offset_id=0,
    offset_date=0,
    add_offset=0,
    limit=25,
    max_id=0,
    min_id=0,
    hash=0,
)
response = await client.rpc(chat.account_id, request)
```

Необязательное поле пропускается при `None`. Поле вида `flags.N?true`
включается значением `True`. Группа полей с одним битом должна задаваться
целиком. Python-ключевые слова и поле `self` получают суффикс `_`, например
`from_` и `self_`. `Bool` представлен `bool`, TL-байты представлены `bytes`.

`tl.encode` и `tl.decode` проверяют типы, длину, вложенность и остаток пакета.
Генератор `tools/ovygram/generate_tl.py` воспроизводит каталог и `.pyi`
по исходной схеме. Тест сравнивает каталог с закреплённой схемой.

## События

```python
def on_plugin_load(self):
    self.subscribe("new_message", self.new_message)

async def new_message(self, event):
    message = event.message
    self.log(f"Аккаунт {event.account_id}, сообщение {message.id}")
```

| Событие | Поля `Event` |
| --- | --- |
| `new_message` | `account_id`, `message`, `chat_id` |
| `edited_message` | `account_id`, `message`, `chat_id` |
| `deleted_message` | `account_id`, `message_ids`, для канала `chat_id` |
| `account_changed` | `account_id` активированного аккаунта |
| `accounts_changed` | `account_id` сессии, затронутой изменением списка |
| `chat_changed` | `account_id`, `chat` или `None` при закрытии чата |

Для удаления обычных сообщений Telegram передаёт ID без чата, поэтому
`chat_id` такого события равен `None`. Повтор одинакового обновления
отфильтровывается в пределах последних 2048 обновлений. Для новых сообщений
дополнительно запоминаются последние 2048 сочетаний аккаунта, чата и ID.
Догрузка новых сообщений через `getDifference` и `getChannelDifference`
доставляет те же события. Синхронный обработчик
вызывается на главном потоке. `async def` запускается в управляемом цикле.

## Хуки

```python
from hook_utils import MODIFY, HookResult

def on_plugin_load(self):
    self.add_hook("before_send", self.change_text,
                  request="messages.sendMessage", priority=10)

def change_text(self, message):
    message.text = message.text.upper()
    return HookResult(MODIFY, message)
```

| Точка | Аргумент | Действия |
| --- | --- | --- |
| `before_send` | `OutgoingMessage(account_id, request)` | Изменение текста, подписи, `InputMedia` и параметров либо отмена |
| `before_rpc` | `RpcContext(account_id, request_id, request)` | Изменение полей запроса либо отмена |
| `after_rpc` | `RpcResponse(account_id, request_id, response, error, request)` | Изменение TL-байтов ответа или описания ошибки, отмена обработки |
| `before_updates` | `UpdateContext(account_id, updates)` | Изменение пакета `Updates` или пропуск его обработки |

`OutgoingMessage.text` доступен для одиночного текста и подписи. При его
изменении прежние `entities` очищаются. Для альбома изменяй `request.multi_media`.
Состав `random_id` альбома сохраняется. Получатель и `random_id` отправки,
ID запроса и аккаунт сохраняются при изменении хуками. Для отправки в другой
чат вызывай отдельную операцию SDK с нужным `Chat`.

`before_send` применяется перед передачей прикладного RPC в транспорт.
Для отправки файла его предварительная загрузка может завершиться раньше
этого хука. Изменённый текст синхронизируется с локальным исходящим сообщением.

Для `after_rpc` `response` — TL-байты, `error` — словарь `code`, `name`,
`description`. Установлено ровно одно из этих полей. Восстанавливая ошибку,
поставь `error=None` и задай корректный ответ для типа исходного запроса.
Временные ошибки (`FLOOD_WAIT_*`, код 500 и выше), которые клиент повторяет
сам, в хук не попадают: он видит окончательный результат. Ошибка, которую
задал хук, получает код 400, если указан код вне 0–499, чтобы клиент не
повторял запрос.

Сообщения и ответы декодируются только для хуков, которые их обрабатывают:
хук с `request="messages.getHistory"` не замедляет остальные запросы. Хук без
фильтра видит все запросы, но байты ответа декодирует сам, через
`tl.decode`, если они ему нужны.

`HookResult()` и `None` означают `DEFAULT`. `MODIFY` применяет переданное
значение после проверки. `MODIFY_FINAL` завершает текущую цепочку после
применения. `CANCEL` прерывает операцию с объяснением из `reason`.
Обработчики выполняются по убыванию приоритета, затем по ID плагина.
При равном ID сохраняется порядок регистрации.

Каждому обработчику передаётся отдельная копия. Изменения без `MODIFY`
отбрасываются. Исключение или некорректный результат в `before_send` и
`before_rpc` прерывает отправку с уведомлением. В `after_rpc` и
`before_updates` ошибка хука показывается уведомлением, а клиент получает
исходный ответ или пакет обновлений: сломанный хук не ломает Telegram.
Пропустить пакет или превратить ответ в ошибку можно только явно, через
`CANCEL`. Хуки синхронные и выполняются на главном потоке.
Ожидаемые запросы следует создавать через `run_async`; связанная цепочка
передаёт список вызывавших её плагинов и пропускает их собственные хуки.

Пропуск входящего `Updates` сохраняет прежнее состояние последовательности
клиента. Следующие обновления могут потребовать догрузки различий Telegram.
`before_updates` перехватывает пакеты типа `Updates`; ответы догрузки
`updates.Difference` и `updates.ChannelDifference` доступны через `after_rpc`.
Протокольные сообщения и транспортные повторы обходят прикладной RPC-хук.

Возвращаемый `Registration` имеет `cancel()`. Отключение плагина удаляет все
его подписки и хуки, отменяет управляемые задачи и ожидающие операции SDK.

## Фоновые задачи и интерфейс

`self.run_async(coroutine)` и `desktop_utils.create_task` возвращают управляемый
`concurrent.futures.Future`. Его `cancel()` запрашивает отмену. Цикл `asyncio`
работает в отдельном потоке. `desktop_utils.run_in_background` выполняет
блокирующую функцию в пуле, `set_timer` создаёт одноразовый или повторный таймер.
Пока окно установки или выбора файла приостанавливает доступ к интерфейсу,
повторный таймер пропускает заблокированные срабатывания, а одноразовый
повторяет попытку до выполнения или отмены.

```python
from desktop_utils import run_on_ui

async def background(self):
    rows = await client.accounts()
    await run_on_ui(lambda: self.set_setting("account_count", len(rows)))
```

`run_on_ui` принимает синхронную функцию и сохраняет её Python-результат.
Запись настроек выполняется на главном потоке. `get_account_setting` и
`set_account_setting` хранят значения раздельно по аккаунтам и сохраняют их
при обновлении и откате плагина. `file_utils.get_plugin_data_dir(account_id)`
возвращает отдельный каталог данных аккаунта. Настройки и каталоги данных
принадлежат экземпляру плагина (`installation_id`): два установленных
экземпляра с одним `__id__` их не делят.

Для кода внутри одного процесса отмена является кооперативной. Плагин с
бесконечным циклом или зависшей нативной библиотекой может потребовать перезапуска.

## Команды с подсказками

Плагин объявляет команды для поля ввода сообщения. Когда пользователь набирает
`/`, Ovygram показывает над полем список команд плагинов, сужает его по мере
набора, дописывает имя и аргументы по **Tab** и серым текстом показывает
продолжение или следующие аргументы. **Enter** выполняет команду, её текст в
чат не отправляется.

```python
from desktop import commands

class WeatherPlugin(BasePlugin):
    def on_plugin_load(self):
        commands.add("погода", self.weather, description="Погода в городе", args=[
            commands.Arg("город", suggest=self.cities),
            commands.Arg("дни", type=int, default=1, choices=[1, 3, 7]),
        ], aliases=["weather"], kinds=["user", "chat"])

    async def cities(self, prefix, context):
        return [(city, country) for city, country in await find_cities(prefix)]

    async def weather(self, context, city, days):
        await context.reply(f"Погода в {city} на {days} дн.: …")
```

- `Arg(name, type=str, choices=None, default=REQUIRED, rest=False, suggest=None,
  description="")`. Тип — `str`, `int`, `float` или `bool`. Аргумент с `default`
  можно не указывать; обязательные аргументы идут первыми. `rest=True` у
  последнего строкового аргумента забирает остаток строки вместе с пробелами.
  Значение с пробелами в остальных аргументах пишется в двойных кавычках.
- `suggest(prefix, context)` возвращает варианты для аргумента: строки или пары
  `(значение, пояснение)`, не больше 50. Функция может быть обычной или
  `async`; ответ ждут 2 секунды, устаревший ответ отбрасывается. `context` —
  `SuggestContext` с `account_id`, `chat_id`, `kind` и уже набранными
  аргументами `args`.
- Обработчик получает `CommandContext` (`account_id`, `chat`, `reply(text)`,
  `insert(text)`) и значения аргументов по порядку, уже приведённые к типу.
  Он вызывается на главном потоке; `async`-обработчик запускается как
  управляемая задача плагина.
- Ошибка в аргументе показывается над полем до отправки. Если команда не
  прошла проверку или обработчик завершился ошибкой, текст остаётся в поле и в
  чат не уходит.
- `kinds` ограничивает команду типами чатов `"user"`, `"chat"`, `"channel"`.
- Имя, которое объявили два плагина, пишется с ID плагина: `/плагин:команда`.
- `//текст` и незнакомые команды, например команды ботов, отправляются как
  обычное сообщение. **Esc** закрывает список, после этого Enter отправляет
  текст как есть.
- Команда снимается через `remove()` и при выгрузке плагина.

Разбор текста, список и проверку аргументов делает клиент, а не плагин: плагин
получает только запрос вариантов и вызов обработчика. Список команд Telegram
для ботов в том же чате рисуется отдельно и может перекрываться с этим списком.

## Файлы

`desktop.media.send_file` загружает файл частями и отправляет его как документ.
Поддержаны подпись, тихая отправка, `InputFile` и `InputFileBig`.
`download_file` скачивает `Attachment` во временный файл и публикует результат
после проверки размера. Ошибка или отмена оставляет прежний файл назначения.
Ссылку вложения с истёкшим `file_reference` функция обновляет через сообщение.

Обе функции принимают `progress`, получающий `Progress` с ID аккаунта,
переданными байтами и общим размером. Возвращаемая coroutine отменяется
обычными средствами `asyncio`. Пример загружает файл по команде в Избранном
и скачивает вложение с подписью `/plugin-download` в каталог данных плагина.

## Примеры и проверка

- [Обработка текста и отмена](../tools/ovygram/examples/text_hooks.ovyplugin).
- [Перехват запроса истории и ответа](../tools/ovygram/examples/rpc_hooks.ovyplugin).
- [Аккаунты и события](../tools/ovygram/examples/account_events.ovyplugin).
- [Файлы и прогресс в Избранном](../tools/ovygram/examples/media_transfer.ovyplugin).

После будущей сборки проверяются несколько аккаунтов, фоновый аккаунт при
переключении окна, выход во время запроса, отмена передачи, сбой сети,
редактирование и удаление сообщений, конфликты хуков и повторное включение.
Эти проверки готового клиента дополняют локальные тесты Python и проверку исходников.

### Кнопки, ссылки и подразделы настроек

`create_settings()` поддерживает `Header(text)`, `Button(key, text, on_click)`
и `Link(key, text, on_click, description="")` из `ui.settings`, помимо `Switch`,
`Input` и `Selector`. Кнопки и ссылки вызывают обработчик текущего экземпляра
плагина. Обработчик вызывается без аргументов и может быть `async def`.

`Link` отображается как строка перехода со стрелкой и необязательной серой
подсказкой. В обработчике можно открыть `desktop.ui.Section` или
`desktop.ui.Dialog` тем же методом, который используется в боковом меню.

```python
from ui.settings import Header, Button, Input, Link

def create_settings(self):
    return [
        Header("Подключение"),
        Input("address", "Адрес", ""),
        Button("test", "Проверить подключение", self.test_connection),
        Link("subscriptions", "Открыть подписки", self.open_subscriptions,
             description="Также доступно из бокового меню"),
    ]
```

`Switch` сохраняется при переключении, а `Selector` — при выборе пункта.
`Input` сохраняет изменённый текст по Enter или при потере фокуса. При
`Input(..., save_on="button")` рядом с полем появляется кнопка «Сохранить».

Укажи `default` у каждого поля, чтобы задать его стандартное значение.
Пункт «Управление плагином → Сбросить настройки» после подтверждения
восстанавливает эти значения во всех полях текущей установки, включая
подразделы. Данные плагина, хранящиеся вне объявленных полей, и настройки
отдельных аккаунтов сохраняются.

Для клика по `Button` и `Link` используется идентификатор
действия текущего экземпляра. Старое действие после выключения, обновления
или выгрузки плагина не выполняется.

В `desktop.ui.add_menu_item` также поддерживается `menu="profile"` — меню
профиля пользователя, группы или канала. Обработчик получает аккаунт и
объект профиля в `MenuContext.chat`; `MenuContext.message` отсутствует.
Пункты `profile` и `chat` регистрируются раздельно.

Фотографии, голосовые сообщения, видеокружки, альбомы, выбор локального файла, очередь загрузок и команды плеера описаны в [справочнике медиа](sdk-media.md).

### Нативные поля настроек

`create_settings()` принимает новые элементы из `ui.settings`:

- `AutoSwitch(key, text, default=False)` сохраняет значение при нажатии.
- `SavedInput(key, text, default="", masked=False, save_on="blur")` использует
  тот же режим сохранения, что и `Input`. `save_on="button"` включает кнопку.
  `masked` скрывает ввод на экране. Значение хранится в настройках установки,
  как и у обычного поля.
- `PopupSelector(key, text, options, default)` показывает текущий вариант
  акцентным цветом рядом со стрелкой справа. Щелчок открывает нативный список,
  а выбор сразу сохраняет ID.
- `MultiSelector(key, text, options, default=[])` сохраняет список ID сразу
  после каждого изменения. Кнопка «Готово» закрывает список. В длинных
  списках доступен поиск.
- `Page(key, text, fields)` открывает подраздел и возвращает к прежней
  странице кнопкой «Назад». Внутрь можно помещать поля настроек и другие подразделы.

Варианты передаются парами `(id, label)`. В обоих списках вместо массива
можно передать обработчик без аргументов, в том числе `async def`. Клиент
открывает диалог сразу. При ошибке есть «Повторить». Изменение другого поля
делает загруженные варианты устаревшими.

У полей есть условия `visible_when=(key, value)` и `enabled_when=(key, value)`.
Они используют значения сохранённых полей. Скрытие не удаляет сохранённое
значение. При сохранении видимость и подписи обновляются на месте.
`on_settings_changed(key, value)` вызывается в хосте после записи отдельного
поля и для каждого поля, значение которого изменилось при сбросе.

[Пример с настройками и динамической строкой](../tools/ovygram/examples/native_settings.ovyplugin)

### Чтение списков

`desktop.lists.dialogs(account)` перечисляет диалоги, `participants(chat)`
возвращает доступные аккаунту записи участников группы, а `shared_media(chat)`
возвращает сообщения выбранного типа. Все три функции используются через
`async for`. Параметр `limit` задаёт размер страницы. Следующая страница
запрашивается по мере чтения, даже если плагин пропустил все строки предыдущей.

```python
async for message in lists.shared_media(chat, kind="file"):
    if message.attachment and message.attachment.name.lower().endswith(".pdf"):
        self.log(message.attachment.name)
```

Для штатного экрана участников используй `lists.hide_members(chat, peer_ids)`,
а для общих медиа — `lists.hide_shared_media(chat, message_ids)`. Фильтры
скрывают строки по ID. Для скрытия целых чатов используй `ui.hide_chats`.
Все три операции возвращают объект с методом `remove()` и снимаются при
выгрузке плагина. Telegram продолжает хранить исходные данные и позиции
страниц. Счётчики участников и медиа показывают серверные итоги.

### Фильтры штатного поиска

Плагин может зарегистрировать кнопку в `search.actions`. Обработчик получает
`PanelContext` с аккаунтом, чатом и handle области под выбором чата.
`search.add_filter(panel.handle, panel.account_id, predicate, chat=panel.chat)`
добавляет для этого окна и чата свой фильтр. Условие может быть обычной функцией
или coroutine и должно возвращать `bool`. Объект результата содержит текст,
время, ID отправителя, признак медиа и число ссылок. Для поддерживаемых
сервером условий доступны `min_date`, `max_date` (Unix-секунды) и `media`
(`photo`, `video`, `document`, `voice`, `url`).

Клиент обрабатывает страницы в порядке Telegram и сохраняет исходный курсор.
После шести страниц без видимых совпадений он ждёт явного вызова `rule.more()`.
Пока поиск продолжается, число совпадений относится к уже просмотренным
страницам. Условия разных плагинов применяются совместно. При ошибке или
тайм-ауте Python-фильтра текущая страница остаётся доступной. При закрытии
панели поиск отменяет связанные запросы, а при удалении фильтра обычная выдача
восстанавливается.

[Пример фильтра «Две ссылки»](../tools/ovygram/examples/search_links.ovyplugin)

## Локализация плагинов (`desktop.i18n`)

Плагины автоматически получают текущий язык интерфейса из настроек Telegram.
Порядок выбора перевода:

1. Точный код активного языка Telegram (например `ru`, `en`, `de`, `pt-br`).
2. Базовый код языка (например `pt` для `pt-br`) и базовый языковой пакет, если выбран производный.
3. Английский (`en`), если он задан в плагине.
4. Явный `default` (если передан) либо первый доступный перевод в плагине.

### Способы объявления переводов

1. **Словарь `TRANSLATIONS` в классе плагина или вызов `self.tr({...})`:**

```python
from base_plugin import BasePlugin
from desktop import i18n

__name__ = "Greeting"
__name_i18n__ = {"en": "Greeting", "ru": "Приветствие"}
__description__ = "Localized example plugin."
__description_i18n__ = {
    "en": "Localized example plugin.",
    "ru": "Пример плагина с поддержкой языков.",
}

class GreetingPlugin(BasePlugin):
    TRANSLATIONS = {
        "en": {"hello": "Hello, {user}!"},
        "ru": {"hello": "Привет, {user}!"},
    }

    def on_plugin_load(self):
        self.log(self.tr("hello", user="Ovygram"))
        self.log(i18n.pick({"en": "Settings", "ru": "Настройки"}))
        self.subscribe("language_changed", self.on_lang)

    def on_lang(self, event):
        # event.details: {"language": "...", "base_language": "...", "ui_language": "en"|"ru"}
        self.log(f"Language switched to {self.get_language()}")
```

2. **Файлы `locales/<lang>.json` в `.ovyzip`:**

Помести файлы вида `locales/en.json`, `locales/ru.json` (плоский JSON-объект `{"key": "text"}`)
внутри архива `.ovyzip`. Методы `self.tr("key")`, `i18n.tr("key")` и `i18n.load_locales()`
подхватывают их автоматически.

3. **Локализация названия и описания в списке и установщике:**

Опциональные метатеги `__name_i18n__` и `__description_i18n__` (словари `{код_языка: строка}`
до 32 языков) используются в списке плагинов, карточке плагина и окне установки. Обязательные
`__name__` и `__description__` остаются резервным значением.

