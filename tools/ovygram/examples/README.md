# Example Plugins

Each example declares its required Ovygram Desktop SDK version. Import the file
in **Settings → Plugins** and enable it. The docstring at the top of each file
explains which SDK patterns it demonstrates. All examples include English and
Russian localization (`__name_i18n__`, `__description_i18n__`, `desktop.i18n` /
`self.tr(...)`) with English as the fallback.

## Practical Plugins

| Example | What it does | What it teaches |
| --- | --- | --- |
| [`quick_save`](quick_save.ovyplugin) | Choose a recipient and confirm the forwarding destination | Per-account settings and selection menus |
| [`edit_diff`](edit_diff.ovyplugin) | Compare edits observed while running | Bounded in-memory history and deletion events |
| [`currency_rates`](currency_rates.ovyplugin) | Exchange rates page opened from the main menu or settings | Background HTTP with the standard library, atomic disk cache, periodic timer, `ui.Section`, `ui.Card`, `ui.settings.Link` |
| [`weather`](weather.ovyplugin) | `/weather City` (and `/погода`) sends current weather to the chat | PyPI dependency (`requests`), message-field commands with city suggestions (`desktop.commands`), background task, `desktop.i18n` |
| [`wiki_summary`](wiki_summary.ovyplugin) | "What is this?" in the message menu fetches a Wikipedia summary | Async menu item, REST API, URL escaping, native `Dialog` with `footer_action`, auto language selection |
| [`rss_feed`](rss_feed.ovyplugin) | Sends new RSS or Atom feed items to Saved Messages | Background polling, XML parsing, atomic state across restarts, `ui.settings.Button`, anti-flooding |
| [`clean_links`](clean_links.ovyplugin) | Strips `utm_*`, `fbclid`, `si`, etc. from outgoing links | Fast synchronous `before_send` hook; returning `DEFAULT` preserves message formatting |
| [`away_reply`](away_reply.ovyplugin) | Auto-reply in private chats | `new_message` event, careful filtering, rate limiting, per-account settings |
| [`chat_stats`](chat_stats.ovyplugin) | Most active participants and hourly activity charts | Paginated `client.history`, live `ui.Progress`, stopping when closed, `Canvas` charts |
| [`reminders`](reminders.ovyplugin) | "Remind me in…" in the message menu | Multiple menu items, atomic JSON writes, one shared timer, `client.navigate` back to the message |
| [`qr_code`](qr_code.ovyplugin) | QR code for a message's text, optionally sent as a photo | Binary PyPI wheel (`Pillow` + `qrcode`), background rendering, `desktop.media.send_photo` |
| [`math_autocomplete`](math_autocomplete.ovyplugin) | Live result suggestion for `1+3=` in the compose field | Compose state, focused keybindings, safe arithmetic evaluation with `ast` |
| [`note_draft`](note_draft.ovyplugin) | Local note draft window from the main menu or settings | `ui.Window`, `ui.settings.Link`, input validation, status tones, persistent dict settings |

## SDK Capabilities

| Example | What it demonstrates |
| --- | --- |
| [`lifecycle`](lifecycle.ovyplugin) | Load/unload lifecycle, all `ui.settings` controls (`Header`, `Switch`, `Input`, `Selector`, `Button`, `Link`), `self.tr()` / `self.get_language()` |
| [`account_events`](account_events.ovyplugin) | Accounts, typed TL RPC, and events (`new_message`, `account_changed`, `chat_changed`, `reaction_changed`, `theme_changed`, `language_changed`) |
| [`text_hooks`](text_hooks.ovyplugin), [`rpc_hooks`](rpc_hooks.ovyplugin) | Outgoing send hooks and RPC request/response hooks |
| [`media_transfer`](media_transfer.ovyplugin) | Native file picker (`media.pick_file`), file upload/download with progress, native download queue (`media.downloads`), and download events |
| [`selection_menu`](selection_menu.ovyplugin) | SDK 7 menu filters for selected text and whole messages, typed selection context |
| [`ui_widgets`](ui_widgets.ovyplugin), [`chat_bar`](chat_bar.ovyplugin), [`section`](section.ovyplugin), [`menus`](menus.ovyplugin) | Windows, `Card`/`Divider`/`Progress`/`Slider`/`Canvas`, dialogs with `footer_action`, chat bar, plugin section, and all four menus (`main`, `chat`, `profile`, `message`) |
| [`top_bar`](top_bar.ovyplugin), [`chat_style`](chat_style.ovyplugin), [`highlight`](highlight.ovyplugin) | Built-in Telegram elements, chat and message decorations, live theme colors, hiding chats |
| [`panel_buttons`](panel_buttons.ovyplugin) | Native buttons in the chat top bar and compose bar, `PanelContext`, live updates, and cleanup |
| [`settings_button`](settings_button.ovyplugin) | Embedding persistent rows in Telegram's Settings screen via `ui.Placement` |
| [`native_settings`](native_settings.ovyplugin) | Native plugin settings, async choices, conditional fields, and navigation from a message menu |
| [`search_links`](search_links.ovyplugin) | Custom predicate filter for native message search (`desktop.search`, `search.actions`, `ui.Insert`) |
| [`quick_actions`](quick_actions.ovyplugin) | Named actions (`desktop.actions.register`) across menu, system tray, window/global shortcuts, local `tg://ovyaction` links, and `client.navigate` |
| [`notification_filter`](notification_filter.ovyplugin) | Desktop notification banner masking, hiding, and grouping (`desktop.notifications.add_rule`) |
| [`shared_files`](shared_files.ovyplugin) | Lazy shared-media listing (`desktop.lists.shared_media`), hiding shared media rows (`lists.hide_shared_media`), and `client.navigate` |
| [`widget_inspector`](widget_inspector.ovyplugin), [`native_events`](native_events.ovyplugin) | Live Qt widget tree with insertion positions, click-through `Overlay`, native window events, and Qt signals/slots |

## Rules These Examples Follow

- **Do not block the main thread.** Run network I/O, disk I/O, and heavy
  computation in `async def` handlers and `run_in_background`. Hooks are
  synchronous: keep them fast and local, and offload async work via
  `self.run_async(...)`.
- **Assume the network is unreliable.** Set timeouts on every request, send a
  clear `User-Agent`, report errors to the user or log them, and never crash
  the plugin.
- **Do not modify messages unnecessarily.** Return `HookResult()` when nothing
  changed; assigning `message.text` clears existing formatting entities.
- **Avoid flooding.** Rate-limit auto-replies, let the first feed poll record
  existing entries without posting them, and cap messages sent per check.
- **Keep state in the data directory.** Use `get_plugin_data_dir()` with atomic
  writes (write a temporary file and call `replace`); write settings on the
  main thread only.
- **Localize user-facing strings.** Provide `__name_i18n__`,
  `__description_i18n__`, and `TRANSLATIONS` with `self.tr(...)` /
  `desktop.i18n` (with English as the fallback), and react to
  `language_changed` when labels are registered up front.
- **Declare the minimum SDK version.** Set `__desktop_sdk__` to the lowest
  version that supports the APIs your plugin requires. Keep `5` if SDK 5
  already meets those requirements; use `6` for SDK 6 features such as the
  native settings fields in [`native_settings`](native_settings.ovyplugin).
- **Check optional APIs cleanly.** Use `desktop.supports("module.symbol")`
  before calling capability-gated operations.
- **Everything cleans up on unload.** Hooks, subscriptions, menu items, panel
  buttons, notification rules, actions, surfaces, and timers belong to the
  plugin installation and are removed automatically when unloaded.

For details, see the [plugin guide](../../../docs/guide.md).
