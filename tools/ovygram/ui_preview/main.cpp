#include "base/integration.h"
#include "QtCore/QUuid"
#include "ovygram/keywords.h"
#include "ovygram/feature_dialogs.h"
#include "ovygram/call_bandwidth.h"
#include "ovygram/keyword_view.h"
#include "ovygram/experimental_ru.h"
#include "base/event_filter.h"
#include "base/parse_helper.h"
#include "base/unique_qptr.h"
#include "base/concurrent_timer.h"
#include "ovygram/auto_update_view.h"
#include "ovygram/details_view.h"
#include "ovygram/extra_features.h"
#include "ovygram/poll_results_cache.h"
#include "ovygram/forward_account_strip.h"
#include "ovygram/i18n.h"
#include "ovygram/plugin_install_view.h"
#include "ovygram/plugin_list_view.h"
#include "ovygram/plugin_main_menu.h"
#include "ovygram/plugin_management_view.h"
#include "ovygram/plugin_popup_menu.h"
#include "ovygram/plugin_ui_tree.h"
#include "ovygram/plugin_proxy_view.h"
#include "ovygram/stacked_drafts_view.h"
#include "ovygram/telemetry_view.h"
#include "ovygram/time_format.h"
#include "plugin_list.h"
#include "ui/effects/animations.h"
#include "ui/emoji_config.h"
#include "ui/integration.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/layer_widget.h"
#include "info/profile/info_profile_text.h"
#include "ui/main_queue_processor.h"
#include "ui/painter.h"
#include "ui/style/style_core_palette.h"
#include "ui/vertical_list.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/menu/menu_item_base.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/widgets/separate_panel.h"
#include "ui/wrap/slide_wrap.h"
#include "styles/style_boxes.h"
#include "styles/style_chat.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_info.h"
#include "styles/style_info_profile_actions.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"

#include <QtCore/QCommandLineParser>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QPainter>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QTextEdit>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace {

rpl::event_stream<> UpdateRequests;
const auto SampleInstallationId = u"1247457d-0214-4fd2-b8fd-8fac5b72e41a"_q;

class PreviewApplication final : public QApplication {
public:
	using QApplication::QApplication;

	bool notify(QObject *object, QEvent *event) override {
		if (event->type() == QEvent::UpdateRequest) {
			UpdateRequests.fire({});
		}
		return QApplication::notify(object, event);
	}
};

class Integration final : public base::Integration, public Ui::Integration {
public:
	Integration(int argc, char **argv) : base::Integration(argc, argv) {
		base::Integration::Set(this);
		Ui::Integration::Set(this);
	}
	~Integration() {
		QThreadPool::globalInstance()->waitForDone();
	}

	void enterFromEventLoop(FnMut<void()> &&call) override { call(); }
	bool logSkipDebug() override { return true; }
	void logMessageDebug(const QString &) override {}
	void logMessage(const QString &text) override { qInfo().noquote() << text; }
	void postponeCall(FnMut<void()> &&call) override {
		QTimer::singleShot(0, qApp, [call = std::move(call)]() mutable { call(); });
	}
	void registerLeaveSubscription(not_null<QWidget*>) override {}
	void unregisterLeaveSubscription(not_null<QWidget*>) override {}
	QString emojiCacheFolder() override { return _temp.filePath(u"emoji"_q); }
	QString fontsCacheFolder() override { return _temp.filePath(u"fonts"_q); }
	QString openglCheckFilePath() override { return _temp.filePath(u"opengl"_q); }
	QString angleBackendFilePath() override { return _temp.filePath(u"angle"_q); }
	void touchCounterIncrement() override { ++_touches; }
	int touchCounterNow() override { return _touches; }

private:
	QTemporaryDir _temp;
	int _touches = 0;
};

void Check(bool condition, const char *message) {
	if (!condition) {
		throw std::runtime_error(message);
	}
}

void ApplyPalette(const QString &path) {
	if (path.isEmpty()) {
		return;
	}
	auto file = QFile(path);
	Check(file.open(QIODevice::ReadOnly), "Can't read the preview palette.");
	const auto source = QString::fromUtf8(base::parse::stripComments(file.readAll()));
	const auto expression = QRegularExpression(u"(\\w+)\\s*:\\s*(#[0-9a-fA-F]{6,8}|\\w+)\\s*;"_q);
	auto values = expression.globalMatch(source);
	auto palette = style::palette();
	auto count = 0;
	while (values.hasNext()) {
		const auto match = values.next();
		const auto name = match.captured(1).toLatin1();
		const auto value = match.captured(2).toLatin1();
		if (!value.startsWith('#')) {
			palette.setColor(QLatin1String(name), QLatin1String(value));
		} else {
			const auto rgb = QColor(QString::fromLatin1(value.left(7)));
			const auto alpha = value.size() == 9 ? value.mid(7).toInt(nullptr, 16) : 255;
			palette.setColor(QLatin1String(name), rgb.red(), rgb.green(), rgb.blue(), alpha);
		}
		++count;
	}
	Check(count > 0, "The preview palette has no colors.");
	palette.finalize();
	style::main_palette::apply(palette);
}

QJsonObject SamplePlugin() {
	return {
		{ u"name"_q, u"Proxy Tunnel (Windows)"_q },
		{ u"name_i18n"_q, QJsonObject{
			{ u"en"_q, u"Proxy Tunnel (Windows)"_q },
			{ u"ru"_q, u"Прокси-туннель (Windows)"_q },
		} },
		{ u"id"_q, u"proxy_tunnel_windows"_q },
		{ u"plugin_id"_q, u"proxy_tunnel_windows"_q },
		{ u"version"_q, u"1.0.3"_q },
		{ u"display_author"_q, Ovygram::Tr(u"Unknown author", u"Неизвестный автор") },
		{ u"description"_q,
			u"Import proxy profiles from HTTPS subscriptions, text, Base64 and JSON. "
			u"Server search and automatic updates."_q },
		{ u"description_i18n"_q, QJsonObject{
			{ u"en"_q,
				u"Import proxy profiles from HTTPS subscriptions, text, Base64 and JSON. "
				u"Server search and automatic updates."_q },
			{ u"ru"_q,
				u"Импорт профилей прокси из HTTPS-подписок, текста, Base64 и JSON. "
				u"Поиск серверов и автообновление."_q },
		} },
		{ u"release"_q, true },
		{ u"enabled"_q, true },
		{ u"loaded"_q, true },
		{ u"requirements"_q, QJsonArray{ u"pyyaml==6.0.2"_q } },
		{ u"trust"_q, QJsonObject{ { u"status"_q, u"unverified"_q } } },
	};
}

QJsonArray SamplePluginList() {
	auto subscriptions = SamplePlugin();
	subscriptions.insert(u"python_bytes"_q, 1048576);
	subscriptions.insert(u"helper_bytes"_q, 33554432);
	subscriptions.insert(u"name"_q, u"VLESS · Subscriptions (Windows)"_q);
	subscriptions.insert(u"name_i18n"_q, QJsonObject{
		{ u"en"_q, u"VLESS · Subscriptions (Windows)"_q },
		{ u"ru"_q, u"VLESS · Подписки (Windows)"_q },
	});
	subscriptions.insert(u"version"_q, u"1.0.8"_q);
	subscriptions.insert(u"installation_id"_q, u"8e88c753"_q);
	return {
		QJsonObject{
			{ u"name"_q, u"Reminders"_q },
			{ u"name_i18n"_q, QJsonObject{
				{ u"en"_q, u"Reminders"_q },
				{ u"ru"_q, u"Напоминания"_q },
			} },
			{ u"installation_id"_q, u"c65e509c"_q },
			{ u"plugin_id"_q, u"reminders"_q },
			{ u"version"_q, u"1.0.0"_q },
			{ u"description"_q, u"Saves chat reminders and notifies on schedule."_q },
			{ u"description_i18n"_q, QJsonObject{
				{ u"en"_q, u"Saves chat reminders and notifies on schedule."_q },
				{ u"ru"_q, u"Сохраняет напоминания в чатах и уведомляет по расписанию."_q },
			} },
			{ u"enabled"_q, true },
			{ u"loaded"_q, true },
			{ u"trust"_q, QJsonObject{ { u"status"_q, u"unverified"_q } } },
		},
		subscriptions,
		QJsonObject{
			{ u"name"_q, u"What is this? (Wikipedia)"_q },
			{ u"name_i18n"_q, QJsonObject{
				{ u"en"_q, u"What is this? (Wikipedia)"_q },
				{ u"ru"_q, u"Что это? (Википедия)"_q },
			} },
			{ u"installation_id"_q, u"1c03ee79"_q },
			{ u"plugin_id"_q, u"wikipedia"_q },
			{ u"version"_q, u"1.0.1"_q },
			{ u"description"_q, u"Looks up selected text on Wikipedia."_q },
			{ u"description_i18n"_q, QJsonObject{
				{ u"en"_q, u"Looks up selected text on Wikipedia."_q },
				{ u"ru"_q, u"Ищет выделенный текст в Википедии."_q },
			} },
			{ u"trust"_q, QJsonObject{ { u"status"_q, u"verified"_q } } },
			{ u"update"_q, QJsonObject{ { u"latest_version"_q, u"1.0.2"_q } } },
		},
	};
}

QJsonArray SampleSettings(bool longForm) {
	auto fields = QJsonArray{ QJsonObject{
		{ u"kind"_q, u"link"_q },
		{ u"key"_q, u"open"_q },
		{ u"action_id"_q, u"sample-settings"_q },
		{ u"text"_q, Ovygram::Tr(u"Open \"Proxy Tunnel\"", u"Открыть «Прокси-туннель»") },
		{ u"description"_q, Ovygram::Tr(
			u"Also available from the side menu above the chat list",
			u"Также доступно из бокового меню над списком чатов") },
	} };
	if (longForm) {
		for (auto index = 1; index <= 18; ++index) {
			fields.append(QJsonObject{
				{ u"kind"_q, u"switch"_q },
				{ u"key"_q, QString::number(index) },
				{ u"text"_q, Ovygram::Tr(u"Setting %1", u"Настройка %1").arg(index) },
				{ u"value"_q, index % 2 == 0 },
			});
		}
	}
	return fields;
}

QJsonObject InstallInfo(const QString &scenario) {
	auto metadata = SamplePlugin();
	if (scenario == u"install-long"_q) {
		const auto base = Ovygram::I18n::PluginDescription(metadata);
		metadata.insert(u"description"_q,
			(base + u"\n\n"_q).repeated(12)
			+ Ovygram::Tr(u"End of full description.", u"Конец полного описания."));
		metadata.remove(u"description_i18n"_q);
	}
	auto old = metadata;
	old.insert(u"version"_q, u"1.0.2"_q);
	old.insert(u"installation_id"_q, u"8e88c753000000000000000000000001"_q);
	auto installations = QJsonArray();
	if (scenario == u"install-update"_q || scenario == u"install-multiple"_q) {
		installations.append(old);
	}
	if (scenario == u"install-multiple"_q) {
		old.insert(u"installation_id"_q, u"1c03ee79000000000000000000000002"_q);
		old.insert(u"version"_q, u"1.0.1"_q);
		installations.append(old);
	}
	return {
		{ u"metadata"_q, metadata },
		{ u"trust"_q, metadata.value(u"trust"_q) },
		{ u"sha256"_q, u"1111111111111111111111111111111111111111111111111111111111111111"_q },
		{ u"installations"_q, installations },
	};
}

// Native layer shell with the same fit-to-content behavior as the settings page.
class SettingsLayer final : public Ui::LayerWidget {
public:
	SettingsLayer(QWidget *parent, QString name, int desiredWidth, bool hasBack = true)
	: SettingsLayer(parent, rpl::single(std::move(name)), desiredWidth, hasBack) {
	}

	SettingsLayer(QWidget *parent, rpl::producer<QString> name, int desiredWidth, bool hasBack = true)
	: Ui::LayerWidget(parent)
	, _desiredWidth(desiredWidth)
	, _title(Ui::CreateChild<Ui::FlatLabel>(this, std::move(name), st::boxTitle))
	, _back(Ui::CreateChild<Ui::IconButton>(this, st::separatePanelBack))
	, _close(Ui::CreateChild<Ui::IconButton>(this, st::boxTitleClose))
	, _scroll(Ui::CreateChild<Ui::ScrollArea>(this, st::boxScroll))
	, _content(_scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(_scroll))) {
		_back->setAccessibleName(Ovygram::Tr(u"Back", u"Назад"));
		_back->setVisible(hasBack);
		_close->setAccessibleName(Ovygram::Tr(u"Close", u"Закрыть"));
		_back->setClickedCallback([this] { closeLayer(); });
		_close->setClickedCallback([this] { closeLayer(); });
	}

	not_null<Ui::VerticalLayout*> content() const { return _content.data(); }
	int scrollMaximum() const { return _scroll->scrollTopMax(); }
	void setBackCallback(Fn<void()> callback) { _back->setClickedCallback(std::move(callback)); }

	void parentResized() override {
		const auto gap = style::ConvertScale(24);
		const auto width = std::min(_desiredWidth, parentWidget()->width() - 2 * gap);
		const auto head = st::boxTitleHeight;
		const auto footer = style::ConvertScale(6);
		const auto margins = _content->getMargins();
		_content->resizeToWidth(width - margins.left() - margins.right());
		const auto height = std::min(head + _content->height() + footer, parentWidget()->height() - 2 * gap);
		resize(width, height);
		move((parentWidget()->width() - width) / 2, gap);
		_scroll->setGeometry(0, head, width, height - head - footer);
		_back->moveToLeft(0, (head - _back->height()) / 2, width);
		_close->moveToRight(0, (head - _close->height()) / 2, width);
		_title->resizeToWidth(width - 2 * head);
		_title->moveToLeft(_back->isHidden() ? st::boxTitlePosition.x() : head,
			(head - _title->height()) / 2, width);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		auto painter = QPainter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setBrush(st::windowBg);
		painter.drawRoundedRect(rect(), st::boxRadius, st::boxRadius);
		painter.fillRect(0, st::boxTitleHeight - st::lineWidth, width(), st::lineWidth, st::shadowFg);
	}

private:
	const int _desiredWidth;
	const not_null<Ui::FlatLabel*> _title;
	const not_null<Ui::IconButton*> _back;
	const not_null<Ui::IconButton*> _close;
	const not_null<Ui::ScrollArea*> _scroll;
	const QPointer<Ui::VerticalLayout> _content;
};

QWidget *ByName(QWidget *root, const QString &name) {
	for (const auto widget : root->findChildren<QWidget*>()) {
		const auto rp = dynamic_cast<Ui::RpWidget*>(widget);
		if (rp && widget->isVisible()
			&& (rp->accessibilityName() == name || widget->accessibleName() == name)) {
			return widget;
		}
	}
	return nullptr;
}

bool Scrolls(QWidget *root) {
	for (const auto widget : root->findChildren<QWidget*>()) {
		const auto scroll = dynamic_cast<Ui::ScrollArea*>(widget);
		if (scroll && scroll->isVisible() && scroll->scrollTopMax() > 0) {
			return true;
		}
	}
	return false;
}

void Click(QWidget *root, const QString &name) {
	const auto button = ByName(root, name);
	Check(button != nullptr, "Expected control is not visible.");
	QTest::mouseClick(button, Qt::LeftButton);
	QApplication::processEvents();
}

void VerifySettingsAutosave() {
	auto saves = QStringList();
	auto layout = Ui::VerticalLayout(nullptr);
	const auto basicInput = QJsonObject{
		{ u"kind"_q, u"input"_q }, { u"key"_q, u"auto"_q },
		{ u"text"_q, Ovygram::Tr(u"Autosave", u"Автосохранение") },
		{ u"value"_q, u"initial"_q },
	};
	auto maskedInput = basicInput;
	maskedInput.insert(u"kind"_q, u"saved_input"_q);
	maskedInput.insert(u"key"_q, u"masked"_q);
	maskedInput.insert(u"masked"_q, true);
	auto manualInput = basicInput;
	manualInput.insert(u"key"_q, u"manual"_q);
	manualInput.insert(u"save_on"_q, u"button"_q);
	const auto toggle = Ovygram::Tr(u"Enable feature", u"Включить функцию");
	const auto choice = Ovygram::Tr(u"Second option", u"Второй вариант");
	const auto fields = QJsonArray{ basicInput, maskedInput, manualInput, QJsonObject{
		{ u"kind"_q, u"switch"_q }, { u"key"_q, u"switch"_q },
		{ u"text"_q, toggle }, { u"value"_q, false },
	}, QJsonObject{
		{ u"kind"_q, u"selector"_q }, { u"key"_q, u"selector"_q },
		{ u"text"_q, Ovygram::Tr(u"Options", u"Варианты") }, { u"value"_q, 0 },
		{ u"items"_q, QJsonArray{ Ovygram::Tr(u"First option", u"Первый вариант"), choice } },
	} };
	Ovygram::AddPluginSettings(&layout, fields, [](QJsonValue, bool) {},
		{ .save = [&](QString key, QJsonValue value, QString) {
			saves.push_back(key + u'=' + value.toVariant().toString());
			return value != QJsonValue(u"retry"_q) || saves.count(u"auto=retry"_q) > 1;
		} });
	layout.resizeToWidth(440);
	layout.show();
	layout.activateWindow();
	QApplication::processEvents();
	const auto inputs = layout.findChildren<QLineEdit*>();
	Check(inputs.size() == 3, "Expected three settings inputs.");
	const auto automatic = inputs[0];
	const auto masked = inputs[1];
	const auto manual = inputs[2];
	const auto save = Ovygram::Tr(u"Save", u"Сохранить");
	Check(!ByName(automatic->parentWidget(), save) && !ByName(masked->parentWidget(), save)
		&& ByName(manual->parentWidget(), save)
		&& !ByName(&layout, Ovygram::Tr(u"Save settings", u"Сохранить настройки"))
		&& masked->echoMode() == QLineEdit::Password, "Fields should autosave and preserve masking.");
	const auto edit = [](QLineEdit *input, const char *value) {
		input->setFocus();
		Check(input->hasFocus(), "Expected the settings field to have focus.");
		input->selectAll();
		QTest::keyClicks(input, value);
	};
	edit(automatic, "blur");
	Check(saves.isEmpty(), "Typing alone must not save the setting.");
	masked->setFocus();
	Check(saves == QStringList{ u"auto=blur"_q }, "Blurring the field must save once.");
	edit(automatic, "retry");
	QTest::keyClick(automatic, Qt::Key_Return);
	Check(saves.size() == 2 && automatic->text() == u"retry"_q,
		"A rejected Enter save should preserve the text.");
	QTest::keyClick(automatic, Qt::Key_Return);
	masked->setFocus();
	Check(saves == QStringList{ u"auto=blur"_q, u"auto=retry"_q, u"auto=retry"_q },
		"Enter should retry and save once without repeating on blur.");
	edit(masked, "updated");
	QTest::keyClick(masked, Qt::Key_Return);
	Check(saves.size() == 4 && saves.back() == u"masked=updated"_q, "Masked text should autosave.");
	Click(&layout, toggle);
	Check(saves.size() == 5 && saves.back() == u"switch=true"_q, "Switch must save immediately.");
	Click(&layout, choice);
	Check(saves.size() == 6 && saves.back() == u"selector=1"_q, "Selector must save immediately.");
	edit(manual, "manual");
	QTest::keyClick(manual, Qt::Key_Return);
	automatic->setFocus();
	Check(saves.size() == 6, "A manual field should wait for its button.");
	Click(&layout, save);
	Check(saves.size() == 7 && saves.back() == u"manual=manual"_q, "The button must save the manual field.");
}

QString PluginSubscriptionsName() {
	return Ovygram::Tr(u"VLESS · Subscriptions", u"VLESS · Подписки");
}

QString PluginMcpName() {
	return Ovygram::Tr(u"Ovygram MCP Server", u"MCP-сервер Ovygram");
}

class Preview final : public Ui::RpWidget {
public:
	Preview(QString scenario, QString output, QStringList actions, bool check)
	: _scenario(std::move(scenario))
	, _output(std::move(output))
	, _actions(std::move(actions))
	, _check(check)
	, _layers(this, [] { return std::shared_ptr<Ui::Show>(); }) {
		setWindowTitle(u"Ovygram — предпросмотр"_q);
		_layers.setGeometry(rect());
	}

	~Preview() {
		for (const auto &[id, surface] : _surfaces) {
			if (surface->box) {
				disconnect(surface->box, nullptr, this, nullptr);
			}
		}
		disconnect(&_process, nullptr, this, nullptr);
		if (_process.state() != QProcess::NotRunning) {
			_process.closeWriteChannel();
			if (!_process.waitForFinished(1500)) {
				_process.kill();
				_process.waitForFinished(1000);
			}
		}
	}

	void start(const QString &plugin, const QString &menu, const QString &setting,
			const QString &python, const QString &dependencies) {
		if (!plugin.isEmpty()) {
			startPlugin(plugin, menu, setting, python, dependencies);
		} else if (_scenario == u"plugin-main-menu"_q || _scenario == u"plugin-main-menu-long"_q) {
			showPluginMainMenu();
			finishSoon();
		} else if (_scenario == u"plugin-message-menu"_q) {
			showPluginMessageMenu();
			finishSoon();
		} else if (_scenario.startsWith(u"profile-info-"_q)) {
			showProfileInfo();
			finishSoon();
		} else if (_scenario == u"stacked-drafts"_q || _scenario == u"stacked-drafts-menu"_q) {
			showStackedDrafts();
			finishSoon();
		} else if (_scenario.startsWith(u"message-info"_q)) {
			showMessageInfoMenu();
			finishSoon();
		} else if (_scenario == u"device"_q) {
			_layers.showBox(Box([](not_null<Ui::GenericBox*> box) {
				Ovygram::DeviceBox(box, u"Desktop"_q, u"Linux"_q, {}, {},
					[](QString model, QString os) {
						Check(model == u"Desktop"_q && os == u"Linux"_q, "Invalid device");
					});
			}), Ui::LayerOption::KeepOther, anim::type::instant);
			finishSoon();
		} else if (_scenario == u"keyword-rules"_q) {
			_keywordRules = QJsonObject{
				{ "a", QJsonObject{ { "pattern", Ovygram::Tr(u"Meeting", u"Встреча") },
					{ "mode", 0 }, { "enabled", true } } },
				{ "b", QJsonObject{ { "pattern", Ovygram::Tr(u"Order", u"Заказ") },
					{ "patterns", QJsonArray{ Ovygram::Tr(u"Order", u"Заказ"), Ovygram::Tr(u"Invoice", u"Счёт") } },
					{ "mode", 1 }, { "enabled", true }, { "chatScope", 1 },
					{ "chats", QJsonArray{
						QJsonObject{ { "id", u"101"_q }, { "name", Ovygram::Tr(u"Work", u"Работа") } },
						QJsonObject{ { "id", u"102"_q }, { "name", Ovygram::Tr(u"Orders", u"Заказы") } },
					} } } },
				{ "c", QJsonObject{ { "pattern", Ovygram::Tr(u"Project deadline", u"Срок сдачи проекта") },
					{ "mode", 2 }, { "recipient", Ovygram::Tr(u"Work", u"Работа") }, { "enabled", false },
					{ "chatScope", 2 },
					{ "chats", QJsonArray{
						QJsonObject{ { "id", u"103"_q }, { "name", Ovygram::Tr(u"Off-topic", u"Флудилка") } },
					} } } },
			};
			showFeaturePage(Ovygram::FeaturePage::Keywords);
			finishSoon();
		} else if (_scenario == u"keywords"_q) {
			const auto pickChats = [this](int scope, QJsonArray current, Fn<void(QJsonArray)> done) {
				_layers.showBox(Box([=](not_null<Ui::GenericBox*> picker) {
					picker->setTitle(Ovygram::TrValue(
						scope == 1 ? u"Watch only these chats"_q : u"Exclude chats"_q,
						scope == 1 ? u"Искать только в чатах"_q : u"Исключить чаты"_q));
					auto checkedIds = std::set<QString>();
					for (const auto &entry : current) {
						checkedIds.insert(entry.toObject().value("id").toString());
					}
					const auto boxes = std::make_shared<std::vector<std::tuple<QString, QString, QPointer<Ui::Checkbox>>>>();
					for (const auto &[id, en, ru] : std::array<std::tuple<QString, QString, QString>, 4>{ {
							{ u"101"_q, u"Work"_q, u"Работа"_q },
							{ u"102"_q, u"Team"_q, u"Команда"_q },
							{ u"103"_q, u"Off-topic"_q, u"Флудилка"_q },
							{ u"104"_q, u"News"_q, u"Новости"_q },
						} }) {
						const auto name = Ovygram::Tr(en, ru);
						const auto cb = picker->addRow(object_ptr<Ui::Checkbox>(
							picker, name, checkedIds.contains(id), st::defaultBoxCheckbox));
						boxes->push_back({ id, name, cb });
					}
					picker->addButton(Ovygram::TrValue(u"Done"_q, u"Готово"_q), [=] {
						auto result = QJsonArray();
						for (const auto &[id, name, cb] : *boxes) {
							if (cb && cb->checked()) {
								result.push_back(QJsonObject{ { "id", id }, { "name", name } });
							}
						}
						done(std::move(result));
						picker->closeBox();
					});
					picker->addButton(Ovygram::TrValue(u"Cancel"_q, u"Отмена"_q), [=] { picker->closeBox(); });
				}), Ui::LayerOption::KeepOther, anim::type::instant);
			};
			_layers.showBox(Box([=](not_null<Ui::GenericBox*> box) {
				Ovygram::Keywords::Editor(box,
					QJsonObject{
						{ "pattern", Ovygram::Tr(u"Meeting", u"Встреча") },
						{ "patterns", QJsonArray{
							Ovygram::Tr(u"Meeting", u"Встреча"),
							Ovygram::Tr(u"Call", u"Созвон"),
						} },
						{ "similar", true },
						{ "mode", 1 },
						{ "chatScope", 1 },
						{ "chats", QJsonArray{
							QJsonObject{ { "id", u"101"_q }, { "name", Ovygram::Tr(u"Work", u"Работа") } },
							QJsonObject{ { "id", u"102"_q }, { "name", Ovygram::Tr(u"Team", u"Команда") } },
						} },
						{ "template", Ovygram::Tr(
							u"[{keyword}] in {chat} ({sender})\n{link}"_q,
							u"[{keyword}] в чате «{chat}» ({sender})\n{link}"_q) },
					},
					[](QJsonObject) {}, nullptr, pickChats);
			}), Ui::LayerOption::KeepOther, anim::type::instant);
			finishSoon();
		} else if (_scenario.startsWith(u"extra-features"_q)) {
			_featureValues[int(Ovygram::ExtraFeature::HidePaid)] = true;
			if (_scenario == u"extra-features-forwarded-date"_q) {
				_featureValues[int(Ovygram::ExtraFeature::TimestampSeconds)] = true;
				_featureValues[int(Ovygram::ExtraFeature::ForwardedOriginalDate)] = true;
			}
			if (_scenario == u"extra-features-forwarded-date"_q) {
				_featureValues[int(Ovygram::ExtraFeature::ShowSettingsCategories)] = true;
				showFeaturePage(Ovygram::FeaturePage::Chats);
			} else {
				showFeatureMenu();
			}
			if (_scenario == u"extra-features-forwarded-date"_q) {
				_layers.showBox(Box([this](not_null<Ui::GenericBox*> box) {
					Ovygram::BuildForwardedDateSettingsBox(
						box,
						_forwardedDateOptions.value(),
						[this](Ovygram::ForwardedDateOptions options) {
							_forwardedDateOptions = options;
						},
						_featureValues[int(Ovygram::ExtraFeature::TimestampSeconds)].value());
				}), Ui::LayerOption::KeepOther, anim::type::instant);
			}
			finishSoon();
		} else if (_scenario.startsWith(u"hidden-messages"_q)) {
			showHiddenMessagesPreview();
			if (_scenario == u"hidden-messages-menu"_q) {
				openHiddenMessagePreviewMenu(0, mapToGlobal(QPoint(width() / 2, height() / 3)));
				_captureWindow = _messageMenu.get();
			}
			finishSoon();
		} else if (_scenario == u"history-start"_q) {
			_messageMenu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
			_messageMenu->deleteOnHide(false);
			Ovygram::AddHiddenMessagesMenuItem(_messageMenu.get(), [this] {
				showHiddenMessagesPreview();
			});
			Ovygram::AddHistoryStartAction(_messageMenu.get(), [this] {
				_messageMenuActivations.push_back(u"history-start"_q);
			});
			_captureWindow = _messageMenu.get();
			_messageMenu->popup(mapToGlobal(QPoint(width() / 2, height() / 4)));
			finishSoon();
		} else if (_scenario.startsWith(u"inline-poll-results"_q)) {
			showInlinePoll();
			finishSoon();
		} else if (_scenario == u"proxies"_q) {
			showProxies();
			finishSoon();
		} else if (_scenario == u"removal"_q) {
			showRemoval();
			finishSoon();
		} else if (_scenario == u"update-channel"_q || _scenario == u"update-channel-ready"_q) {
			showUpdateChannel(_scenario == u"update-channel-ready"_q);
			finishSoon();
		} else if (_scenario == u"forward-accounts"_q || _scenario == u"forward-accounts-many"_q) {
			showForwardAccounts(_scenario == u"forward-accounts-many"_q);
			finishSoon();
		} else if (_scenario == u"diagnostics"_q) {
			showDiagnostics();
			finishSoon();
		} else if (_scenario.startsWith(u"install-"_q)) {
			showInstaller(InstallInfo(_scenario));
			finishSoon();
		} else if (_scenario == u"safe-mode-startup"_q) {
			_listPlugins = SamplePluginList();
			_listRecovery = true;
			_listLaunchBlocked = true;
			_layers.showBox(Box([this](not_null<Ui::GenericBox*> box) {
				Ovygram::BuildSafeModeStartupBox(box, [this] {
					QTimer::singleShot(0, this, [this] { showPluginList(); });
				});
			}), Ui::LayerOption::KeepOther, anim::type::instant);
			finishSoon();
		} else if (_scenario.startsWith(u"list-"_q)) {
			_listPlugins = SamplePluginList();
			if (_scenario == u"list-recovery"_q) {
				_listRecovery = true;
				_listLaunchBlocked = true;
				for (auto i = 0; i != _listPlugins.size(); ++i) {
					auto plugin = _listPlugins.at(i).toObject();
					if (plugin.value(u"enabled"_q).toBool()) {
						plugin.insert(u"loaded"_q, false);
					} else if (i == 1) {
						plugin.insert(u"error"_q, Ovygram::Tr(
							u"Plugin startup is currently disabled."_q,
							u"Запуск плагинов сейчас отключён."_q));
					}
					_listPlugins.replace(i, plugin);
				}
			}
			showPluginList();
			finishSoon();
		} else {
			auto sample = SamplePlugin();
			const auto enabled = _scenario != u"stopped"_q;
			sample.insert(u"enabled"_q, enabled);
			sample.insert(u"loaded"_q, enabled);
			auto fields = enabled ? SampleSettings(_scenario == u"long"_q) : QJsonArray();
			if (_scenario == u"settings-reset"_q) {
				sample.insert(u"previous"_q, true);
				fields.append(QJsonObject{
					{ u"kind"_q, u"switch"_q }, { u"key"_q, u"indicator"_q },
					{ u"text"_q, Ovygram::Tr(u"Show indicator", u"Показывать индикатор") },
					{ u"value"_q, true }, { u"default"_q, false },
				});
			}
			showDetails(std::move(sample), std::move(fields));
			finishSoon();
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter(this).fillRect(rect(), st::dialogsBg);
	}
	void resizeEvent(QResizeEvent *) override { _layers.setGeometry(rect()); }

private:
	void showPluginMainMenu();
	void showPluginMessageMenu(const QJsonObject &sample = {});
	void showProfileInfo();
	void showMessageInfoMenu();
	void showHiddenMessagesPreview(bool original = false);
	void openHiddenMessagePreviewMenu(int index, QPoint position);
	void showInlinePoll();
	void showFeatureMenu();
	void showFeaturePage(Ovygram::FeaturePage page);
	void fillFeaturePage(not_null<Ui::VerticalLayout*> layout, Ovygram::FeaturePage page);
	void showStackedDrafts();
	Ui::PopupMenu *openDraftSendMenu();
	void verifyStackedDrafts();
	void showPluginList();
	void buildPluginList();
	void showListNotice(QString title, QString body);
	void exitLater(int code) {
		if (_exiting) {
			return;
		}
		_exiting = true;
		QTimer::singleShot(0, qApp, [code] { QCoreApplication::exit(code); });
	}

	void showDetails(QJsonObject plugin, QJsonArray fields) {
		_plugin = std::move(plugin);
		_fields = std::move(fields);
		auto layer = object_ptr<SettingsLayer>(&_layers, Ovygram::I18n::PluginName(_plugin),
			st::settingsPluginDetailsWidth);
		if (_list) {
			layer->setBackCallback([this] {
				QTimer::singleShot(0, this, [this] { showPluginList(); });
			});
		}
		_details = layer.data();
		buildDetails();
		_layers.showSpecialLayer(std::move(layer), anim::type::instant);
	}

	void buildDetails() {
		const auto layout = _details->content();
		layout->clear();
		const auto update = [this] {
			QTimer::singleShot(0, this, [this] {
				if (!_details) {
					return;
				}
				const auto enabled = !_plugin.value(u"enabled"_q).toBool();
				_plugin.insert(u"enabled"_q, enabled);
				_plugin.insert(u"loaded"_q, enabled);
				buildDetails();
			});
		};
		Ovygram::AddPluginDetailsCard(layout, _plugin, false, update);
		auto resetSettings = Fn<void()>();
		if (_plugin.value(u"loaded"_q).toBool() && !_fields.isEmpty()) {
			resetSettings = Ovygram::AddPluginSettings(layout, _fields,
				[this](QJsonValue action, bool) {
					if (_process.state() == QProcess::Running) {
						write({ { u"kind"_q, u"setting"_q }, { u"action_id"_q, action } });
					} else {
						showSampleSettings();
					}
				},
				{
					.save = [this](QString key, QJsonValue value, QString request) {
						if (_process.state() == QProcess::Running) {
							write({ { u"kind"_q, u"save_field"_q }, { u"key"_q, key },
								{ u"value"_q, value }, { u"request"_q, request } });
						}
						return true;
					},
					.reset = [this] {
						if (_process.state() == QProcess::Running) {
							write({ { u"kind"_q, u"reset_settings"_q } });
						} else {
							QTimer::singleShot(0, this, [this] {
								if (!_details) return;
								for (auto i = 0; i < _fields.size(); ++i) {
									auto field = _fields[i].toObject();
									if (!field.contains(u"default"_q)) continue;
									field.insert(u"value"_q, field.value(u"default"_q));
									_fields.replace(i, field);
								}
								buildDetails();
							});
						}
						return true;
					},
					.open = [this](auto build) {
						_layers.showBox(Box(std::move(build)), Ui::LayerOption::KeepOther, anim::type::instant);
					},
					.startOptions = [this](QString key) {
						if (_process.state() != QProcess::Running) return QString();
						const auto request = QString::number(++_settingsOptionSequence);
						write({ { u"kind"_q, u"start_options"_q }, { u"key"_q, key }, { u"request"_q, request } });
						return request;
					},
					.pollOptions = [this](QString, QString request) {
						const auto i = _settingsOptions.find(request);
						if (i == end(_settingsOptions)) return QJsonObject{ { u"loading"_q, true } };
						const auto result = i->second;
						_settingsOptions.erase(i);
						return result;
					},
					.focusField = std::exchange(_settingsFocusField, QString()),
				});
		}
		Ovygram::AddPluginManagement(layout, _plugin,
			[this] { showInstaller(InstallInfo(u"install-update"_q)); },
			[](QString) {}, [] {}, std::move(resetSettings), [this] { showRemoval(); });
		_details->parentResized();
	}

	void showInstaller(QJsonObject info) {
		if (!_details && !_list) {
			auto background = object_ptr<SettingsLayer>(&_layers, Ovygram::Tr(u"Plugins", u"Плагины"),
				st::settingsPluginsLayerWidth + style::ConvertScale(36));
			const auto card = Ovygram::AddPluginCard(background->content());
			Ui::AddSkip(card, style::ConvertScale(12));
			Ovygram::AddPluginHeader(card, Ovygram::Tr(u"Desktop Extensions", u"Расширения рабочего стола"), [] {}, true, false, [] {});
			Ovygram::AddPluginSummary(card, SamplePlugin());
			Ui::AddSkip(background->content(), style::ConvertScale(110));
			_layers.showSpecialLayer(std::move(background), anim::type::instant);
		}
		_layers.showBox(Box([=, this](not_null<Ui::GenericBox*> box) {
			const auto rows = Ovygram::PreparePluginInstallBox(box);
			const auto cancel = Ovygram::SetPluginInstallAction(box, QString(), nullptr);
			box->setFocusCallback([weak = QPointer<Ui::RoundButton>(cancel)] {
				if (weak) weak->setFocus();
			});
			const auto disclosure = box->lifetime().make_state<rpl::variable<bool>>(false);
			Ovygram::AddPluginInstallChoices(box, rows, info, {}, *disclosure,
				[this](QString id, bool separate, QJsonObject) {
					_installChoice = separate ? u"separate"_q : id.isEmpty() ? u"install"_q : id.left(8);
				},
				[=](Ui::RoundButton *button) {
					box->setFocusCallback([weak = QPointer<Ui::RoundButton>(button)] {
						if (weak) weak->setFocus();
					});
				});
		}), Ui::LayerOption::KeepOther, anim::type::instant);
	}

	void showProxies() {
		const auto state = std::make_shared<Ovygram::ProxyViewState>();
		const auto routes = QJsonArray{u"default"_q, u"api"_q, u"files"_q, u"pages"_q, u"mini_apps"_q};
		const auto offer = QJsonObject{ {u"label"_q, Ovygram::Tr(u"Proxy Tunnel", u"Прокси-туннель")}, {u"owner"_q, u"8e88c753"_q},
			{u"token"_q, u"demo"_q}, {u"routes"_q, routes} };
		state->offers.push_back(offer);
		for (const auto &value : routes) {
			state->saved.insert(value.toString(), u"8e88c753"_q);
			state->active.emplace(value.toString(), Ovygram::PluginProxyLabel(offer));
		}
		_layers.showBox(Box([=, this](not_null<Ui::GenericBox*> box) {
			Ovygram::SetupPluginProxyBox(box, std::min(style::ConvertScale(600), width() - style::ConvertScale(32)),
				[=] { return *state; }, [=](const QString &route, const QJsonObject &selected) {
					if (route.isEmpty()) {
						state->saved = QJsonObject();
						state->active.clear();
					} else if (selected.isEmpty()) {
						state->saved.remove(route);
						state->active.erase(route);
					} else {
						state->saved.insert(route, u"8e88c753"_q);
						state->active[route] = Ovygram::PluginProxyLabel(selected);
					}
				});
		}), Ui::LayerOption::KeepOther, anim::type::instant);
	}

	void showSampleSettings() {
		_layers.showBox(Box([](not_null<Ui::GenericBox*> box) {
			box->setTitle(Ovygram::Tr(u"Proxy Tunnel", u"Прокси-туннель"));
			box->addRow(object_ptr<Ui::FlatLabel>(box,
				Ovygram::Tr(u"Sample subscriptions section", u"Тестовый раздел подписок"), st::boxLabel));
			box->addButton(rpl::single(Ovygram::Tr(u"Close", u"Закрыть")), [=] { box->closeBox(); });
		}), Ui::LayerOption::KeepOther, anim::type::instant);
	}

	void showForwardAccounts(bool many) {
		struct SampleChat {
			QString name;
			QString status;
			QString initials;
			QColor color;
			bool saved = false;
		};
		struct SampleAccount {
			uint64 id = 0;
			QString name;
			QString username;
			QString initials;
			QColor color;
			bool isSource = false;
			QStringList folders;
			std::vector<SampleChat> chats;
		};

		auto accounts = std::vector<SampleAccount>{
			{
				.id = 101,
				.name = Ovygram::Tr(u"Alexey", u"Алексей"),
				.username = u"alexey_main"_q,
				.initials = u"A"_q,
				.color = QColor(0x3a, 0x8d, 0xd6),
				.isSource = true,
				.folders = {
					Ovygram::Tr(u"All", u"Все"),
					Ovygram::Tr(u"DMs", u"Лс"),
					Ovygram::Tr(u"Study", u"Учёба"),
					u"Python"_q,
					Ovygram::Tr(u"Channels", u"Каналы"),
				},
				.chats = {
					{
						Ovygram::Tr(u"Saved Messages", u"Избранное"),
						Ovygram::Tr(u"Forward here to save", u"Сохранить на память"),
						u"★"_q,
						QColor(0x4f, 0xa5, 0xe8),
						true,
					},
					{
						u"George Viznyuk"_q,
						Ovygram::Tr(u"last seen recently", u"был(а) недавно"),
						u"GV"_q,
						QColor(0x7c, 0x67, 0xd8),
					},
					{
						u"Obsidian Chat"_q,
						Ovygram::Tr(u"group", u"группа"),
						u"OC"_q,
						QColor(0x4b, 0xa1, 0x5c),
					},
					{
						u"Python Community"_q,
						Ovygram::Tr(u"group", u"группа"),
						u"PC"_q,
						QColor(0xd9, 0x86, 0x3b),
					},
				},
			},
			{
				.id = 202,
				.name = Ovygram::Tr(u"Work", u"Работа"),
				.username = u"alexey_work"_q,
				.initials = u"W"_q,
				.color = QColor(0x49, 0xa8, 0x64),
				.folders = {
					Ovygram::Tr(u"All", u"Все"),
					Ovygram::Tr(u"Team", u"Команда"),
					Ovygram::Tr(u"Clients", u"Клиенты"),
					Ovygram::Tr(u"Alerts", u"Алерты"),
				},
				.chats = {
					{
						Ovygram::Tr(u"Saved Messages", u"Избранное"),
						Ovygram::Tr(u"Forward here to save", u"Сохранить на память"),
						u"★"_q,
						QColor(0x4f, 0xa5, 0xe8),
						true,
					},
					{
						Ovygram::Tr(u"Design Review", u"Дизайн-ревью"),
						Ovygram::Tr(u"group", u"группа"),
						u"DR"_q,
						QColor(0xca, 0x5e, 0x7b),
					},
					{
						Ovygram::Tr(u"Backend Ops", u"Бэкенд Ops"),
						Ovygram::Tr(u"group", u"группа"),
						u"BO"_q,
						QColor(0x3f, 0x9b, 0xb5),
					},
					{
						Ovygram::Tr(u"Elena (PM)", u"Елена (PM)"),
						Ovygram::Tr(u"online", u"в сети"),
						u"EP"_q,
						QColor(0x9b, 0x67, 0xd4),
					},
				},
			},
			{
				.id = 303,
				.name = Ovygram::Tr(u"Channel Admin", u"Админ канала"),
				.username = u"ovy_news"_q,
				.initials = u"CA"_q,
				.color = QColor(0xd9, 0x6b, 0x45),
				.folders = {
					Ovygram::Tr(u"All", u"Все"),
					Ovygram::Tr(u"Drafts", u"Черновики"),
				},
				.chats = {
					{
						Ovygram::Tr(u"Saved Messages", u"Избранное"),
						Ovygram::Tr(u"Forward here to save", u"Сохранить на память"),
						u"★"_q,
						QColor(0x4f, 0xa5, 0xe8),
						true,
					},
					{
						u"Ovygram News"_q,
						Ovygram::Tr(u"channel", u"канал"),
						u"ON"_q,
						QColor(0x3a, 0x8d, 0xd6),
					},
				},
			},
		};
		if (many) {
			accounts.push_back({
				.id = 404,
				.name = u"Dev Test"_q,
				.username = u"dev_sandbox"_q,
				.initials = u"DT"_q,
				.color = QColor(0x8e, 0x5d, 0xc7),
				.folders = { Ovygram::Tr(u"All", u"Все") },
				.chats = accounts[0].chats,
			});
			accounts.push_back({
				.id = 505,
				.name = u"QA Bot"_q,
				.username = u"qa_acc"_q,
				.initials = u"QA"_q,
				.color = QColor(0x3d, 0xa1, 0x92),
				.folders = { Ovygram::Tr(u"All", u"Все") },
				.chats = accounts[1].chats,
			});
			accounts.push_back({
				.id = 606,
				.name = u"Archive"_q,
				.username = u"archive_acc"_q,
				.initials = u"AR"_q,
				.color = QColor(0xc7, 0x7d, 0x3b),
				.folders = { Ovygram::Tr(u"All", u"Все") },
				.chats = accounts[2].chats,
			});
		}

		const auto sharedAccounts = std::make_shared<std::vector<SampleAccount>>(
			std::move(accounts));
		_forwardSelectedAccount = sharedAccounts->front().id;

		_layers.showBox(Box([this, sharedAccounts](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(Ovygram::Tr(u"Forward to...", u"Переслать...")));
			box->setWidth(st::boxWidth);
			box->setMaxHeight(height() - style::ConvertScale(96));

			auto options = std::vector<Ovygram::ForwardAccountOption>();
			for (const auto &acc : *sharedAccounts) {
				const auto color = acc.color;
				const auto initials = acc.initials;
				options.push_back({
					.id = acc.id,
					.name = acc.name,
					.username = acc.username,
					.isSource = acc.isSource,
					.paintAvatar = [=](QPainter &p, int x, int y, int, int size) {
						p.setPen(Qt::NoPen);
						p.setBrush(color);
						p.drawEllipse(x, y, size, size);
						p.setPen(Qt::white);
						auto f = st::semiboldFont->f;
						f.setPixelSize(std::max(10, size * 42 / 100));
						p.setFont(f);
						p.drawText(QRect(x, y, size, size), Qt::AlignCenter, initials);
					},
				});
			}

			const auto contentContainer = box->verticalLayout()->add(
				object_ptr<Ui::VerticalLayout>(box));

			const auto rebuildList = std::make_shared<Fn<void(uint64)>>();
			const auto strip = box->verticalLayout()->insert(
				0,
				object_ptr<Ovygram::ForwardAccountStrip>(
					box,
					std::move(options),
					_forwardSelectedAccount,
					[=, this](uint64 id) {
						_forwardSelectedAccount = id;
						if (*rebuildList) {
							(*rebuildList)(id);
						}
					}));
			(void)strip;

			*rebuildList = [=](uint64 accountId) {
				contentContainer->clear();
				const SampleAccount *selected = &sharedAccounts->front();
				for (const auto &acc : *sharedAccounts) {
					if (acc.id == accountId) {
						selected = &acc;
						break;
					}
				}

				const auto searchRow = contentContainer->add(
					object_ptr<Ui::RpWidget>(contentContainer));
				searchRow->resize(st::boxWidth, style::ConvertScale(40));
				searchRow->paintRequest() | rpl::on_next([=](QRect clip) {
					auto p = QPainter(searchRow);
					p.fillRect(clip, st::boxBg);
					p.setPen(st::windowSubTextFg);
					p.setFont(st::normalFont);
					p.drawText(
						QRect(style::ConvertScale(18), 0, searchRow->width() - style::ConvertScale(36), searchRow->height()),
						Qt::AlignLeft | Qt::AlignVCenter,
						Ovygram::Tr(u"Search", u"Поиск"));
					p.fillRect(0, searchRow->height() - st::lineWidth, searchRow->width(), st::lineWidth, st::shadowFg);
				}, searchRow->lifetime());

				const auto folders = selected->folders;
				const auto tabsRow = contentContainer->add(
					object_ptr<Ui::RpWidget>(contentContainer));
				tabsRow->resize(st::boxWidth, style::ConvertScale(38));
				tabsRow->paintRequest() | rpl::on_next([=](QRect clip) {
					auto p = QPainter(tabsRow);
					p.fillRect(clip, st::boxBg);
					auto x = style::ConvertScale(18);
					const auto gap = style::ConvertScale(16);
					const auto fm = QFontMetrics(st::semiboldFont);
					for (auto i = 0; i < folders.size(); ++i) {
						const auto w = fm.horizontalAdvance(folders[i]);
						p.setFont(st::semiboldFont);
						p.setPen(i == 0 ? st::windowActiveTextFg : st::windowSubTextFg);
						p.drawText(
							QRect(x, 0, w, tabsRow->height() - style::ConvertScale(4)),
							Qt::AlignLeft | Qt::AlignVCenter,
							folders[i]);
						if (i == 0) {
							p.fillRect(
								x,
								tabsRow->height() - style::ConvertScale(3),
								w,
								style::ConvertScale(3),
								st::windowActiveTextFg);
						}
						x += w + gap;
					}
					p.fillRect(0, tabsRow->height() - st::lineWidth, tabsRow->width(), st::lineWidth, st::shadowFg);
				}, tabsRow->lifetime());

				for (const auto &chat : selected->chats) {
					const auto row = contentContainer->add(
						object_ptr<Ui::AbstractButton>(contentContainer));
					row->setAccessibleName(chat.name);
					row->resize(st::boxWidth, style::ConvertScale(56));
					row->setPointerCursor(true);
					row->paintRequest() | rpl::on_next([=](QRect clip) {
						auto p = QPainter(row);
						auto hq = PainterHighQualityEnabler(p);
						p.fillRect(clip, row->isOver() ? st::windowBgOver : st::boxBg);
						const auto av = style::ConvertScale(40);
						const auto ax = style::ConvertScale(16);
						const auto ay = (row->height() - av) / 2;
						p.setPen(Qt::NoPen);
						p.setBrush(chat.color);
						p.drawEllipse(ax, ay, av, av);
						p.setPen(Qt::white);
						auto f = st::semiboldFont->f;
						f.setPixelSize(style::ConvertScale(15));
						p.setFont(f);
						p.drawText(QRect(ax, ay, av, av), Qt::AlignCenter, chat.initials);

						const auto tx = ax + av + style::ConvertScale(12);
						const auto tw = row->width() - tx - style::ConvertScale(16);
						p.setFont(st::semiboldFont);
						p.setPen(st::windowBoldFg);
						p.drawText(
							QRect(tx, ay + style::ConvertScale(2), tw, style::ConvertScale(19)),
							Qt::AlignLeft | Qt::AlignVCenter,
							chat.name);
						p.setFont(st::normalFont);
						p.setPen(st::windowSubTextFg);
						p.drawText(
							QRect(tx, ay + style::ConvertScale(21), tw, style::ConvertScale(17)),
							Qt::AlignLeft | Qt::AlignVCenter,
							chat.status);
					}, row->lifetime());
				}
				contentContainer->resizeToWidth(st::boxWidth);
			};

			(*rebuildList)(_forwardSelectedAccount);
			box->addButton(rpl::single(Ovygram::Tr(u"Cancel", u"Отмена")), [=] {
				box->closeBox();
			});
		}), Ui::LayerOption::KeepOther, anim::type::instant);
	}

	void showRemoval() {
		if (!_details && !_list) {
			showDetails(SamplePlugin(), SampleSettings(false));
		}
		_removalChoice = QString();
		_layers.showBox(Box([this](not_null<Ui::GenericBox*> box) {
			Ovygram::BuildPluginRemovalBox(box, rpl::single(Ovygram::Tr(u"Cancel", u"Отмена")), [this](bool keepData) {
				_removalChoice = keepData ? u"keep"_q : u"delete"_q;
			});
		}), Ui::LayerOption::KeepOther, anim::type::instant);
	}

	void showUpdateChannel(bool withReadyRelease) {
		_updateChannelChoice = std::nullopt;
		auto data = Ovygram::UpdateChannelBoxData{
			.currentChannel = withReadyRelease
				? Ovygram::UpdateChannel::Beta
				: Ovygram::UpdateChannel::Stable,
			.currentVersionLabel = u"0.1.0-7.4.6 (build #4)"_q,
		};
		if (withReadyRelease) {
			data.readyRelease = Ovygram::UpdateRelease{
				.build = 5,
				.ovygramVersion = u"0.1.1-beta.1"_q,
				.telegramVersion = u"7.4.6"_q,
				.telegramVersionNum = 7004006,
				.fileName = u"ovygram-0.1.1-beta.1-7.4.6-win64-release.zip"_q,
				.sha256 = QString(64, 'a'),
				.size = 54'800'000,
				.url = u"https://github.com/Ovygram/Ovygram/releases/download/update-win64/pkg.zip"_q,
				.commit = u"a1b2c3d4e5f6"_q,
				.notes = Ovygram::Tr(
					u"• Added three-channel auto-updates (stable / beta / canary) with Ed25519 signature verification.\n"
					u"• Native update banner in the chat list and channel selector in Advanced settings.\n"
					u"• Safe python/ folder replacement during update without losing account or plugin data.",
					u"• Добавлена система автообновлений с тремя каналами (stable / beta / canary) и проверкой подписи Ed25519.\n"
					u"• Нативная плашка обновления в списке чатов и выбор канала в Продвинутых настройках.\n"
					u"• Безопасная замена папки python/ при обновлении без потери данных аккаунта и плагинов."),
				.sourceChannel = Ovygram::UpdateChannel::Beta,
			};
		}
		_layers.showBox(Box([this, data = std::move(data)](not_null<Ui::GenericBox*> box) mutable {
			Ovygram::BuildUpdateChannelBox(box, std::move(data), [this](Ovygram::UpdateChannel chosen) {
				_updateChannelChoice = chosen;
			});
		}), Ui::LayerOption::KeepOther, anim::type::instant);
	}

	void showDiagnostics() {
		auto layer = object_ptr<SettingsLayer>(&_layers,
			Ovygram::Tr(u"Diagnostics", u"Диагностика"), st::settingsPluginsLayerWidth, false);
		Ovygram::Telemetry::AddDiagnosticsRows(layer->content(), SampleInstallationId, _telemetryEnabled,
			[this](bool enabled) { _telemetryEnabled = enabled; return true; }, [this] {
				_layers.showBox(Box([](not_null<Ui::GenericBox*> box) {
					Ovygram::Telemetry::BuildSupportBox(box, Ovygram::Tr(
						u"Installation ID: %1\nOvygram: 0.1.1 (build 4)\nPlatform: linux-x64\nUpdate channel: stable"_q,
						u"ID установки: %1\nOvygram: 0.1.1 (сборка 4)\nПлатформа: linux-x64\nКанал обновлений: stable"_q
					).arg(SampleInstallationId));
				}), Ui::LayerOption::KeepOther, anim::type::instant);
			});
		Ui::AddSkip(layer->content());
		Ovygram::AddPluginAutoSafeModeToggle(layer->content(), _listAutoSafeMode, [this](bool enabled) {
			_listAutoSafeMode = enabled;
		});
		_layers.showSpecialLayer(std::move(layer), anim::type::instant);
	}

	void startPlugin(const QString &plugin, const QString &menu, const QString &setting,
		const QString &python, const QString &dependencies);
	void handlePlugin(const QJsonObject &command);
	void showPluginSurface(const QJsonObject &command);
	void write(const QJsonObject &event);
	void finishSoon();
	void runPreviewAction(int index);
	void verify();
	void finish();

	struct Surface {
		Ovygram::PluginUiTree tree;
		QPointer<Ui::GenericBox> box;
		std::unique_ptr<Ui::SeparatePanel> panel;
		QString owner;
	};
	const QString _scenario;
	const QString _output;
	const QStringList _actions;
	const bool _check;
	Ui::LayerStackWidget _layers;
	QPointer<SettingsLayer> _details;
	QPointer<SettingsLayer> _list;
	Ui::InputField *_listSearch = nullptr;
	Ui::VerticalLayout *_listRows = nullptr;
	QJsonArray _listPlugins;
	rpl::variable<QString> _listNotice;
	bool _listLaunchBlocked = false;
	bool _listRecovery = false;
	bool _listAutoSafeMode = true;
	QJsonObject _plugin;
	QJsonArray _fields;
	QString _installChoice;
	QString _removalChoice;
	QString _pluginMainMenuAction;
	rpl::variable<QDate> _registration = QDate();
	QPointer<Ovygram::StackedDraftsView> _draftRows;
	QPointer<Ui::InputField> _primaryDraft;
	QPointer<Ui::IconButton> _primaryDraftSend;
	quint64 _nextDraft = 1;
	base::unique_qptr<Ui::PopupMenu> _messageMenu;
	std::map<QString, QPointer<Ui::Menu::ItemBase>> _messageInfo;
	std::map<QString, QJsonObject> _settingsOptions;
	int _settingsOptionSequence = 0;
	QString _settingsFocusField;
	QStringList _messageMenuActivations;
	base::unique_qptr<Ui::RpWidget> _hiddenPreviewPage;
	std::array<bool, 2> _hiddenPreview = { true, true };
	rpl::variable<bool> _keywordAlerts = true;
	rpl::variable<QJsonObject> _keywordRules;
	std::array<rpl::variable<bool>, int(Ovygram::ExtraFeature::Count)> _featureValues;
	rpl::variable<Ovygram::ForwardedDateOptions> _forwardedDateOptions;
	std::optional<Ovygram::UpdateChannel> _updateChannelChoice;
	uint64 _forwardSelectedAccount = 0;
	bool _telemetryEnabled = true;
	QProcess _process;
	std::map<QString, std::unique_ptr<Surface>> _surfaces;
	QPointer<QWidget> _captureWindow;
	bool _updating = false;
	bool _finishQueued = false;
	bool _exiting = false;
};

QString DraftChatReplyText() {
	return Ovygram::Tr(
		u"Who can make the reading list? Please include the books we picked on Saturday.",
		u"Кто сможет собрать список книг? Добавьте, пожалуйста, книги, которые мы выбрали в субботу.");
}

void PaintDraftChat(QPainter &p, const QRect &screen, const QRect &chat, int composerTop) {
	using Ovygram::Tr;
	const auto px = [](int value) { return style::ConvertScale(value); };
	p.setRenderHint(QPainter::Antialiasing);
	const auto top = px(38);
	const auto header = px(58);
	p.fillRect(screen, st::dialogsBg->c);
	p.fillRect(0, 0, screen.width(), top, st::windowBg->c);
	p.setPen(st::windowBoldFg->c);
	p.setFont(st::semiboldFont->f);
	p.drawText(QRect(px(17), 0, screen.width() - px(34), top),
		Qt::AlignVCenter | Qt::AlignLeft, u"Ovygram"_q);
	if (chat.left()) {
		const auto search = QRect(px(12), top + px(11), chat.left() - px(24), px(34));
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(search, px(14), px(14));
		p.setPen(st::windowSubTextFg->c);
		p.setFont(st::normalFont->f);
		p.drawText(search.adjusted(px(12), 0, 0, 0), Qt::AlignVCenter,
			Tr(u"Search", u"Поиск"));
		const auto rows = std::array{
			Tr(u"Book club", u"Книжный клуб"), Tr(u"Dasha", u"Даша"),
			Tr(u"Studio", u"Студия"), Tr(u"Mark", u"Марк"),
			Tr(u"City at night", u"Вечерний город"), Tr(u"Saved Messages", u"Избранное"),
		};
		const auto descriptions = std::array{
			Tr(u"Anton: I’ll be there on time", u"Антон: Я буду к началу"),
			Tr(u"See you tomorrow!", u"Тогда до завтра!"),
			Tr(u"Mila: I’ve updated the cover", u"Мила: Обновила обложку"),
			Tr(u"Photo", u"Фото"), Tr(u"An exhibition by the river", u"Выставка на набережной"),
			Tr(u"Weekend list", u"Список на выходные"),
		};
		for (auto i = 0; i != int(rows.size()); ++i) {
			const auto y = search.bottom() + px(8 + 56 * i);
			if (i == 0) p.fillRect(0, y, chat.left(), px(56), st::dialogsBgActive->c);
			const auto avatar = QRect(px(12), y + px(10), px(36), px(36));
			p.setPen(Qt::NoPen);
			p.setBrush(i % 2 ? st::dialogsBgOver->c : st::windowBgActive->c);
			p.drawEllipse(avatar);
			p.setPen((i % 2 ? st::windowFg : st::windowFgActive)->c);
			p.drawText(avatar, Qt::AlignCenter, rows[i].left(1));
			p.setPen((i == 0 ? st::dialogsNameFgActive : st::dialogsNameFg)->c);
			p.setFont(st::semiboldFont->f);
			p.drawText(px(58), y + px(22), rows[i]);
			p.setPen((i == 0 ? st::dialogsTextFgActive : st::dialogsTextFg)->c);
			p.setFont(st::normalFont->f);
			p.drawText(px(58), y + px(40), st::normalFont->elided(descriptions[i], chat.left() - px(67)));
		}
	}
	const auto chatArea = chat.adjusted(0, top + header, 0, 0);
	auto tint = st::windowBgActive->c;
	tint.setAlphaF(0.15);
	auto transparent = tint;
	transparent.setAlpha(0);
	auto gradient = QLinearGradient(chatArea.topRight(), chatArea.bottomLeft());
	gradient.setColorAt(0., transparent);
	gradient.setColorAt(1., tint);
	p.fillRect(chatArea, st::windowBg->c);
	p.fillRect(chatArea, gradient);
	p.fillRect(chat.left(), top, chat.width(), header, st::dialogsBg->c);
	p.setPen(Qt::NoPen);
	p.setBrush(st::windowBgActive->c);
	const auto picture = QRect(chat.left() + px(14), top + px(10), px(38), px(38));
	p.drawEllipse(picture);
	p.setPen(st::windowFgActive->c);
	p.drawText(picture, Qt::AlignCenter, Tr(u"BC", u"КК"));
	p.setPen(st::windowBoldFg->c);
	p.setFont(st::semiboldFont->f);
	p.drawText(chat.left() + px(64), top + px(25), Tr(u"Book club", u"Книжный клуб"));
	p.setFont(st::normalFont->f);
	p.setPen(st::windowSubTextFg->c);
	p.drawText(chat.left() + px(64), top + px(43), Tr(u"8 members", u"8 участников"));
	st::menuIconSearch.paint(p, chat.right() - px(43), top + px(18), screen.width());

	struct Message {
		QString name;
		QString text;
		QString time;
		bool outgoing = false;
	};
	const auto messages = std::array{
		Message{ Tr(u"Lena", u"Лена"), Tr(u"See you at the café by the park on Saturday at 4?", u"Встречаемся в субботу в 16:00 в кофейне у парка?"), u"18:36"_q },
		Message{ {}, Tr(u"Yes, I booked a table by the window.", u"Да, я забронировала стол у окна."), u"18:38"_q, true },
		Message{ Tr(u"Lena", u"Лена"), DraftChatReplyText(), u"18:41"_q },
		Message{ Tr(u"Anton", u"Антон"), Tr(u"I’ll be there on time and bring my book.", u"Я буду к началу и принесу свою книгу."), u"18:44"_q },
	};
	const auto side = Ovygram::StackedDraftsSideInset(chat.width());
	auto y = composerTop - px(16);
	for (auto i = int(messages.size()); i > 0; --i) {
		const auto &message = messages[i - 1];
		const auto width = std::min(std::max(px(100), chat.width() - 2 * side),
			st::normalFont->width(message.text) + px(24));
		const auto height = px(message.outgoing ? 44 : 59);
		y -= height;
		if (y < chatArea.top()) break;
		const auto x = message.outgoing ? chat.right() - side - width + 1 : chat.left() + side;
		const auto bubble = QRect(x, y, width, height);
		p.setPen(Qt::NoPen);
		p.setBrush((message.outgoing ? st::msgOutBg : st::msgInBg)->c);
		p.drawRoundedRect(bubble, px(12), px(12));
		if (!message.outgoing) {
			p.setFont(st::semiboldFont->f);
			p.setPen(st::windowActiveTextFg->c);
			p.drawText(x + px(12), y + px(17), message.name);
		}
		p.setFont(st::normalFont->f);
		p.setPen((message.outgoing ? st::historyTextOutFg : st::historyTextInFg)->c);
		p.drawText(x + px(12), y + px(message.outgoing ? 18 : 34),
			st::normalFont->elided(message.text, width - px(24)));
		p.setPen((message.outgoing ? st::msgOutDateFg : st::msgInDateFg)->c);
		p.drawText(bubble.adjusted(0, 0, -px(11), -px(4)),
			Qt::AlignBottom | Qt::AlignRight, message.time);
		y -= px(8);
	}
}

void Preview::showFeatureMenu() {
	auto layer = object_ptr<SettingsLayer>(&_layers,
		Ovygram::Tr(u"Extra features", u"Дополнительные функции"), 520, false);
	const auto layout = layer->content();
	Ovygram::BuildFeatureMenu(
		layout,
		_featureValues[int(Ovygram::ExtraFeature::ShowSettingsCategories)].current(),
		[this](Ovygram::FeaturePage page) {
			QTimer::singleShot(0, this, [=, this] { showFeaturePage(page); });
		},
		[=, this](Ovygram::FeaturePage page) { fillFeaturePage(layout, page); });
	_layers.showSpecialLayer(std::move(layer), anim::type::instant);
}

void Preview::showFeaturePage(Ovygram::FeaturePage page) {
	auto layer = object_ptr<SettingsLayer>(&_layers, Ovygram::FeaturePageTitle(page), 520);
	layer->setBackCallback([this] {
		QTimer::singleShot(0, this, [this] { showFeatureMenu(); });
	});
	fillFeaturePage(layer->content(), page);
	_layers.showSpecialLayer(std::move(layer), anim::type::instant);
}

void Preview::fillFeaturePage(
		not_null<Ui::VerticalLayout*> layout,
		Ovygram::FeaturePage page) {
	Ovygram::BuildExtraFeatures(
		page, layout,
		_featureValues[int(Ovygram::ExtraFeature::ShowSettingsCategories)].current(),
		_scenario != u"extra-features-linux"_q,
		[this](Ovygram::ExtraFeature feature) {
			return _featureValues[int(feature)].value();
		},
		[this](Ovygram::ExtraFeature feature, bool enabled) {
			_featureValues[int(feature)] = enabled;
			if (feature == Ovygram::ExtraFeature::ShowSettingsCategories) {
				QTimer::singleShot(0, this, [this] { showFeatureMenu(); });
			}
		},
		[this](auto build) {
			_layers.showBox(Box(std::move(build)),
				Ui::LayerOption::KeepOther, anim::type::instant);
		},
		[this] {
			return _forwardedDateOptions.value();
		},
		[this](Ovygram::ForwardedDateOptions options) {
			_forwardedDateOptions = options;
		},
		[=, this] {
			Ovygram::Keywords::BuildPage(
				layout,
				_keywordAlerts.value(),
				[this](bool enabled) { _keywordAlerts = enabled; },
				_keywordRules.value(),
				[this](QString id, QJsonObject rule) {
					_layers.showBox(Box([=, this](not_null<Ui::GenericBox*> box) {
						const auto save = [=, this](QJsonObject updated) {
							auto rules = _keywordRules.current();
							if (updated.isEmpty()) {
								rules.remove(id);
							} else {
								rules.insert(id.isEmpty() ? QUuid::createUuid().toString() : id, updated);
							}
							_keywordRules = rules;
						};
						auto remove = Fn<void()>();
						if (!id.isEmpty()) {
							remove = [=] { save({}); };
						}
						Ovygram::Keywords::Editor(box, rule, save, remove);
					}), Ui::LayerOption::KeepOther, anim::type::instant);
				},
				[this](QString id, bool enabled) {
					auto rules = _keywordRules.current();
					auto rule = rules.value(id).toObject();
					rule.insert("enabled", enabled);
					rules.insert(id, rule);
					_keywordRules = rules;
				});
		});
}

void Preview::showStackedDrafts() {
	using Ovygram::Tr;
	const auto raw = Ui::CreateChild<Ui::RpWidget>(this);
	const auto sample = Tr(u"I’ll put the reading list together.", u"Я соберу список книг к пятнице.");
	const auto reply = Ovygram::DraftReplyPreview{
		.name = Tr(u"Lena", u"Лена"),
		.text = DraftChatReplyText(),
	};
	_draftRows = Ui::CreateChild<Ovygram::StackedDraftsView>(raw,
		Ovygram::StackedDraftsView::Style{
			.field = &st::ovygramDraftPreviewField,
			.close = &st::boxTitleClose,
			.createSend = [](QWidget *parent) {
				return Ui::CreateChild<Ui::IconButton>(parent, st::ovygramDraftPreviewSend);
			},
			.sendPadding = style::ConvertScale(8),
		}, Ovygram::StackedDraftsView::Actions{
			.changed = [](quint64, const TextWithTags &) {},
			.send = [this](quint64 id) { _draftRows->remove(id); },
			.discard = [this](quint64 id) { _draftRows->remove(id); },
			.clearReply = [this](quint64 id) { _draftRows->setReply(id, {}); },
		});
	_draftRows->setHeightLimit(style::ConvertScale(290));
	_draftRows->add(_nextDraft++, { Tr(u"I’ll bring a spare copy.", u"Я принесу запасной экземпляр.") }, {}, anim::type::instant);
	const auto row = Ui::CreateChild<Ui::RpWidget>(raw);
	row->paintOn([=](QPainter &p) {
		p.fillRect(row->rect(), st::historyComposeAreaBg->c);
		st::ovygramDraftPreviewAttach.paint(p, style::ConvertScale(12),
			(row->height() - st::ovygramDraftPreviewAttach.height()) / 2, row->width());
		st::menuIconEmoji.paint(p, row->width() - style::ConvertScale(74),
			(row->height() - st::menuIconEmoji.height()) / 2, row->width());
	});
	_primaryDraft = Ui::CreateChild<Ui::InputField>(row,
		st::ovygramDraftPreviewField, rpl::single(Tr(u"Write a message…", u"Написать сообщение…")), sample);
	_primaryDraftSend = Ui::CreateChild<Ui::IconButton>(row, st::ovygramDraftPreviewSend);
	row->widthValue() | rpl::on_next([this](int width) {
		_primaryDraft->resizeToWidth(std::max(1, width - style::ConvertScale(130)));
		_primaryDraft->moveToLeft(style::ConvertScale(42), style::ConvertScale(7), width);
		_primaryDraftSend->moveToRight(style::ConvertScale(5), style::ConvertScale(5), width);
	}, row->lifetime());
	const auto popup = row->lifetime().make_state<base::unique_qptr<Ui::PopupMenu>>();
	base::install_event_filter(_primaryDraftSend.data(), [=, this](not_null<QEvent*> event) {
		if (event->type() != QEvent::ContextMenu || !_primaryDraft->hasText()) {
			return base::EventFilterResult::Continue;
		}
		*popup = base::make_unique_q<Ui::PopupMenu>(_primaryDraftSend.data(), st::popupMenuWithIcons);
		Ovygram::AddStackedDraftMenuItem(popup->get(), [=, this] {
			_draftRows->add(_nextDraft++, _primaryDraft->getTextWithTags(), reply, anim::type::normal);
			_primaryDraft->setTextWithTags({});
		});
		(*popup)->addAction(Tr(u"Send without sound", u"Отправить без звука"), [] {}, &st::menuIconMute);
		(*popup)->addAction(Tr(u"Schedule message", u"Отложенная отправка"), [] {}, &st::menuIconSchedule);
		(*popup)->popup(static_cast<QContextMenuEvent*>(event.get())->globalPos());
		return base::EventFilterResult::Cancel;
	});
	const auto chatRect = [=] {
		const auto sidebar = raw->width() >= style::ConvertScale(620)
			? std::clamp(raw->width() / 3, style::ConvertScale(185), style::ConvertScale(285)) : 0;
		return raw->rect().adjusted(sidebar, 0, 0, 0);
	};
	const auto position = [=, this] {
		const auto chat = chatRect();
		const auto inset = Ovygram::StackedDraftsSideInset(chat.width());
		const auto height = style::ConvertScale(50);
		row->setGeometry(chat.left(), raw->height() - height, chat.width(), height);
		_draftRows->resizeToWidth(std::max(1, chat.width() - 2 * inset));
		_draftRows->move(chat.left() + inset, row->y() - _draftRows->height());
		raw->update();
	};
	raw->paintOn([=, this](QPainter &p) {
		PaintDraftChat(p, raw->rect(), chatRect(), _draftRows->height() ? _draftRows->y() : row->y());
	});
	sizeValue() | rpl::on_next([=](QSize size) {
		raw->resize(size);
		position();
	}, raw->lifetime());
	_draftRows->heightValue() | rpl::skip(1) | rpl::on_next([=] {
		Ui::PostponeCall(raw, position);
	}, raw->lifetime());
	raw->show();
	if (_scenario == u"stacked-drafts-menu"_q) {
		Ui::PostponeCall(raw, [this] { _captureWindow = openDraftSendMenu(); });
	}
}

Ui::PopupMenu *Preview::openDraftSendMenu() {
	const auto pos = _primaryDraftSend->rect().center();
	auto event = QContextMenuEvent(QContextMenuEvent::Mouse, pos, _primaryDraftSend->mapToGlobal(pos));
	QApplication::sendEvent(_primaryDraftSend, &event);
	return dynamic_cast<Ui::PopupMenu*>(QApplication::activePopupWidget());
}

void Preview::verifyStackedDrafts() {
	const auto initial = _draftRows->height();
	const auto id = _nextDraft;
	const auto text = _primaryDraft->getTextWithTags();
	const auto primary = _primaryDraft->parentWidget();
	Check(primary->width() > _draftRows->width()
		&& primary->geometry().bottom() == primary->parentWidget()->rect().bottom(),
		"The primary composer should extend to the chat edges.");
	const auto popup = openDraftSendMenu();
	Check(popup && !popup->items().empty()
		&& popup->items().front()->text() == Ovygram::Tr(u"Add draft", u"Добавить черновик"),
		"The send menu is missing Add draft.");
	QTest::keyClick(popup, Qt::Key_Down);
	QTest::keyClick(popup, Qt::Key_Return);
	QApplication::processEvents();
	Check(_primaryDraft->getTextWithTags().empty(), "The primary composer retained its draft.");
	const auto moved = _draftRows->field(id);
	Check(moved && moved->getTextWithTags() == text, "The moved draft lost text.");
	const auto growing = _draftRows->height();
	QTest::qWait(55);
	const auto middle = _draftRows->height();
	QTest::qWait(300);
	const auto expanded = _draftRows->height();
	Check(initial <= growing && growing < middle && middle < expanded,
		"The composer did not grow through intermediate heights.");
	const auto first = _draftRows->field(id - 1)->parentWidget();
	const auto second = moved->parentWidget();
	const auto gap = [this](QWidget *upper, QWidget *lower) {
		return lower->mapTo(this, QPoint()).y() - upper->mapTo(this, QPoint(0, upper->height())).y();
	};
	Check(gap(first, second) >= style::ConvertScale(8)
		&& gap(second, _primaryDraft->parentWidget()) >= style::ConvertScale(8),
		"The draft panels are touching.");
	const auto reply = DraftChatReplyText();
	const auto quote = ByName(second, reply);
	Check(quote && quote->geometry().bottom() < moved->y(),
		"The complete reply text does not fit above the draft field.");
	const auto font = st::ovygramDraftReplyText.style.font;
	Check(font->width(reply) <= quote->width() || quote->height() > font->height,
		"The reply does not wrap when it is wider than the panel.");
	const auto edited = Ovygram::Tr(u"I’ll update the list.", u"Я обновлю список.");
	moved->setTextWithTags({ edited });
	Check(moved->getTextWithTags().text == edited && !_primaryDraft->hasText(),
		"Editing the extra draft changed the primary composer.");
	_primaryDraft->setTextWithTags({ u"Keep this"_q });
	const auto send = ByName(moved->parentWidget(), Ovygram::Tr(u"Send draft", u"Отправить черновик"));
	Check(send, "The moved draft has no send button.");
	QTest::mouseClick(send, Qt::LeftButton);
	Check(!_draftRows->field(id), "The submitted draft is still active.");
	QTest::qWait(55);
	const auto shrinking = _draftRows->height();
	QTest::qWait(300);
	Check(initial < shrinking && shrinking < expanded && _draftRows->height() == initial,
		"The submitted draft did not shrink through intermediate heights.");
	Check(_primaryDraft->getTextWithTags().text == u"Keep this"_q, "Sending cleared the primary composer.");
	const auto extra = _nextDraft++;
	_draftRows->add(extra, text, {}, anim::type::instant);
	const auto discard = ByName(_draftRows->field(extra)->parentWidget(),
		Ovygram::Tr(u"Delete draft", u"Удалить черновик"));
	Check(discard, "The extra draft has no delete button.");
	QTest::mouseClick(discard, Qt::LeftButton);
	QTest::qWait(300);
	Check(!_draftRows->field(extra) && _draftRows->height() == initial,
		"Deleting the extra draft removed another row or left a gap.");
	_draftRows->add(_nextDraft++, text, { Ovygram::Tr(u"Lena", u"Лена"), reply }, anim::type::instant);
	_primaryDraft->setTextWithTags({});
}

constexpr auto kPreviewProfileId = 8'762'000'000ULL;

void Preview::showProfileInfo() {
	using Kind = Ovygram::ProfilePeerKind;
	const auto user = _scenario == u"profile-info-user"_q || _scenario == u"profile-info-member"_q;
	const auto group = _scenario == u"profile-info-group"_q;
	const auto title = user
		? Ovygram::Tr(u"Anna Petrova", u"Анна Петрова")
		: group
		? Ovygram::Tr(u"Book club", u"Книжный клуб")
		: Ovygram::Tr(u"City news", u"Новости города");
	auto layer = object_ptr<SettingsLayer>(
		&_layers, title, st::boxWideWidth, false);
	const auto layout = layer->content();
	if (user) {
		auto phone = Info::Profile::CreateTextWithLabel(
			layout,
			rpl::single(TextWithEntities{ Ovygram::Tr(u"Phone", u"Телефон") }),
			rpl::single(TextWithEntities{ u"+1 202-555-0148"_q }),
			st::infoLabel,
			st::infoLabeledOneLine,
			st::infoProfileLabeledPadding);
		layout->add(std::move(phone.wrap));
	}
	if (_scenario == u"profile-info-member"_q || _scenario == u"profile-info-channel"_q) {
		auto text = TextWithEntities{ Ovygram::Tr(u"About this profile", u"Описание профиля") };
		Ovygram::AppendJoinDate(text,
			(_scenario == u"profile-info-member"_q)
				? Ovygram::Tr(u"Joined the group", u"Дата вступления в группу")
				: Ovygram::Tr(u"You joined", u"Вы вступили"),
			1761852000);
		auto about = Info::Profile::CreateTextWithLabel(
			layout, rpl::single(TextWithEntities()), rpl::single(std::move(text)),
			st::infoLabel, st::infoLabeled, st::infoProfileLabeledPadding);
		layout->add(std::move(about.wrap));
	}
	for (auto &row : Ovygram::MakeProfileInfo(
			layout,
			user ? Kind::User : group ? Kind::Group : Kind::Channel,
			QString::number(kPreviewProfileId),
			user
				? Ovygram::ProfileRegistrationValue(kPreviewProfileId, _registration.value())
				: rpl::producer<QString>())) {
		layout->add(std::move(row));
	}
	_layers.showSpecialLayer(std::move(layer), anim::type::instant);
}

void Preview::showHiddenMessagesPreview(bool original) {
	using Ovygram::Tr;
	_hiddenPreviewPage = base::make_unique_q<Ui::RpWidget>(this);
	const auto page = _hiddenPreviewPage.get();
	const auto bar = Ui::CreateChild<Ui::RpWidget>(page);
	bar->paintRequest() | rpl::on_next([=] {
		QPainter(bar).fillRect(bar->rect(), st::topBarBg);
	}, bar->lifetime());
	const auto titleText = original
		? Tr(u"Book club", u"Книжный клуб")
		: Ovygram::HiddenMessagesTitle();
	const auto title = Ui::CreateChild<Ui::FlatLabel>(bar, titleText, st::boxTitle);
	title->setAccessibleName(titleText);
	const auto back = Ui::CreateChild<Ui::IconButton>(bar, st::separatePanelBack);
	back->setAccessibleName(Tr(u"Back", u"Назад"));
	back->setClickedCallback([=, this] {
		QTimer::singleShot(0, this, [=, this] { showHiddenMessagesPreview(!original); });
	});
	const auto scroll = Ui::CreateChild<Ui::ScrollArea>(page, st::boxScroll);
	const auto layout = scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(scroll));
	const auto messages = QStringList{
		Tr(u"I’ve sent the reading list.", u"Я отправила список книг."),
		Tr(u"Let’s meet at seven.", u"Давайте встретимся в семь."),
	};
	const auto addBubble = [&](QString text, QString time, bool outgoing, int index) {
		const auto bubble = layout->add(object_ptr<Ui::RpWidget>(layout),
			style::margins(0, 0, 0, 0));
		bubble->resize(100, style::ConvertScale(66));
		bubble->setAccessibleName(text);
		if (!original && index >= 0) {
			bubble->setContextMenuPolicy(Qt::CustomContextMenu);
			connect(bubble, &QWidget::customContextMenuRequested, bubble,
				[=, this](QPoint point) {
					openHiddenMessagePreviewMenu(index, bubble->mapToGlobal(point));
				});
		}
		bubble->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(bubble);
			const auto scale = [](int px) { return style::ConvertScale(px); };
			p.fillRect(bubble->rect(), st::dialogsBg);
			p.setRenderHint(QPainter::Antialiasing);
			p.setFont(st::normalFont->f);
			const auto textWidth = p.fontMetrics().horizontalAdvance(text);
			const auto w = std::min(bubble->width() - scale(32), textWidth + scale(46));
			const auto x = outgoing ? bubble->width() - w - scale(16) : scale(16);
			const auto rect = QRect(x, scale(8), w, scale(50));
			p.setPen(Qt::NoPen);
			p.setBrush(outgoing ? st::msgOutBg->c : st::msgInBg->c);
			p.drawRoundedRect(rect, scale(11), scale(11));
			p.setPen(st::windowFg);
			p.drawText(rect.adjusted(scale(13), scale(6), -scale(12), -scale(18)),
				Qt::AlignLeft | Qt::AlignVCenter, text);
			p.setFont(st::msgDateFont->f);
			p.setPen(st::windowSubTextFg);
			p.drawText(rect.adjusted(0, 0, -scale(10), -scale(5)),
				Qt::AlignRight | Qt::AlignBottom, time);
		}, bubble->lifetime());
	};
	if (original) {
		addBubble(Tr(u"Thanks for organizing.", u"Спасибо за организацию."), u"18:30"_q, false, -1);
	}
	for (auto i = 0; i != messages.size(); ++i) {
		if (_hiddenPreview[i] != original) {
			addBubble(messages[i], i ? u"18:42"_q : u"18:36"_q, i == 1, i);
		}
	}
	if (original) {
		addBubble(Tr(u"See you soon!", u"До встречи!"), u"18:50"_q, true, -1);
	} else if (!_hiddenPreview[0] && !_hiddenPreview[1]) {
		layout->add(object_ptr<Ui::FlatLabel>(layout,
			Tr(u"No hidden messages", u"Нет скрытых сообщений"), st::boxLabel));
	}
	const auto showAll = original ? nullptr : Ui::CreateChild<Ui::FlatButton>(
		page, Ovygram::ShowAllHiddenMessagesText(), st::historyComposeButton);
	if (showAll) {
		showAll->setAccessibleName(Ovygram::ShowAllHiddenMessagesText());
		showAll->setDisabled(!_hiddenPreview[0] && !_hiddenPreview[1]);
		showAll->setClickedCallback([this] {
			_hiddenPreview.fill(false);
			QTimer::singleShot(0, this, [this] { showHiddenMessagesPreview(true); });
		});
	}
	sizeValue() | rpl::on_next([=](QSize size) {
		page->resize(size);
		bar->resize(size.width(), st::topBarHeight);
		back->moveToLeft(0, (bar->height() - back->height()) / 2, bar->width());
		title->resizeToWidth(std::max(1, bar->width() - back->width()));
		title->moveToLeft(back->width(), (bar->height() - title->height()) / 2, bar->width());
		layout->resizeToWidth(size.width());
		const auto footer = showAll ? showAll->height() : 0;
		const auto bottom = size.height() - footer;
		const auto top = std::max(bar->height(), bottom - layout->height());
		scroll->setGeometry(0, top, size.width(), std::max(0, bottom - top));
		if (showAll) {
			showAll->resizeToWidth(size.width());
			showAll->move(0, bottom);
		}
	}, page->lifetime());
	page->show();
}

void Preview::openHiddenMessagePreviewMenu(int index, QPoint position) {
	_messageMenu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	_messageMenu->deleteOnHide(false);
	Ovygram::AddHiddenMessageActions(_messageMenu.get(), [=, this] {
		_hiddenPreview[index] = false;
		QTimer::singleShot(0, this, [this] { showHiddenMessagesPreview(); });
	}, [this] {
		QTimer::singleShot(0, this, [this] { showHiddenMessagesPreview(true); });
	});
	_messageMenu->popup(position);
}

void Preview::showMessageInfoMenu() {
	_messageMenu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	_messageMenu->deleteOnHide(false);
	_messageMenu->addAction(Ovygram::Tr(u"Reply", u"Ответить"), [] {}, &st::menuIconReply);
	_messageMenu->addAction(Ovygram::Tr(u"Edit", u"Изменить"), [] {}, &st::menuIconEdit);
	_messageMenu->addAction(Ovygram::Tr(u"Pin", u"Закрепить"), [] {}, &st::menuIconPin);
	if (_scenario != u"message-info-protected"_q) {
		_messageMenu->addAction(Ovygram::Tr(u"Copy text", u"Копировать текст"), [] {}, &st::menuIconCopy);
		_messageMenu->addAction(Ovygram::Tr(u"Send to Saved Messages", u"Отправить в Избранное"), [] {}, &st::menuIconSavedMessages);
		_messageMenu->addAction(Ovygram::Tr(u"Forward", u"Переслать"), [] {}, &st::menuIconForward);
	}
	_messageMenu->addAction(Ovygram::Tr(u"Delete", u"Удалить"), [this] {
		_messageMenuActivations.push_back(u"delete"_q);
	}, &st::menuIconDelete);
	Ovygram::AddLocalHideMenuItem(_messageMenu.get(), [this] {
		_messageMenuActivations.push_back(u"hide_locally"_q);
	});
	_messageMenu->addAction(Ovygram::Tr(u"Select", u"Выделить"), [] {}, &st::menuIconSelect);
	Ovygram::AddMessageInfoMenuItem(_messageMenu.get(), [this] {
		const auto allowed = _scenario != u"message-info-protected"_q;
		auto info = Ovygram::MessageInfo{
			.rows = {
				{ Ovygram::Tr(u"Message ID", u"ID сообщения"), u"1842"_q },
				{ Ovygram::Tr(u"Chat", u"Чат"), Ovygram::Tr(u"Book club", u"Книжный клуб") },
				{ Ovygram::Tr(u"Chat ID", u"ID чата"), u"2510567320"_q },
				{ Ovygram::Tr(u"Sender", u"Отправитель"), Ovygram::Tr(u"Anna Petrova", u"Анна Петрова") },
				{ Ovygram::Tr(u"Sender ID", u"ID отправителя"), u"7201594321"_q },
				{ Ovygram::Tr(u"Sent", u"Отправлено"), u"2026-11-26 18:42:07 UTC"_q },
				{ Ovygram::Tr(u"Edited", u"Изменено"), u"2026-11-26 18:44:21 UTC"_q },
				{ Ovygram::Tr(u"Reply to message ID", u"ID сообщения в ответе"), u"1837"_q },
				{ Ovygram::Tr(u"Reactions", u"Реакции"), u"5"_q },
			},
			.text = allowed ? Ovygram::Tr(
				u"We’re meeting upstairs on Saturday at 16:00. Bring a book you’d like to recommend to the group.",
				u"Встречаемся в субботу в 16:00 на втором этаже. Принесите книгу, которую хотели бы порекомендовать участникам клуба.") : QString(),
			.allowCopy = allowed,
		};
		const auto voice = (_scenario == u"message-info-voice"_q);
		const auto video = (_scenario == u"message-info-video"_q);
		if (voice || video) {
			info.text.clear();
			info.rows.emplace_back(Ovygram::Tr(u"Media", u"Медиа"), voice
				? Ovygram::Tr(u"Voice message", u"Голосовое сообщение")
				: Ovygram::Tr(u"Video message", u"Видеосообщение"));
		}
		if (video) {
			info.mediaDate = rpl::single(std::pair(
				Ovygram::Tr(u"Media date", u"Дата медиа"),
				Ovygram::Tr(u"Reading the file…", u"Читаем файл…")
			)) | rpl::then(rpl::single(std::pair(
				Ovygram::Tr(u"Recording date", u"Дата записи"),
				u"2026-11-26 18:40:12 +02:00"_q)));
		}
		_layers.showBox(Box(Ovygram::BuildMessageInfoBox, std::move(info)),
			Ui::LayerOption::KeepOther, anim::type::instant);
	});
	_captureWindow = _messageMenu.get();
	_messageMenu->popup(mapToGlobal(QPoint(width() / 3, height() / 4)));
}

void Preview::showInlinePoll() {
	const auto px = [](int value) { return style::ConvertScale(value); };
	const auto chat = Ui::CreateChild<Ui::RpWidget>(this);
	chat->resize(px(384), px(190));
	chat->paintOn([=](QPainter &p) {
		p.fillRect(chat->rect(), st::dialogsBg->c);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(st::msgInBg->c);
		p.drawRoundedRect(chat->rect().adjusted(px(16), px(16), -px(48), -px(16)),
			px(12), px(12));
	});
	const auto title = Ui::CreateChild<Ui::FlatLabel>(chat,
		Ovygram::Tr(u"When should we meet?", u"Когда встречаемся?"), st::boxTitle);
	title->move(px(30), px(29));
	const auto subtitle = Ui::CreateChild<Ui::FlatLabel>(chat,
		Ovygram::Tr(u"Anonymous poll", u"Анонимный опрос"), st::defaultSubTextLabel);
	subtitle->move(px(30), px(54));
	const auto first = Ovygram::Tr(u"Friday", u"Пятница");
	const auto second = Ovygram::Tr(u"Saturday", u"Суббота");
	const auto showResults = (_scenario == u"inline-poll-results"_q);
	const auto add = [&](const QString &text, int top, int percent, const QString &votes) {
		const auto answer = Ui::CreateChild<Ui::Checkbox>(chat, text);
		answer->resizeToWidth(px(205));
		answer->move(px(30), px(top));
		if (showResults) {
			const auto value = Ui::CreateChild<Ui::FlatLabel>(chat,
				Ovygram::FormatInlinePollVotes(percent, votes), st::defaultSubTextLabel);
			value->moveToRight(
				px(62), px(top) + (answer->height() - value->height()) / 2, chat->width());
		}
	};
	add(first, 80, 25, u"2"_q);
	add(second, 115, 75, u"6"_q);
	chat->show();
	_captureWindow = chat;
}

void Preview::showPluginMessageMenu(const QJsonObject &sample) {
	_messageMenu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	_messageMenu->deleteOnHide(false);
	Ovygram::AddNamedPopupMenuAction(_messageMenu.get(), u"reply"_q,
		Ovygram::Tr(u"Reply", u"Ответить"), [this] {
			_messageMenuActivations.push_back(u"native_reply"_q);
		}, &st::menuIconReply);
	if (!sample.value(u"context"_q).toObject().value(u"copy_protected"_q).toBool()) {
		Ovygram::AddNamedPopupMenuAction(_messageMenu.get(), u"copy_text"_q,
			Ovygram::Tr(u"Copy Text", u"Копировать текст"), [this] {
				_messageMenuActivations.push_back(u"native_copy"_q);
			}, &st::menuIconCopy);
	}
	_messageMenu->addSeparator();
	Ovygram::AddNamedPopupMenuAction(_messageMenu.get(), u"forward"_q,
		Ovygram::Tr(u"Forward", u"Переслать"), [] {}, &st::menuIconForward);
	if (!sample.isEmpty()) {
		auto rows = std::vector<Ovygram::PluginPopupMenuRow>();
		auto edits = std::vector<Ovygram::PluginPopupMenuEdit>();
		const auto context = sample.value(u"context"_q);
		for (const auto &value : sample.value(u"rules"_q).toArray()) {
			const auto rule = value.toObject();
			const auto selection = context.toObject();
			if (!Ovygram::MatchesPluginMessageMenuSelection(
					rule.value(u"when"_q).toString(),
					!selection.value(u"selected_text"_q).toString().isEmpty(),
					!selection.value(u"selected_messages"_q).toArray().isEmpty())) {
				continue;
			}
			const auto target = rule.value(u"target"_q).toString();
			const auto text = rule.value(u"text"_q).toString();
			const auto anchor = Ovygram::PluginPopupMenuAnchor{
				rule.value(u"anchor"_q).toString(), rule.value(u"after"_q).toBool() };
			auto activate = Fn<void()>();
			const auto submenu = rule.value(u"submenu"_q).toArray();
			if (target.isEmpty() ? (!rule.value(u"informational"_q).toBool() && submenu.isEmpty())
					: rule.value(u"replace"_q).toBool()) {
				activate = [this, context, id = rule.value(u"rule_id"_q)] {
					write({ { u"type"_q, u"menu_click"_q }, { u"rule_id"_q, id }, { u"value"_q, context } });
				};
			}
			if (target.isEmpty()) {
				auto row = Ovygram::PluginPopupMenuRow{ text, std::move(activate), anchor };
				for (auto i = 0; i < submenu.size(); ++i) {
					row.submenu.emplace_back(submenu[i].toString(), [this, context, id = rule.value(u"rule_id"_q), i] {
						auto data = context.toObject();
						data.insert(u"submenu_index"_q, i);
						write({ { u"type"_q, u"menu_click"_q }, { u"rule_id"_q, id }, { u"value"_q, data } });
					});
				}
				if (rule.value(u"dynamic"_q).toBool()) {
					row.ready = [this, context, id = rule.value(u"rule_id"_q)](
							not_null<Ui::Menu::ItemBase*> item) {
						_messageInfo[id.toString()] = item.get();
						auto data = context.toObject();
						data.insert(u"request"_q, id);
						write({ { u"type"_q, u"menu_info_open"_q }, { u"rule_id"_q, id }, { u"value"_q, data } });
					};
				}
				rows.push_back(std::move(row));
			} else {
				edits.push_back({ target, text, std::move(activate), anchor, rule.value(u"hide"_q).toBool() });
			}
		}
		Ovygram::ApplyPluginPopupMenuRules(_messageMenu.get(), std::move(rows), std::move(edits));
	} else {
		Ovygram::ApplyPluginPopupMenuRules(_messageMenu.get(), {
			{ .text = Ovygram::Tr(u"Personal note · Present", u"Личная заметка · Есть"),
				.anchor = { u"copy_text"_q, true } },
			{ .text = Ovygram::Tr(u"Copy Message ID", u"Скопировать ID сообщения"),
				.activate = [this] { _messageMenuActivations.push_back(u"copy_id"_q); },
				.anchor = { u"copy_text"_q, true } },
			{ .text = Ovygram::Tr(u"Find in Saved Messages", u"Поиск в Избранном"),
				.activate = [] {}, .anchor = { u"pin"_q, true } },
		}, {
			{ .action = u"copy_text"_q, .text = Ovygram::Tr(u"Copy to Clipboard", u"Скопировать в буфер"),
				.anchor = { u"reply"_q, false } },
			{ .action = u"reply"_q, .text = Ovygram::Tr(u"Reply from Template", u"Ответить по шаблону"),
				.activate = [this] { _messageMenuActivations.push_back(u"plugin_reply"_q); } },
			{ .action = u"forward"_q, .hide = true },
		});
	}
	_captureWindow = _messageMenu.get();
	_messageMenu->popup(mapToGlobal(QPoint(width() / 3, height() / 4)));
}

void Preview::showPluginMainMenu() {
	const auto panel = Ui::CreateChild<Ui::RpWidget>(this);
	panel->paintOn([=](QPainter &p) { p.fillRect(panel->rect(), st::mainMenuBg); });
	const auto scroll = Ui::CreateChild<Ui::ScrollArea>(panel, st::defaultSolidScroll);
	const auto menu = scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(scroll)).data();
	const auto addSampleRow = [&](QString text, const style::icon &icon) {
		const auto button = menu->add(object_ptr<Ui::SettingsButton>(
			menu, rpl::single(std::move(text)), st::pluginMainMenuGroup));
		const auto image = Ui::CreateChild<Ui::RpWidget>(button);
		image->setAttribute(Qt::WA_TransparentForMouseEvents);
		image->resize(icon.size());
		image->paintOn([icon = &icon](QPainter &p) { icon->paint(p, 0, 0, icon->width()); });
		button->sizeValue() | rpl::on_next([=](QSize size) {
			image->moveToLeft(st::pluginMainMenuGroup.iconLeft, (size.height() - image->height()) / 2);
		}, image->lifetime());
	};
	addSampleRow(Ovygram::Tr(u"Saved Messages", u"Избранное"), st::menuIconSavedMessages);
	addSampleRow(Ovygram::Tr(u"Settings", u"Настройки"), st::menuIconSettings);
	addSampleRow(Ovygram::Tr(u"Night Mode", u"Ночной режим"), st::menuIconNightMode);

	auto actions = std::vector<Ovygram::PluginMainMenuAction>{
		{ PluginSubscriptionsName(), [=, this] { _pluginMainMenuAction = PluginSubscriptionsName(); } },
		{ PluginMcpName(), [=, this] { _pluginMainMenuAction = PluginMcpName(); } },
	};
	if (_scenario == u"plugin-main-menu-long"_q) {
		for (auto i = 1; i <= 12; ++i) {
			actions.push_back({
				Ovygram::Tr(u"Example plugin action %1", u"Пример пункта меню плагина %1").arg(i),
				[] {},
			});
		}
	}
	Ovygram::AddPluginMainMenuGroup(menu, std::move(actions));
	const auto width = style::ConvertScale(274);
	const auto inset = style::ConvertScale(8);
	rpl::combine(sizeValue(), menu->heightValue()) | rpl::on_next([=](QSize available, int content) {
		const auto height = std::min(available.height(), content + 2 * inset);
		panel->setGeometry((available.width() - width) / 2, 0, width, height);
		scroll->setGeometry(0, inset, width, std::max(height - 2 * inset, 1));
	}, panel->lifetime());
	menu->resizeToWidth(width);
	scroll->show();
	panel->show();
	_captureWindow = panel;
}

void Preview::showListNotice(QString title, QString body) {
	_layers.showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(title));
		box->addRow(object_ptr<Ui::FlatLabel>(box, body, st::boxLabel));
		box->addButton(rpl::single(Ovygram::Tr(u"Close", u"Закрыть")), [=] { box->closeBox(); });
	}), Ui::LayerOption::KeepOther, anim::type::instant);
}

void Preview::showPluginList() {
	const auto before = _scenario == u"list-before"_q;
	auto layer = object_ptr<SettingsLayer>(&_layers, Ovygram::Tr(u"Plugins", u"Плагины"), st::settingsPluginsLayerWidth, false);
	_list = layer.data();
	const auto layout = _list->content();
	const auto import = [this] { showInstaller(InstallInfo(u"install-new"_q)); };
	if (before) {
		_listSearch = PreviewPluginList::AddSearch(layout);
		PreviewPluginList::AddActions(layout, import, [this] {
			showListNotice(
				Ovygram::Tr(u"Plugin updates", u"Обновления плагинов"),
				Ovygram::Tr(u"One update is available.", u"Доступно одно обновление."));
		});
	} else {
		const auto check = [this] {
			const auto hasUpdate = std::any_of(_listPlugins.cbegin(), _listPlugins.cend(), [](const QJsonValue &entry) {
				return entry.toObject().value(u"update"_q).isObject();
			});
			_listNotice = hasUpdate
				? Ovygram::Tr(u"New or safe versions found: 1.", u"Найдены новые или безопасные версии: 1.")
				: Ovygram::Tr(u"Check completed. No new verified versions.", u"Проверка завершена. Новых проверенных версий нет.");
			_list->parentResized();
		};
		_listSearch = Ovygram::AddPluginListSearch(layout);
		Ovygram::AddPluginListActions(layout, import, check);
		Ovygram::AddPluginListNotice(layout, _listNotice.value());
		if (!_listRecovery) {
			check();
		}
	}
	_listRows = layout->add(object_ptr<Ui::VerticalLayout>(layout));
	_listSearch->changes() | rpl::on_next([this] { buildPluginList(); }, _listSearch->lifetime());
	_layers.showSpecialLayer(std::move(layer), anim::type::instant);
	buildPluginList();
}

void Preview::buildPluginList() {
	_listRows->clear();
	const auto query = _listSearch->getLastText().trimmed();
	const auto open = [this](QJsonObject plugin) {
		const auto fields = plugin.value(u"plugin_id"_q) == u"proxy_tunnel_windows"_q
			? SampleSettings(false) : QJsonArray();
		showDetails(std::move(plugin), fields);
	};
	const auto setEnabled = [this](QString id, bool enabled) {
		QTimer::singleShot(0, this, [=, this] {
			if (!_list) {
				return;
			}
			for (auto i = 0; i != _listPlugins.size(); ++i) {
				auto plugin = _listPlugins.at(i).toObject();
				if (plugin.value(u"installation_id"_q).toString() == id) {
					plugin.insert(u"enabled"_q, enabled);
					plugin.insert(u"loaded"_q, enabled);
					_listPlugins.replace(i, plugin);
					break;
				}
			}
			buildPluginList();
		});
	};
	const auto log = [this] {
		showListNotice(
			Ovygram::Tr(u"Plugin log", u"Журнал плагинов"),
			Ovygram::Tr(u"The sample profile log is empty.", u"Журнал тестового профиля пуст."));
	};
	if (_scenario == u"list-before"_q) {
		PreviewPluginList::BuildRows(_listRows, _listPlugins, query, open, setEnabled,
			[this] {
				showListNotice(
					Ovygram::Tr(u"Share plugin", u"Отправить плагин"),
					Ovygram::Tr(u"Recipient picker is available in the client.", u"Выбор получателя доступен в клиенте."));
			},
			[this] { showRemoval(); },
			log);
	} else {
		const auto applyUpdate = [this](QString id) {
			QTimer::singleShot(0, this, [=, this] {
				if (!_list) {
					return;
				}
				for (auto i = 0; i != _listPlugins.size(); ++i) {
					auto plugin = _listPlugins.at(i).toObject();
					if (plugin.value(u"installation_id"_q).toString() == id) {
						const auto offer = plugin.take(u"update"_q).toObject();
						plugin.insert(u"version"_q, offer.value(u"latest_version"_q));
						_listPlugins.replace(i, plugin);
						break;
					}
				}
				_listNotice = QString();
				buildPluginList();
			});
		};
		if (_listRecovery) {
			Ovygram::AddPluginRecoveryNotice(_listRows, [this] {
				QTimer::singleShot(0, this, [this] {
					if (!_list) {
						return;
					}
					_listRecovery = false;
					_listLaunchBlocked = false;
					for (auto i = 0; i != _listPlugins.size(); ++i) {
						auto plugin = _listPlugins.at(i).toObject();
						if (plugin.value(u"enabled"_q).toBool()) {
							plugin.insert(u"loaded"_q, true);
						}
						plugin.remove(u"error"_q);
						_listPlugins.replace(i, plugin);
					}
					buildPluginList();
				});
			});
		}
		Ovygram::AddPluginListRows(_listRows, _listPlugins, query, _listLaunchBlocked,
			open, setEnabled, applyUpdate, log);
	}
	_list->parentResized();
}

void Preview::write(const QJsonObject &event) {
	_process.write(QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n');
}

void Preview::startPlugin(
		const QString &plugin,
		const QString &menu,
		const QString &setting,
		const QString &python,
		const QString &dependencies) {
	_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
	connect(&_process, &QProcess::readyReadStandardOutput, this, [this] {
		while (_process.canReadLine()) {
			const auto line = _process.readLine();
			try {
				handlePlugin(QJsonDocument::fromJson(line).object());
			} catch (const std::exception &error) {
				qCritical("%s", error.what());
				exitLater(1);
				break;
			}
		}
	});
	connect(&_process, &QProcess::errorOccurred, this, [this] {
		if (_exiting) return;
		qCritical().noquote() << _process.errorString();
		exitLater(1);
	});
	connect(&_process, &QProcess::finished, this, [this](int code) {
		if (_exiting) return;
		if (code || (!_details && !_messageMenu && _surfaces.empty())) {
			qCritical("The plugin host left the preview.");
			exitLater(1);
		}
	});
	_process.start(python, {
		u"-B"_q, QString::fromUtf8(OVYGRAM_PREVIEW_PYTHON),
		QFileInfo(plugin).absoluteFilePath(), menu, setting, dependencies,
		Ovygram::I18n::Language(), _scenario
	});
	QTimer::singleShot(10000, this, [this] {
		if (!_exiting && !_details && !_messageMenu && _surfaces.empty()) {
			qCritical("No plugin window opened. Check the menu or settings key.");
			exitLater(1);
		}
	});
}

void Preview::handlePlugin(const QJsonObject &command) {
	const auto method = command.value(u"method"_q).toString();
	const auto id = command.value(u"object_id"_q).toString();
	if (method == u"preview.settings"_q) {
		if (!_details && _surfaces.empty()) {
			_settingsFocusField = command.value(u"focus_field"_q).toString();
			showDetails(command.value(u"plugin"_q).toObject(), command.value(u"fields"_q).toArray());
			finishSoon();
		}
	} else if (method == u"preview.settings_reset"_q) {
		if (_details) {
			_fields = command.value(u"fields"_q).toArray();
			buildDetails();
		}
	} else if (method == u"preview.message_menu"_q) {
		showPluginMessageMenu(command);
		finishSoon();
	} else if (method == u"preview.error"_q) {
		throw std::runtime_error(command.value(u"message"_q).toString().toStdString());
	} else if (method == u"ui.clipboard"_q) {
		QGuiApplication::clipboard()->setText(command.value(u"text"_q).toString());
	} else if (method == u"ui.menu.info"_q) {
		const auto row = _messageInfo.find(command.value(u"request"_q).toString());
		if (row != end(_messageInfo) && row->second && _messageMenu && _messageMenu->isVisible()) {
			row->second->setText(command.value(u"text"_q).toString());
		}
	} else if (method == u"preview.setting_options"_q) {
		_settingsOptions[command.value(u"request"_q).toString()] = command.value(u"result"_q).toObject();
	} else if (method == u"ui.show"_q) {
		showPluginSurface(command);
		finishSoon();
	} else if (const auto surface = _surfaces.find(id); surface != end(_surfaces)) {
		if (method == u"ui.update"_q) {
			const auto was = std::exchange(_updating, true);
			const auto restore = gsl::finally([&] { _updating = was; });
			surface->second->tree.update(command.value(u"node_id"_q).toString(),
				command.value(u"props"_q).toObject());
		} else if (method == u"ui.close"_q) {
			if (const auto box = surface->second->box) {
				box->closeBox();
			} else if (surface->second->panel) {
				const auto owner = surface->second->owner;
				_surfaces.erase(surface);
				write({ { u"type"_q, u"closed"_q }, { u"installation_id"_q, owner }, { u"object_id"_q,id } });
			}
		}
	}
}

void Preview::showPluginSurface(const QJsonObject &command) {
	const auto id = command.value(u"object_id"_q).toString();
	const auto kind = command.value(u"kind"_q).toString();
	Check(!id.isEmpty() && !_surfaces.contains(id), "Invalid plugin surface ID.");
	Check(kind == u"dialog"_q || kind == u"section"_q || kind == u"window"_q,
		"Only plugin dialogs, windows and sections are available in this preview.");
	auto owned = std::make_unique<Surface>();
	const auto surface = owned.get();
	const auto owner = surface->owner = command.value(u"installation_id"_q).toString();
	const auto title = command.value(u"title"_q).toString();
	const auto emitClosed = [this, owner, id] {
		write({ { u"type"_q, u"closed"_q }, { u"installation_id"_q, owner }, { u"object_id"_q, id } });
	};
	const auto guard = QPointer<Preview>(this);
	const auto emitEvent = [=, this](QString node, QString type, QJsonValue value) {
		if (guard && !_updating) {
			write({ { u"type"_q, type }, { u"installation_id"_q, owner },
				{ u"object_id"_q, id }, { u"node_id"_q, node }, { u"value"_q, value } });
		}
	};
	const auto allowWebView = (kind == u"window"_q || kind == u"section"_q);
	auto content = surface->tree.build(nullptr, command.value(u"tree"_q).toObject(), emitEvent, 0, allowWebView);
	const auto footer = command.value(u"footer_action"_q).toObject();
	auto action = object_ptr<Ui::RpWidget>(nullptr);
	if (kind == u"dialog"_q && !footer.isEmpty()) {
		Check(footer.value(u"type"_q).toString() == u"button"_q, "A dialog footer action must be a button.");
		action = surface->tree.build(nullptr, footer, emitEvent);
	}
	_surfaces.emplace(id, std::move(owned));
	const auto requested = command.value(u"width"_q).toInt();
	_captureWindow = nullptr;
	if (kind == u"window"_q) {
		surface->panel = std::make_unique<Ui::SeparatePanel>();
		const auto panel = surface->panel.get();
		panel->setWindowFlag(Qt::WindowStaysOnTopHint, false);
		panel->setTitle(rpl::single(title));
		panel->setInnerSize(QSize(std::clamp(requested ? requested : 420, 200, 2000),
			std::clamp(command.value(u"height"_q).toInt(480), 120, 2000)), true);
		auto inner = base::make_unique_q<Ui::RpWidget>(panel);
		const auto scroll = Ui::CreateChild<Ui::ScrollArea>(inner.get(), st::boxScroll);
		inner->sizeValue() | rpl::on_next([=](QSize size) {
			scroll->setGeometry(QRect(QPoint(), size));
		}, inner->lifetime());
		const auto rows = scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(scroll));
		if (const auto cap = command.value(u"max_content_width"_q).toInt(); cap > 0) {
			content = Ovygram::PluginUiTree::CenterContent(rows, std::move(content),
				style::ConvertScale(8), cap);
		}
		rows->add(std::move(content), st::boxRowPadding, style::al_justify);
		scroll->widthValue() | rpl::on_next([=](int width) {
			rows->resizeToWidth(width);
		}, rows->lifetime());
		panel->showInner(std::move(inner));
		panel->closeRequests() | rpl::on_next([=, this] {
			QTimer::singleShot(0, this, [=, this] { _surfaces.erase(id); emitClosed(); });
		}, panel->lifetime());
		panel->showAndActivate();
		// The panel takes ownership of inner; capture its top-level widget.
		_captureWindow = scroll->window();
	} else {
		auto wrapper = std::make_shared<object_ptr<Ui::RpWidget>>(std::move(content));
		auto footerAction = std::make_shared<object_ptr<Ui::RpWidget>>(std::move(action));
		_layers.showBox(Box([=, this](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(title));
			const auto available = std::max(width() - style::ConvertScale(32), 1);
			const auto defaultWidth = (kind == u"section"_q) ? st::settingsPluginsLayerWidth : st::boxWidth;
			box->setWidth(std::min(available, requested ? style::ConvertScale(std::clamp(requested, 320, 960)) : defaultWidth));
			box->setMaxHeight(height() - style::ConvertScale(118));
			box->addTopButton(st::boxTitleClose, [=] { box->closeBox(); })->setAccessibleName(Ovygram::Tr(u"Close", u"Закрыть"));
			if (const auto cap = command.value(u"max_content_width"_q).toInt(); cap > 0) {
				*wrapper = Ovygram::PluginUiTree::CenterContent(box, std::move(*wrapper), 0, cap);
			}
			box->addRow(std::move(*wrapper), style::al_justify);
			if (kind == u"dialog"_q || *footerAction) {
				Ovygram::PluginUiTree::AddDialogButtons(box, std::move(*footerAction));
			}
			surface->box = box.get();
			connect(box.get(), &QObject::destroyed, this, [=, this] {
				_surfaces.erase(id);
				emitClosed();
			});
		}), Ui::LayerOption::KeepOther, anim::type::instant);
	}
}

void Preview::finishSoon() {
	if (_finishQueued || (_output.isEmpty() && !_check && _actions.isEmpty())) {
		return;
	}
	_finishQueued = true;
	QTimer::singleShot(80, this, [this] { runPreviewAction(0); });
}

void Preview::runPreviewAction(int index) {
	try {
		if (index < _actions.size()) {
			const auto &action = _actions[index];
			if (_messageMenu && _captureWindow == _messageMenu.get()) {
				const auto &items = _messageMenu->items();
				const auto found = std::find_if(begin(items), end(items), [&](const auto &item) {
					return item->isEnabled() && !item->isSeparator() && item->text() == action;
				});
				Check(found != end(items), "Expected popup action is not enabled.");
				(*found)->setClicked(Ui::Menu::TriggeredSource::Keyboard);
				_captureWindow.clear();
			} else {
				Click(_captureWindow ? _captureWindow.data() : this, action);
			}
			QTimer::singleShot(350, this, [=, this] { runPreviewAction(index + 1); });
			return;
		}
		if (_check && _process.state() != QProcess::Running) {
			verify();
		}
		QTimer::singleShot(350, this, [this] { finish(); });
	} catch (const std::exception &error) {
		qCritical("%s", error.what());
		exitLater(1);
	}
}

void Preview::verify() {
	if (_scenario == u"device"_q) {
		Click(this, Ovygram::Tr(u"Save", u"Сохранить"));
		return;
	}
	Check(Ovygram::ExperimentalText(u"Force embedded search in chats"_q)
		== Ovygram::Tr(u"Force embedded search in chats", u"Встроенный поиск в чатах"),
		"Experimental option language mismatch");
	int rate = 0;
	Ovygram::ReportSignal(Ovygram::CallSignal{ [&](int, int kbps) { rate = kbps; } }, 4, 121.9f);
	Check(rate == 122, "Bandwidth reading lost");

	if (_scenario == u"keyword-rules"_q) {
		const auto master = Ovygram::Tr(u"Enable alerts for this account", u"Уведомления для этого аккаунта");
		const auto pattern = Ovygram::Tr(u"Meeting", u"Встреча");
		const auto toggle = Ovygram::Tr(u"Toggle rule %1", u"Переключить правило %1").arg(pattern);
		const auto before = _keywordRules.current();
		Click(this, master);
		Check(!_keywordAlerts.current() && before == _keywordRules.current(), "Pausing changed rules.");
		Click(this, master);
		Click(this, toggle);
		Check(!_keywordRules.current().value("a").toObject().value("enabled").toBool(),
			"Individual rule was not paused.");
		const auto savePattern = [&](QString text) {
			for (const auto widget : findChildren<QWidget*>()) {
				const auto field = dynamic_cast<Ui::InputField*>(widget);
				if (field && field->isVisible()) {
					field->setText(text);
					break;
				}
			}
			Click(this, Ovygram::Tr(u"Save", u"Сохранить"));
			_layers.finishAnimating();
			QApplication::processEvents();
			Check(ByName(this, text), "Keyword page did not refresh after saving.");
		};
		Click(this, pattern);
		const auto renamed = Ovygram::Tr(u"Team meeting", u"Встреча команды");
		savePattern(renamed);
		Check(!_keywordRules.current().value("a").toObject().value("enabled").toBool()
			&& ByName(this, Ovygram::Tr(u"Toggle rule %1", u"Переключить правило %1").arg(renamed)),
			"Renaming a rule lost its status or accessible label.");
		Click(this, renamed);
		Click(this, Ovygram::Tr(u"Delete", u"Удалить"));
		_layers.finishAnimating();
		QApplication::processEvents();
		Check(_keywordRules.current().size() == 2 && !ByName(this, renamed), "Deleted rule still visible.");
		Click(this, Ovygram::Tr(u"Add rule", u"Добавить правило"));
		savePattern(pattern);
		Check(_keywordRules.current().size() == 3, "New rule was not added.");
		return;
	}
	if (_scenario == u"keywords"_q) {
		using namespace Ovygram::Keywords;
		auto rule = QJsonObject{ { "similar", true }, { "pattern", u"кот"_q } };
		for (const auto text : { u"Кот"_q, u"котик"_q, u"котёнок"_q, u"котята"_q }) {
			Check(Matches(rule, text), "Russian normalization failed");
		}
		Check(!Matches(rule, u"скот котлета"_q), "Unrelated words matched");
		rule.insert("pattern", u"Кот спал"_q);
		Check(Matches(rule, u"Котик спала."_q), "Phrase mismatch");
		rule.insert("regex", true);
		rule.insert("pattern", u"^Кот.*спал"_q);
		Check(Matches(rule, u"Котик спала."_q), "Regex mismatch");
		rule.insert("pattern", u"["_q);
		Check(!Expression(rule).isValid(), "Invalid expression accepted");
		// Chat scope matching.
		auto scoped = QJsonObject{
			{ "chatScope", int(ChatScope::Include) },
			{ "chats", QJsonArray{ QJsonObject{ { "id", u"101"_q }, { "name", u"Work"_q } } } },
		};
		Check(MatchesChat(scoped, 101) && !MatchesChat(scoped, 102), "Include chat filter failed");
		scoped.insert("chatScope", int(ChatScope::Exclude));
		Check(!MatchesChat(scoped, 101) && MatchesChat(scoped, 102), "Exclude chat filter failed");
		scoped.insert("chatScope", int(ChatScope::All));
		Check(MatchesChat(scoped, 101) && MatchesChat(scoped, 102), "All chats filter failed");
		// Single-pass template formatting (values containing tokens must not expand).
		const auto formatted = FormatAlertText(u"{keyword} | {chat} | {link}"_q, TemplateValues{
			.keyword = u"Meeting"_q,
			.chat = u"{link}"_q,
			.link = u"https://t.me/c/1/2"_q,
		});
		Check(formatted == u"Meeting | {link} | https://t.me/c/1/2"_q,
			"Alert template formatting failed.");
		// Ukrainian word forms.
		auto uk = QJsonObject{ { "similar", true }, { "pattern", u"зустріч"_q } };
		for (const auto text : { u"Зустріч"_q, u"зустрічі"_q, u"зустрічей"_q, u"зустрічам"_q, u"зустріччю"_q }) {
			Check(Matches(uk, text), "Ukrainian normalization failed");
		}
		uk.insert("pattern", u"замовлення"_q);
		for (const auto text : { u"замовлення"_q, u"замовленням"_q, u"замовлень"_q }) {
			Check(Matches(uk, text), "Ukrainian -ння/-нь normalization failed");
		}
		uk.insert("pattern", u"Кіт спав"_q);
		Check(Matches(uk, u"Кіт спала."_q), "Ukrainian past tense mismatch");
		auto stemV = QJsonObject{ { "similar", true }, { "pattern", u"архив"_q } };
		for (const auto text : { u"архив"_q, u"архива"_q, u"архивов"_q, u"архивом"_q }) {
			Check(Matches(stemV, text), "Trailing -в stem consistency failed");
		}
		// English word forms.
		auto en = QJsonObject{ { "similar", true }, { "pattern", u"meeting"_q } };
		for (const auto text : { u"Meeting"_q, u"meetings"_q, u"meet"_q }) {
			Check(Matches(en, text), "English meeting normalization failed");
		}
		en.insert("pattern", u"update"_q);
		for (const auto text : { u"update"_q, u"updates"_q, u"updated"_q, u"updating"_q }) {
			Check(Matches(en, text), "English update normalization failed");
		}
		en.insert("pattern", u"reply"_q);
		for (const auto text : { u"reply"_q, u"replies"_q, u"replied"_q }) {
			Check(Matches(en, text), "English -y/-ies/-ied normalization failed");
		}
		en.insert("pattern", u"run"_q);
		Check(Matches(en, u"running fast"_q) && Matches(en, u"runs"_q), "English run/running normalization failed");
		en.insert("pattern", u"note"_q);
		Check(Matches(en, u"notes"_q) && !Matches(en, u"not here"_q), "English note/not false positive");
		// Multiple OR patterns without regex.
		auto multi = QJsonObject{
			{ "pattern", u"встреча"_q },
			{ "patterns", QJsonArray{ u"встреча"_q, u"созвон"_q } },
			{ "similar", true },
		};
		Check(MatchedKeyword(multi, u"Начинаем созвоны в 15:00"_q) == u"созвон"_q,
			"Multi-pattern OR matching failed.");
		Check(MatchedKeyword(multi, u"Обычное сообщение"_q).isEmpty(),
			"Multi-pattern matched unrelated message.");
		Click(this, Ovygram::Tr(u"+ Add alternative (OR)"_q, u"+ Добавить вариант (ИЛИ)"_q));
		Click(this, u"{keyword}"_q);
		Click(this, Ovygram::Tr(u"Saved Messages", u"В Избранное"));
		return;
	}
	if (_scenario.startsWith(u"extra-features"_q)) {
		Check(Ovygram::AddSecondsToTimeFormat(u"HH:mm"_q) == u"HH:mm:ss"_q,
			"24-hour time format did not receive seconds.");
		Check(Ovygram::AddSecondsToTimeFormat(u"h:mm AP"_q) == u"h:mm:ss AP"_q,
			"12-hour time format did not receive seconds.");
		Check(Ovygram::AddSecondsToTimeFormat(u"HH.mm"_q) == u"HH.mm.ss"_q,
			"Dot-separated time format did not preserve separator.");
		Check(Ovygram::AddSecondsToTimeFormat(u"HH:mm:ss"_q) == u"HH:mm:ss"_q,
			"Seconds were duplicated in time format.");
		if (_scenario == u"extra-features-forwarded-date"_q) {
			const auto headerBadge = Ovygram::Tr(u"Header with badge", u"Шапка с бейджем");
			const auto alwaysFull = Ovygram::Tr(
				u"Always show full date",
				u"Всегда показывать полную дату");
			Check(ByName(this, headerBadge) && ByName(this, alwaysFull),
				"Forwarded date settings box controls are missing.");
			Click(this, headerBadge);
			Check(_forwardedDateOptions.current().style
				== Ovygram::ForwardedDateStyle::HeaderBadge,
				"Selecting a forwarded date style did not update options.");
			Click(this, alwaysFull);
			Check(!_forwardedDateOptions.current().alwaysFull,
				"Toggling full date option did not update options.");
			Click(this, alwaysFull);
			Check(_forwardedDateOptions.current().alwaysFull,
				"Re-enabling full date option did not update options.");
			return;
		}
		const auto forwarding = Ovygram::Tr(u"Forward from another account",
			u"Пересылка с другого аккаунта");
		const auto capture = Ovygram::Tr(u"Hide window from capture",
			u"Скрывать окно от захвата");
		const auto links = Ovygram::Tr(u"Show destinations of suspicious links",
			u"Показывать адрес подозрительных ссылок");
		const auto hidePaid = Ovygram::Tr(u"Hide paid reactions", u"Скрыть платные реакции");
		const auto confirmVotes = Ovygram::Tr(u"Confirm votes in polls",
			u"Подтверждать голос в опросах");
		const auto polls = Ovygram::Tr(u"Poll results before voting",
			u"Результаты опросов до голосования");
		const auto seconds = Ovygram::Tr(u"Show seconds in timestamps",
			u"Показывать секунды в метках времени");
		const auto forwardedDate = Ovygram::Tr(
			u"Original date on forwarded messages",
			u"Дата пересланного сообщения");
		const auto forwardedToggle = Ovygram::Tr(
			u"Toggle original date on forwarded messages",
			u"Переключить дату пересланного сообщения");
		const auto save = Ovygram::Tr(u"Copy and forward content",
			u"Копирование и пересылка контента");
		const auto keywords = Ovygram::Tr(u"Keyword alerts", u"Ключевые слова");
		const auto addRule = Ovygram::Tr(u"Add rule", u"Добавить правило");
		const auto master = Ovygram::Tr(u"Enable alerts for this account", u"Уведомления для этого аккаунта");
		const auto pages = QStringList{
			Ovygram::Tr(u"Appearance", u"Оформление"),
			Ovygram::Tr(u"Chats", u"Чаты"),
			Ovygram::Tr(u"Privacy", u"Конфиденциальность"),
			keywords,
		};
		const auto groups = QStringList{
			Ovygram::Tr(u"General", u"Общие"),
			Ovygram::Tr(u"Sending", u"Отправка"),
			Ovygram::Tr(u"Messages and polls", u"Сообщения и опросы"),
			Ovygram::Tr(u"Voice and video notes", u"Голосовые и кружки"),
			Ovygram::Tr(u"File transfers", u"Передача файлов"),
		};
		const auto back = Ovygram::Tr(u"Back", u"Назад");
		const auto done = Ovygram::Tr(u"Done", u"Готово");
		const auto select = [&](int index) {
			if (ByName(this, back)) {
				Click(this, back);
			}
			for (const auto &name : pages) {
				Check(ByName(this, name), "Feature menu is missing a category.");
			}
			for (const auto &group : groups) {
				Check(!ByName(this, group), "Chat subsection leaked into the menu.");
			}
			Click(this, pages[index]);
			Check(ByName(this, back) && !ByName(this, done)
				&& !ByName(this, pages[(index + 1) % pages.size()]),
				"Category did not replace the settings page.");
		};
		const auto categories = Ovygram::Tr(u"Show settings categories", u"Отображать категории настроек");
		const auto switchMode = Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(categories);
		const auto flat = [&] {
			for (const auto &group : groups) {
				Check(!ByName(this, group), "Flat list contains a subsection title.");
			}
			Check(ByName(this, forwardedDate) && ByName(this, categories) && ByName(this, forwarding)
				&& ByName(this, save) && ByName(this, polls) && ByName(this, seconds)
				&& ByName(this, confirmVotes) && ByName(this, hidePaid)
				&& !ByName(this, pages.front()) && !ByName(this, back),
				"Expected one list of extra features.");
		};
		flat();
		const auto hideToggle = Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(hidePaid);
		const auto &hideSetting = _featureValues[int(Ovygram::ExtraFeature::HidePaid)];
		Check(hideSetting.current(), "Paid reactions should be hidden by default.");
		Click(this, hideToggle);
		Check(!hideSetting.current(), "Disabling Hide paid reactions should show them.");
		Click(this, hidePaid);
		Check(!hideSetting.current() && ByName(this, done),
			"Opening paid reaction details should keep the setting.");
		Click(this, Ovygram::Tr(u"Enabled", u"Включено"));
		Check(hideSetting.current(), "Enabling hiding in details did not update the switch.");
		Click(this, done);
		_layers.finishAnimating();
		QApplication::processEvents();
		const auto voteToggle = Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(confirmVotes);
		const auto &voteSetting = _featureValues[int(Ovygram::ExtraFeature::ConfirmVotes)];
		const auto initial = voteSetting.current();
		Click(this, voteToggle);
		Check(voteSetting.current() != initial && !ByName(this, done),
			"Poll confirmation switch should change the setting directly.");
		Click(this, voteToggle);
		Click(this, confirmVotes);
		Check(voteSetting.current() == initial && ByName(this, done),
			"Poll confirmation label should open details without changing the setting.");
		Click(this, done);
		_layers.finishAnimating();
		QApplication::processEvents();
		Click(this, keywords);
		Check(ByName(this, back) && ByName(this, addRule) && !ByName(this, categories),
			"Keyword page not reachable from flat settings.");
		Click(this, master);
		Click(this, back);
		flat();
		Check(!_featureValues[int(Ovygram::ExtraFeature::ShowSettingsCategories)].current(),
			"Categories must default to off.");
		Click(this, switchMode);
		select(0);
		Check(ByName(this, Ovygram::Tr(u"Show mutual contacts", u"Отмечать взаимные контакты"))
			&& ByName(this, hidePaid) && hideSetting.current()
			&& ByName(this, Ovygram::Tr(u"Show call bandwidth", u"Скорость соединения в звонке"))
			&& ByName(this, polls) && ByName(this, categories) && !ByName(this, forwarding)
			&& !ByName(this, forwardedDate),
			"Appearance settings missing.");
		Click(this, switchMode);
		flat();
		Click(this, switchMode);
		select(3);
		Check(!_keywordAlerts.current() && ByName(this, addRule), "Keyword settings lost on reopen.");
		Click(this, master);
		Check(_keywordAlerts.current(), "Failed to resume alerts.");
		Click(this, addRule);
		Click(this, Ovygram::Tr(u"Cancel", u"Отмена"));
		_layers.finishAnimating();
		QApplication::processEvents();
		Check(ByName(this, addRule), "Closing the editor lost the keyword page.");
		select(1);
		Check(ByName(this, Ovygram::Tr(u"Keep local drafts", u"Сохранять местные черновики")),
			"Chat settings missing.");
		for (const auto &group : groups) {
			Check(ByName(this, group), "Missing chat subsection.");
		}
		Check(ByName(this, forwarding) && ByName(this, forwardedToggle)
			&& ByName(this, forwardedDate) && ByName(this, confirmVotes)
			&& !ByName(this, seconds) && !ByName(this, polls),
			"Incorrect chat settings.");
		Check(!ByName(this, keywords) && !ByName(this, addRule), "Keyword page leaked into chats.");
		const auto pause = Ovygram::Tr(u"Pause video notes after seeking", u"Пауза после перемотки кружка");
		const auto toggle = Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(pause);
		Click(this, toggle);
		Check(_featureValues[int(Ovygram::ExtraFeature::PauseRound)].current()
			&& !ByName(this, done), "Seek pause toggle failed");
		Click(this, pause);
		Check(ByName(this, done) && _featureValues[int(Ovygram::ExtraFeature::PauseRound)].current(),
			"Clicking the feature label must open details without changing the switch.");
		Click(this, done);
		_layers.finishAnimating();
		QApplication::processEvents();
		const auto upload = Ovygram::Tr(u"Accelerate uploads", u"Ускорять отправку");
		const auto lastRow = ByName(this, upload);
		Check(lastRow && ByName(this, Ovygram::Tr(u"Accelerate downloads", u"Ускорять скачивание")),
			"File transfer settings missing.");
		for (auto parent = lastRow->parentWidget(); parent; parent = parent->parentWidget()) {
			if (const auto scroll = dynamic_cast<Ui::ScrollArea*>(parent)) {
				scroll->scrollToY(scroll->scrollTopMax());
				QApplication::processEvents();
				break;
			}
		}
		Check(lastRow->visibleRegion().contains(lastRow->rect().center()),
			"Cannot scroll to the last file transfer setting.");
		Click(this, Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(upload));
		Check(_featureValues[int(Ovygram::ExtraFeature::FastUpload)].current(),
			"File transfer switch failed.");
		select(1);
		Check(ByName(this, toggle), "Chat page did not reopen.");
		Click(this, toggle);
		Check(!_featureValues[int(Ovygram::ExtraFeature::PauseRound)].current(),
			"Navigating back lost the toggle value.");
		select(0);
		Check(ByName(this, seconds) && !ByName(this, forwardedToggle),
			"Unexpected date controls in Appearance.");
		Check(!_featureValues[int(Ovygram::ExtraFeature::TimestampSeconds)].current(),
			"Timestamp seconds must start off.");
		Click(this, Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(seconds));
		Check(_featureValues[int(Ovygram::ExtraFeature::TimestampSeconds)].current(),
			"Timestamp seconds switch did not enable.");
		Click(this, Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(seconds));
		Check(!_featureValues[int(Ovygram::ExtraFeature::TimestampSeconds)].current(),
			"Timestamp seconds switch did not disable.");
		select(1);
		Check(!_featureValues[int(Ovygram::ExtraFeature::ForwardedOriginalDate)].current(),
			"Forwarded original date must start off.");
		Click(this, forwardedToggle);
		Check(_featureValues[int(Ovygram::ExtraFeature::ForwardedOriginalDate)].current(),
			"Clicking the forwarded date toggle did not enable the feature.");
		Click(this, forwardedToggle);
		Check(!_featureValues[int(Ovygram::ExtraFeature::ForwardedOriginalDate)].current(),
			"Clicking the forwarded date toggle did not disable the feature.");
		Click(this, forwardedDate);
		Check(!_featureValues[int(Ovygram::ExtraFeature::ForwardedOriginalDate)].current(),
			"Clicking the forwarded date row must not flip the toggle.");
		const auto twoLines = Ovygram::Tr(
			u"Two lines (header and date)",
			u"Две строки (шапка и дата)");
		Check(ByName(this, twoLines) && ByName(this, done),
			"Clicking the forwarded date row did not open its settings box.");
		Click(this, twoLines);
		Check(_forwardedDateOptions.current().style == Ovygram::ForwardedDateStyle::TwoLines,
			"Selecting a style in the forwarded date box did not persist.");
		Click(this, done);
		_layers.finishAnimating();
		QApplication::processEvents();
		select(2);
		const auto toggleLinks = Ovygram::Tr(u"Toggle %1", u"Переключить %1").arg(links);
		Check(!_featureValues[int(Ovygram::ExtraFeature::LinkDestinations)].current(),
			"The link setting should start off.");
		Click(this, toggleLinks);
		Check(_featureValues[int(Ovygram::ExtraFeature::LinkDestinations)].current(),
			"The link switch did not write the new setting.");
		Click(this, toggleLinks);
		Check(!_featureValues[int(Ovygram::ExtraFeature::LinkDestinations)].current(),
			"The link switch did not turn off.");
		Check(bool(ByName(this, capture)) == (_scenario != u"extra-features-linux"_q),
			"The capture switch must match platform capability.");
		Check(!_featureValues[int(Ovygram::ExtraFeature::SaveProtectedMedia)].current(),
			"Protected media save must start off.");
		Click(this, save);
		const auto acknowledge = Ovygram::Tr(u"I understand and acknowledge this",
			u"Я понимаю и осознаю");
		const auto enable = Ovygram::Tr(u"Enable", u"Включить");
		Check(ByName(this, acknowledge) && ByName(this, enable),
			"Protected media save warning is incomplete.");
		auto enableButton = ByName(this, enable);
		while (enableButton && !dynamic_cast<Ui::RoundButton*>(enableButton)) {
			enableButton = enableButton->parentWidget();
		}
		Check(enableButton && static_cast<Ui::RoundButton*>(enableButton)->isDisabled(),
			"Enable must require acknowledgement.");
		if (_scenario != u"extra-features-warning"_q) {
			Click(this, acknowledge);
			Check(!static_cast<Ui::RoundButton*>(enableButton)->isDisabled(),
				"Acknowledgement did not unlock enabling.");
			QTest::mouseClick(enableButton, Qt::LeftButton);
			QApplication::processEvents();
			Check(_featureValues[int(Ovygram::ExtraFeature::SaveProtectedMedia)].current(),
				"Protected media save was not enabled.");
			QTest::qWait(450);
			Click(this, Ovygram::Tr(u"Toggle copying and forwarding",
				u"Переключить копирование и пересылку"));
			Check(!_featureValues[int(Ovygram::ExtraFeature::SaveProtectedMedia)].current(),
				"Protected media save was not disabled.");
		}
	} else if (_scenario == u"hidden-messages"_q) {
		const auto message = Ovygram::Tr(u"I’ve sent the reading list.", u"Я отправила список книг.");
		const auto settle = [this] {
			QTest::qWait(350);
			_layers.finishAnimating();
			QApplication::processEvents();
		};
		const auto openMenu = [&] {
			const auto row = ByName(this, message);
			Check(row, "Hidden message is missing.");
			const auto point = row->rect().center();
			auto event = QContextMenuEvent(QContextMenuEvent::Mouse, point, row->mapToGlobal(point));
			QApplication::sendEvent(row, &event);
			Check(_messageMenu && _messageMenu->items().size() == 2,
				"The hidden message popup should contain Show and Go to message.");
			settle();
		};
		openMenu();
		_messageMenu->items().back()->setClicked(Ui::Menu::TriggeredSource::Keyboard);
		settle();
		Check(ByName(this, Ovygram::Tr(u"Book club", u"Книжный клуб"))
			&& !ByName(this, message) && _hiddenPreview[0] && _hiddenPreview[1],
			"Jumping to the chat must keep messages hidden.");
		Click(this, Ovygram::Tr(u"Back", u"Назад"));
		settle();
		openMenu();
		_messageMenu->items().front()->setClicked(Ui::Menu::TriggeredSource::Keyboard);
		settle();
		Check(!ByName(this, message) && !_hiddenPreview[0] && _hiddenPreview[1],
			"Restoring one message must leave other messages hidden.");
		Click(this, Ovygram::ShowAllHiddenMessagesText());
		settle();
		Check(ByName(this, message) && !_hiddenPreview[0] && !_hiddenPreview[1],
			"Show all must restore both messages in the chat.");
	} else if (_scenario == u"history-start"_q) {
		if (_captureWindow) {
			_messageMenu->items().back()->setClicked(Ui::Menu::TriggeredSource::Keyboard);
			QApplication::processEvents();
			_captureWindow.clear();
		}
		Check(_messageMenuActivations == QStringList{ u"history-start"_q },
			"The history start action was not triggered.");
		_messageMenu->popup(mapToGlobal(QPoint(width() / 2, height() / 4)));
		QTest::qWait(350);
		_messageMenu->items().front()->setClicked(Ui::Menu::TriggeredSource::Keyboard);
		QTest::qWait(350);
		Check(ByName(this, Ovygram::HiddenMessagesTitle())
			&& ByName(this, Ovygram::ShowAllHiddenMessagesText()),
			"The chat menu did not open the hidden messages page.");
	} else if (_scenario.startsWith(u"inline-poll-results"_q)) {
		const auto visible = (_scenario == u"inline-poll-results"_q);
		Check(bool(ByName(this, u"25% · 2"_q)) == visible
			&& bool(ByName(this, u"75% · 6"_q)) == visible,
			"The inline counts must match the availability of results.");
		const auto first = Ovygram::Tr(u"Friday", u"Пятница");
		const auto answer = dynamic_cast<Ui::Checkbox*>(ByName(this, first));
		Check(answer && !answer->checked(), "The poll should start unvoted.");
		Click(this, first);
		Check(answer->checked(), "The choice should remain selectable.");
		Click(this, first);
		{
			constexpr auto kDay = qint64(24) * 3600;
			constexpr auto kBase = qint64(1'750'000'000);
			auto store = Ovygram::PollResultsStore();
			Check(store.put(101, 2, { { QByteArray("0"), 1 }, { QByteArray("1"), 1 } }, kBase),
				"Poll cache must save initial results.");
			Check(store.put(202, 5, { { QByteArray("0"), 5 } }, kBase),
				"Poll cache must save second poll.");
			const auto raw = store.serialize();
			Check(!raw.isEmpty(), "Serialized poll cache must not be empty.");
			// Reload after 10 days: touch poll 101 so it stays active, leave poll 202 untouched.
			auto reloaded = Ovygram::PollResultsStore();
			Check(!reloaded.load(raw, kBase + 10 * kDay),
				"Nothing should expire after 10 days.");
			auto dirty = false;
			const auto active = reloaded.lookup(101, kBase + 10 * kDay, &dirty);
			Check(active.has_value() && dirty && active->totalVoters == 2
				&& active->options.size() == 2 && active->options[0].second == 1,
				"Active poll must restore and refresh its lastActive timestamp.");
			// Reload after 15 days from kBase: poll 202 expires (>14d inactive), poll 101 stays (5d since touch).
			const auto raw2 = reloaded.serialize();
			auto aged = Ovygram::PollResultsStore();
			Check(aged.load(raw2, kBase + 15 * kDay),
				"Expired poll 202 must be pruned on load.");
			Check(!aged.lookup(202, kBase + 15 * kDay).has_value(),
				"Poll inactive for >14 days must be deleted.");
			Check(aged.lookup(101, kBase + 15 * kDay).has_value(),
				"Recently active poll must survive past original 14 days.");
			// That lookup refreshed lastActive to day 15; 15 days later (day 30) it expires.
			Check(!aged.lookup(101, kBase + 30 * kDay).has_value() && aged.empty(),
				"Poll 101 must expire after 14 days without activity.");
			// Corrupt data must not crash and must signal cleanup.
			auto corrupt = Ovygram::PollResultsStore();
			Check(corrupt.load(QByteArray("bad-bytes"), kBase) && corrupt.empty(),
				"Corrupt poll cache must recover cleanly.");
		}
	} else if (_scenario == u"stacked-drafts"_q) {
		verifyStackedDrafts();
	} else if (_scenario == u"stacked-drafts-menu"_q) {
		Check(_captureWindow, "The draft send menu should be open.");
	} else if (_scenario == u"settings-autosave"_q) {
		VerifySettingsAutosave();
	} else if (_scenario == u"settings-reset"_q) {
		const auto label = Ovygram::Tr(u"Show indicator", u"Показывать индикатор");
		const auto open = Ovygram::Tr(u"Reset settings", u"Сбросить настройки");
		const auto isOn = [&] {
			const auto toggle = dynamic_cast<Ui::SettingsButton*>(ByName(_details, label));
			Check(toggle != nullptr, "The setting to reset is missing.");
			return toggle->toggled();
		};
		Check(isOn(), "The sample should start with a changed value.");
		Click(_details, open);
		Click(const_cast<Ui::LayerWidget*>(_layers.topShownLayer()), Ovygram::Tr(u"Cancel", u"Отмена"));
		_layers.finishAnimating();
		Check(isOn(), "Cancel must preserve settings.");
		Click(_details, open);
		Click(const_cast<Ui::LayerWidget*>(_layers.topShownLayer()), Ovygram::Tr(u"Reset", u"Сбросить"));
		_layers.finishAnimating();
		QApplication::processEvents();
		Check(!isOn(), "Confirming reset must display the default.");
	} else if (_scenario == u"plugin-main-menu"_q || _scenario == u"plugin-main-menu-long"_q) {
		auto empty = Ui::VerticalLayout(this);
		Ovygram::AddPluginMainMenuGroup(&empty, {});
		Check(empty.count() == 0, "An empty plugin menu should be omitted.");

		const auto title = Ovygram::Tr(u"Plugins", u"Плагины");
		const auto first = PluginSubscriptionsName();
		const auto second = PluginMcpName();
		const auto header = dynamic_cast<Ui::SettingsButton*>(ByName(this, title));
		Check(header && !ByName(this, first) && !ByName(this, second), "Menu should start collapsed.");
		Click(this, title);
		QTest::qWait(st::slideWrapDuration + 30);
		const auto firstButton = ByName(this, first);
		const auto secondButton = ByName(this, second);
		Check(firstButton && secondButton && firstButton->y() < secondButton->y(),
			"Plugin actions should appear in registration order.");
		Check(_pluginMainMenuAction.isEmpty(), "Expanding the group should not run a plugin action.");
		if (_scenario == u"plugin-main-menu-long"_q) {
			Check(Scrolls(this), "A long plugin menu should scroll.");
		}
		Click(this, first);
		Check(_pluginMainMenuAction == first, "The first plugin action should run.");
		Click(this, second);
		Check(_pluginMainMenuAction == second, "The second plugin action should run.");
		header->setSynteticOver(true);
		QTest::keyClick(header, Qt::Key_Space);
		QTest::qWait(st::slideWrapDuration + 30);
		Check(!ByName(this, first) && !ByName(this, second) && !Scrolls(this)
			&& _pluginMainMenuAction == second,
			"Keyboard collapse should hide the rows and restore the sidebar size.");
	} else if (_scenario == u"plugin-message-menu"_q) {
		const auto menu = _messageMenu.get();
		const auto &actions = menu->items();
		Check(actions.size() == 6 && actions[4]->isSeparator(),
			"A hidden action should disappear and a missing anchor should append the new row.");
		Check(actions[0]->text() == Ovygram::Tr(u"Copy to Clipboard", u"Скопировать в буфер")
			&& actions[3]->text() == Ovygram::Tr(u"Reply from Template", u"Ответить по шаблону"),
			"Native actions should be renamed and moved.");
		Check(!actions[1]->isEnabled() && actions[2]->isEnabled(),
			"Rows should retain registration order at the same anchor.");
		for (auto i = 0; i != actions.size(); ++i) {
			Check(actions[i]->index() == i,
				"Menu indices must agree with the rendered order.");
		}
		actions[0]->trigger();
		actions[3]->trigger();
		QApplication::processEvents();
		Check(_messageMenuActivations == QStringList{ u"native_copy"_q, u"plugin_reply"_q },
			"Moving should keep the native action and replacement should use the plugin callback.");
		menu->menu()->clearSelection();
		QTest::keyClick(menu, Qt::Key_Down);
		QTest::keyClick(menu, Qt::Key_Down);
		const auto selected = menu->menu()->findSelectedAction();
		Check(selected == actions[2].get(),
			"Keyboard navigation should skip the information row.");
		QTest::keyClick(menu, Qt::Key_Return);
		QApplication::processEvents();
		Check(_messageMenuActivations.back() == u"copy_id"_q, "The selected plugin action should run.");
	} else if (_scenario.startsWith(u"profile-info-"_q)) {
		const auto user = _scenario == u"profile-info-user"_q || _scenario == u"profile-info-member"_q;
		const auto caption = user
			? Ovygram::Tr(u"User ID", u"ID пользователя")
			: _scenario == u"profile-info-group"_q
			? Ovygram::Tr(u"Group ID", u"ID группы")
			: Ovygram::Tr(u"Channel ID", u"ID канала");
		const auto idText = QString::number(kPreviewProfileId);
		const auto id = ByName(this, idText);
		Check(ByName(this, caption) && id, "Profile ID is missing.");
		const auto position = id->rect().center();
		auto event = QContextMenuEvent(QContextMenuEvent::Mouse, position, id->mapToGlobal(position));
		QApplication::sendEvent(id, &event);
		const auto popup = dynamic_cast<Ui::PopupMenu*>(QApplication::activePopupWidget());
		Check(popup && popup->items().size() == 1
			&& popup->items().front()->text() == Ovygram::Tr(u"Copy ID", u"Скопировать ID"),
			"The ID context menu is missing.");
		QTest::keyClick(popup, Qt::Key_Down);
		QTest::keyClick(popup, Qt::Key_Return);
		QApplication::processEvents();
		Check(QGuiApplication::clipboard()->text() == idText, "Profile ID was not copied.");
		const auto registration = Ovygram::Tr(
			u"Approximate registration date",
			u"Примерная дата регистрации");
		Check(bool(ByName(this, registration)) == user, "Registration row is shown for the wrong peer type.");
		if (user) {
			const auto expected = Ovygram::Tr(u"April 2026", u"апрель 2026");
			const auto estimate = ByName(this, expected);
			const auto phone = ByName(this, u"+1 202-555-0148"_q);
			Check(estimate && phone, "The registration estimate is missing.");
			const auto left = [this](QWidget *label) { return label->mapTo(this, QPoint()).x(); };
			Check(left(phone) == left(id) && left(phone) == left(estimate),
				"Profile ID and registration date are not aligned with the phone row.");
			_registration = QDate(2024, 11, 1);
			Check(ByName(this, Ovygram::Tr(u"November 2024", u"ноябрь 2024")),
				"The Telegram registration month did not take priority.");
			_registration = QDate();
			Check(ByName(this, expected), "The registration estimate did not return.");
			auto later = QString();
			auto lifetime = rpl::lifetime();
			Ovygram::ProfileRegistrationValue(9'200'000'000ULL, rpl::single(QDate()))
				| rpl::on_next([&](QString value) { later = std::move(value); }, lifetime);
			Check(later == Ovygram::Tr(u"October 2026 or later", u"октябрь 2026 или позже"),
				"A user ID above the table should show the latest reference month as a bound.");
		}
	} else if (_scenario.startsWith(u"message-info"_q)) {
		const auto hide = Ovygram::Tr(u"Hide for me", u"Скрыть у себя");
		if (_actions.contains(hide)) {
			Check(_messageMenuActivations == QStringList{ u"hide_locally"_q },
				"Local hiding must not trigger deletion.");
			return;
		}
		if (_captureWindow == _messageMenu.get()) {
			const auto &items = _messageMenu->items();
			const auto size = items.size();
			Check(size >= 4 && items[size - 4]->text() == Ovygram::Tr(u"Delete", u"Удалить")
				&& items[size - 3]->text() == hide
				&& items[size - 2]->text() == Ovygram::Tr(u"Select", u"Выделить"),
				"Local hiding must follow Delete and precede Select.");
			_messageMenu->menu()->clearSelection();
			QTest::keyClick(_messageMenu.get(), Qt::Key_Up);
			QTest::keyClick(_messageMenu.get(), Qt::Key_Return);
			QApplication::processEvents();
			_captureWindow.clear();
		}
		Check(ByName(this, Ovygram::Tr(u"Message information", u"Информация о сообщении")),
			"The Information menu item did not open message details.");
		Check(ByName(this, u"1842"_q), "Message ID is missing.");
		const auto copy = Ovygram::Tr(u"Copy details", u"Скопировать сведения");
		if (_scenario == u"message-info-protected"_q) {
			Check(!ByName(this, copy)
				&& !ByName(this, Ovygram::Tr(u"Message text", u"Текст сообщения"))
				&& !ByName(this, Ovygram::Tr(u"Media date", u"Дата медиа")),
				"Protected message exposes content or a copy action.");
		} else {
			Click(this, copy);
			const auto text = QGuiApplication::clipboard()->text();
			const auto voice = (_scenario == u"message-info-voice"_q);
			const auto video = (_scenario == u"message-info-video"_q);
			const auto detail = video
				? u"2026-11-26 18:40:12 +02:00"_q
				: voice
				? Ovygram::Tr(u"Voice message", u"Голосовое сообщение")
				: u"16:00"_q;
			Check(text.contains(u"1842"_q) && text.contains(u"18:42:07"_q)
				&& text.contains(detail), "Copy details did not include the expected value.");
			if (video || voice) {
				Check(ByName(this, detail), "Media information is missing from the dialog.");
			}
			if (voice) {
				const auto caption = Ovygram::Tr(u"Media date", u"Дата медиа");
				Check(!ByName(this, caption) && !text.contains(caption),
					"Voice message details include a media date.");
			}
			if (height() == 360) {
				Check(Scrolls(this), "Message details should scroll in a short window.");
			}
		}
		if (_output.isEmpty()) {
			Click(this, Ovygram::Tr(u"Close", u"Закрыть"));
			_layers.finishAnimating();
			Check(!_layers.topShownLayer(), "Message information did not close.");
		}
	} else if (_scenario == u"diagnostics"_q) {
		const auto toggle = Ovygram::Tr(u"Send usage statistics and diagnostics", u"Отправлять статистику и диагностику");
		Click(this, toggle);
		Check(!_telemetryEnabled, "Diagnostics toggle did not disable telemetry.");
		Click(this, toggle);
		Check(_telemetryEnabled, "Diagnostics toggle did not re-enable telemetry.");
		const auto autoSafe = Ovygram::Tr(u"Auto plugin safe mode", u"Авто безопасный режим плагинов");
		Click(this, autoSafe);
		Check(!_listAutoSafeMode, "Toggling auto plugin safe mode off did not update state.");
		Click(this, autoSafe);
		Check(_listAutoSafeMode, "Toggling auto plugin safe mode on did not restore state.");
		Click(this, Ovygram::Tr(u"Copy installation ID", u"Скопировать ID установки"));
		Check(QGuiApplication::clipboard()->text() == SampleInstallationId, "Installation ID was not copied.");
		Click(this, Ovygram::Tr(u"Copy details for support", u"Скопировать сведения для поддержки"));
		const auto top = const_cast<Ui::LayerWidget*>(_layers.topShownLayer());
		Click(top, Ovygram::Tr(u"Copy", u"Скопировать"));
		_layers.finishAnimating();
		Check(QGuiApplication::clipboard()->text().contains(SampleInstallationId)
			&& QGuiApplication::clipboard()->text().contains(u"linux-x64"_q), "Support details were not copied.");
	} else if (_scenario == u"proxies"_q) {
		const auto resetApi = Ovygram::Tr(u"Reset route: Telegram requests", u"Сбросить маршрут: Запросы Telegram");
		const auto reset = dynamic_cast<Ui::RoundButton*>(ByName(this, resetApi));
		Check(reset && !reset->isDisabled(), "The assigned route cannot be reset.");
		Click(this, resetApi);
		Check(reset->isDisabled(), "Reset did not restore the default route.");
		Click(this, Ovygram::Tr(u"Reset all", u"Сбросить все"));
		const auto defaultReset = dynamic_cast<Ui::RoundButton*>(ByName(this,
			Ovygram::Tr(u"Reset route: Default proxy", u"Сбросить маршрут: Прокси по умолчанию")));
		Check(defaultReset && defaultReset->isDisabled(), "Reset all did not clear the routes.");
	} else if (_scenario == u"removal"_q) {
		const auto top = const_cast<Ui::LayerWidget*>(_layers.topShownLayer());
		const auto cancel = Ovygram::Tr(u"Cancel", u"Отмена");
		const auto remove = Ovygram::Tr(u"Remove", u"Удалить");
		const auto keep = Ovygram::Tr(u"Keep settings and data", u"Сохранить настройки и данные");
		Check(top && ByName(top, cancel) && ByName(top, remove) && ByName(top, keep),
			"Removal box controls are missing.");
		Click(top, keep);
		Click(top, remove);
		_layers.finishAnimating();
		Check(_removalChoice == u"keep"_q, "Removal checkbox did not preserve plugin data.");
		showRemoval();
		const auto second = const_cast<Ui::LayerWidget*>(_layers.topShownLayer());
		Click(second, remove);
		_layers.finishAnimating();
		Check(_removalChoice == u"delete"_q, "Removal default action did not delete plugin data.");
	} else if (_scenario == u"forward-accounts"_q || _scenario == u"forward-accounts-many"_q) {
		const auto top = const_cast<Ui::LayerWidget*>(_layers.topShownLayer());
		const auto mainAcc = Ovygram::Tr(u"Alexey", u"Алексей");
		const auto workAcc = Ovygram::Tr(u"Work", u"Работа");
		const auto workChat = Ovygram::Tr(u"Design Review", u"Дизайн-ревью");
		Check(top && ByName(top, mainAcc) && ByName(top, workAcc)
			&& ByName(top, u"George Viznyuk"_q),
			"Forward account switcher or initial account chats are missing.");
		Click(top, workAcc);
		Check(_forwardSelectedAccount == 202 && ByName(top, workChat)
			&& !ByName(top, u"George Viznyuk"_q),
			"Clicking another account avatar did not switch the target chat list.");
		Click(top, mainAcc);
		Check(_forwardSelectedAccount == 101 && ByName(top, u"George Viznyuk"_q),
			"Clicking the original account avatar did not restore its chat list.");
	} else if (_scenario == u"update-channel"_q || _scenario == u"update-channel-ready"_q) {
		const auto top = const_cast<Ui::LayerWidget*>(_layers.topShownLayer());
		const auto stable = Ovygram::UpdateChannelTitle(Ovygram::UpdateChannel::Stable);
		const auto beta = Ovygram::UpdateChannelTitle(Ovygram::UpdateChannel::Beta);
		const auto canary = Ovygram::UpdateChannelTitle(Ovygram::UpdateChannel::Canary);
		const auto save = Ovygram::Tr(u"Save", u"Сохранить");
		const auto cancel = Ovygram::Tr(u"Cancel", u"Отмена");
		Check(top && ByName(top, stable) && ByName(top, beta)
			&& ByName(top, canary) && ByName(top, save) && ByName(top, cancel),
			"Update channel controls are missing.");
		Click(top, canary);
		Click(top, save);
		_layers.finishAnimating();
		Check(_updateChannelChoice == Ovygram::UpdateChannel::Canary,
			"Update channel box did not save selected Canary channel.");
		showUpdateChannel(_scenario == u"update-channel-ready"_q);
	} else if (_scenario == u"list-after"_q) {
		const auto first = Ovygram::Tr(u"VLESS · Subscriptions (Windows)", u"VLESS · Подписки (Windows)");
		const auto wiki = Ovygram::Tr(u"What is this? (Wikipedia)", u"Что это? (Википедия)");
		const auto updatePrefix = Ovygram::Tr(u"Update · ", u"Обновить · ");
		const auto update = updatePrefix + wiki;
		const auto enableWiki = Ovygram::Tr(u"Enable %1", u"Включить %1").arg(wiki);
		const auto disableWiki = Ovygram::Tr(u"Disable %1", u"Отключить %1").arg(wiki);
		const auto button = ByName(_list, update);
		Check(ByName(_list, first), "A plugin is missing from the list.");
		Check(ByName(_list, Ovygram::Tr(u"Unverified", u"Не проверен"))
			&& ByName(_list, Ovygram::Tr(u"Verified", u"Проверен")),
			"A plugin trust badge is missing.");
		Check(ByName(_list, Ovygram::Tr(u"New version 1.0.2", u"Новая версия 1.0.2")) && button
			&& !ByName(_list, updatePrefix + first), "Update was offered for the wrong plugins.");
		const auto row = button->parentWidget();
		Check(row->childAt(button->mapToParent(button->rect().center())) == button,
			"The update button is covered by the row controls.");
		_listLaunchBlocked = true;
		buildPluginList();
		const auto start = dynamic_cast<Ui::SettingsButton*>(ByName(_list, enableWiki));
		const auto stop = dynamic_cast<Ui::SettingsButton*>(ByName(_list,
			Ovygram::Tr(u"Disable %1", u"Отключить %1").arg(first)));
		Check(start && start->isDisabled() && stop && !stop->isDisabled(),
			"Runtime recovery must prevent starting plugins and allow stopping them.");
		_listLaunchBlocked = false;
		buildPluginList();
		_listSearch->setFocus();
		const auto edit = _listSearch->rawTextEdit().get();
		QTest::keyClicks(edit, "wikipedia");
		Check(!ByName(_list, first) && ByName(_list, wiki), "Plugin ID search did not filter the list.");
		QTest::keyClick(edit, Qt::Key_A, Qt::ControlModifier);
		QTest::keyClicks(edit, "missing");
		Check(ByName(_list, Ovygram::Tr(u"No plugins found.", u"Плагины не найдены.")), "Empty search result is missing.");
		Click(_list, Ovygram::Tr(u"Clear search", u"Очистить поиск"));
		Check(ByName(_list, first), "Clearing search did not restore the list.");
		Click(_list, enableWiki);
		Check(ByName(_list, disableWiki), "The plugin did not start.");
		Click(_list, disableWiki);
		Check(ByName(_list, enableWiki), "The plugin did not stop.");
		Click(_list, update);
		Check(!_details && ByName(_list, Ovygram::Tr(u"Stopped · v1.0.2", u"Остановлен · v1.0.2"))
			&& !ByName(_list, update) && ByName(_list, enableWiki),
			"Update did not finish in the list or changed the toggle.");
		Click(_list, Ovygram::Tr(u"Check for updates", u"Проверить обновления"));
		Check(ByName(_list, Ovygram::Tr(
			u"Check completed. No new verified versions.",
			u"Проверка завершена. Новых проверенных версий нет.")),
			"Update check feedback is missing from the list.");
		Click(_list, first);
		Check(_details && ByName(_details, Ovygram::Tr(u"Remove plugin", u"Удалить плагин")),
			"Plugin details did not open.");
		Click(_details, Ovygram::Tr(u"Back", u"Назад"));
		Check(_list && ByName(_list, first), "Back did not return to the plugin list.");
	} else if (_scenario == u"safe-mode-startup"_q) {
		const auto top = const_cast<Ui::LayerWidget*>(_layers.topShownLayer());
		const auto disable = Ovygram::Tr(u"Disable", u"Отключить");
		Check(top && ByName(top, Ovygram::Tr(u"Safe mode is enabled", u"Включён безопасный режим"))
			&& ByName(top, disable),
			"Safe mode startup notice or Disable button is missing.");
		Click(top, disable);
		_layers.finishAnimating();
		QApplication::processEvents();
		Check(_list && ByName(_list, Ovygram::Tr(u"Resume plugins", u"Возобновить запуск плагинов")),
			"Clicking Disable did not redirect to the Plugins menu.");
	} else if (_scenario == u"list-recovery"_q) {
		const auto first = Ovygram::Tr(u"VLESS · Subscriptions (Windows)", u"VLESS · Подписки (Windows)");
		const auto wiki = Ovygram::Tr(u"What is this? (Wikipedia)", u"Что это? (Википедия)");
		const auto enableWiki = Ovygram::Tr(u"Enable %1", u"Включить %1").arg(wiki);
		const auto resume = Ovygram::Tr(u"Resume plugins", u"Возобновить запуск плагинов");
		Check(ByName(_list, Ovygram::Tr(u"Plugins are paused", u"Запуск плагинов приостановлен"))
			&& ByName(_list, resume),
			"Recovery banner or resume button is missing.");
		const auto startBefore = dynamic_cast<Ui::SettingsButton*>(ByName(_list, enableWiki));
		Check(startBefore && startBefore->isDisabled(),
			"Stopped plugins must stay disabled during recovery.");
		Click(_list, resume);
		Check(!ByName(_list, resume) && ByName(_list, first),
			"Resuming plugins did not dismiss the recovery notice.");
		const auto startAfter = dynamic_cast<Ui::SettingsButton*>(ByName(_list, enableWiki));
		Check(startAfter && !startAfter->isDisabled(),
			"Stopped plugins did not become toggleable after resuming.");
	} else if (_scenario == u"list-before"_q) {
		Check(ByName(_list, Ovygram::Tr(u"Share", u"Отправить"))
			&& ByName(_list, Ovygram::Tr(u"Remove", u"Удалить")),
			"The original card actions are missing.");
	} else if (_scenario.startsWith(u"install-"_q)) {
		const auto first = _scenario == u"install-new"_q || _scenario == u"install-long"_q;
		Check(bool(ByName(this, Ovygram::Tr(u"New version", u"Новая версия"))) == !first, "Unexpected version heading.");
		Check(ByName(this, Ovygram::Tr(u"Close", u"Закрыть")), "Installer has no close control.");
		Check(bool(Scrolls(this)) == (_scenario == u"install-long"_q), "Unexpected installer scrolling.");
		if (!first) {
			Check(ByName(this, Ovygram::Tr(u"Install separately", u"Установить отдельно")), "Secondary install action is missing.");
			Click(this, Ovygram::Tr(u"Update", u"Обновить"));
			Check(_installChoice == u"8e88c753"_q, "Update chose the wrong instance.");
		} else {
			Click(this, Ovygram::Tr(u"Install", u"Установить"));
			Check(_installChoice == u"install"_q, "Fresh install chose the wrong action.");
		}
		if (_actions.isEmpty()) {
			const auto fileDetails = Ovygram::Tr(u"File details", u"Подробности файла");
			Click(this, fileDetails);
			Check(ByName(this, u"ID: proxy_tunnel_windows"_q), "File details didn't expand.");
			Click(this, fileDetails);
		}
	} else {
		const auto enabled = _scenario != u"stopped"_q;
		Check(_details && (_details->scrollMaximum() > 0) == (_scenario == u"long"_q), "Unexpected settings scrolling.");
		if (enabled) {
			Click(this, Ovygram::Tr(u"Disable plugin", u"Отключить плагин"));
			Check(ByName(this, Ovygram::Tr(u"Stopped", u"Остановлен")), "The stop status didn't change.");
			Click(this, Ovygram::Tr(u"Enable plugin", u"Включить плагин"));
			Check(ByName(this, Ovygram::Tr(u"Running", u"Запущен")), "The start status didn't change.");
			Click(this, Ovygram::Tr(u"Open \"Proxy Tunnel\"", u"Открыть «Прокси-туннель»"));
			Check(ByName(this, Ovygram::Tr(u"Sample subscriptions section", u"Тестовый раздел подписок")),
				"Settings destination did not open.");
			const auto top = const_cast<Ui::LayerWidget*>(_layers.topShownLayer());
			Click(top, Ovygram::Tr(u"Close", u"Закрыть"));
			_layers.finishAnimating();
		}
	}
	qInfo("UI checks passed.");
}

void Preview::finish() {
	if (!_output.isEmpty()) {
		auto area = QRect();
		if (const auto top = _layers.topShownLayer()) {
			const auto topLeft = top->mapTo(this, QPoint());
			const auto padding = style::ConvertScale(22);
			area = QRect(topLeft, top->size()).adjusted(-padding, -padding, padding, padding).intersected(rect());
		}
		const auto pixmap = _captureWindow ? _captureWindow->grab() : area.isEmpty() ? grab() : grab(area);
		if (pixmap.isNull() || !pixmap.save(_output)) {
			qCritical().noquote() << "Could not save screenshot to" << _output;
			exitLater(1);
			return;
		}
		qInfo().noquote() << _output << pixmap.width() << "×" << pixmap.height();
	}
	// A separate SDK panel handles Close itself, so it can veto QApplication's quit event.
	exitLater(0);
}

} // namespace

namespace crl {

rpl::producer<> on_main_update_requests() {
	return UpdateRequests.events();
}

} // namespace crl

int main(int argc, char **argv) {
	if (qEnvironmentVariableIsEmpty("DISPLAY") && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
		&& qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}
	auto app = PreviewApplication(argc, argv);
	app.setApplicationName(u"Ovygram UI preview"_q);
	auto parser = QCommandLineParser();
	parser.setApplicationDescription(u"Open Ovygram UI with a temporary profile and sample data."_q);
	parser.addHelpOption();
	parser.addOptions({
		{ u"scenario"_q, u"list-before, list-after, list-recovery, safe-mode-startup, details, stopped, long, install-new, install-update, install-multiple, install-long, proxies, removal, update-channel, update-channel-ready, forward-accounts, forward-accounts-many, diagnostics, plugin-main-menu, plugin-main-menu-long, plugin-message-menu, profile-info-user, profile-info-group, profile-info-channel, message-info, message-info-protected, message-info-video, message-info-voice, stacked-drafts, stacked-drafts-menu."_q,
			u"name"_q, u"details"_q },
		{ u"lang"_q, u"Ovygram UI language code (e.g. en, ru, de)."_q, u"code"_q, u"en"_q },
		{ u"palette"_q, u"Apply a plain Telegram color palette."_q, u"file"_q },
		{ u"scale"_q, u"Ovygram UI scale in percent."_q, u"percent"_q, u"100"_q },
		{ u"width"_q, u"Preview desktop width."_q, u"pixels"_q, u"820"_q },
		{ u"height"_q, u"Preview desktop height."_q, u"pixels"_q, u"620"_q },
		{ u"screenshot"_q, u"Save a PNG and exit."_q, u"file"_q },
		{ u"click"_q, u"Activate a control by its accessible name before capture."_q, u"name"_q },
		{ u"check"_q, u"Exercise the selected built-in scenario and exit."_q },
		{ u"plugin-file"_q, u"Run a plugin package in the isolated preview host."_q, u"file"_q },
		{ u"menu"_q, u"Open a main-menu item from the plugin."_q, u"label"_q },
		{ u"setting"_q, u"Open a Button or Link by its settings key."_q, u"key"_q },
		{ u"dependencies"_q, u"Prepared plugin libraries installed into a directory."_q, u"directory"_q },
		{ u"python"_q, u"System CPython for the SDK host."_q, u"executable"_q, u"python3"_q },
	});
	parser.process(app);
	try {
		const auto scenario = parser.value(u"scenario"_q);
		const auto plugin = parser.value(u"plugin-file"_q);
		Ovygram::I18n::SetLanguage(parser.value(u"lang"_q));
		Check(QStringList{ u"list-before"_q, u"list-after"_q, u"list-recovery"_q, u"safe-mode-startup"_q, u"details"_q, u"stopped"_q, u"long"_q, u"install-new"_q, u"install-update"_q,
			u"install-multiple"_q, u"install-long"_q, u"proxies"_q, u"removal"_q, u"update-channel"_q, u"update-channel-ready"_q,
			u"forward-accounts"_q, u"forward-accounts-many"_q,
			u"diagnostics"_q, u"plugin-main-menu"_q, u"plugin-main-menu-long"_q, u"plugin-message-menu"_q,
			u"plugin-selection-text"_q, u"plugin-selection-messages"_q, u"plugin-selection-protected"_q,
			u"profile-info-user"_q, u"profile-info-group"_q, u"profile-info-channel"_q, u"profile-info-member"_q,
			u"message-info"_q, u"message-info-protected"_q, u"message-info-video"_q,
			u"message-info-voice"_q, u"stacked-drafts"_q, u"stacked-drafts-menu"_q,
			u"device"_q, u"keywords"_q, u"keyword-rules"_q, u"extra-features"_q, u"extra-features-linux"_q,
			u"extra-features-warning"_q, u"extra-features-forwarded-date"_q,
			u"history-start"_q, u"hidden-messages"_q, u"hidden-messages-menu"_q,
			u"inline-poll-results"_q, u"inline-poll-results-hidden"_q,
			u"settings-autosave"_q, u"settings-reset"_q }.contains(scenario), "Unknown preview scenario.");
		Check(!(parser.isSet(u"menu"_q) && parser.isSet(u"setting"_q)), "Choose --menu or --setting.");
		Check(!plugin.isEmpty() || !(parser.isSet(u"menu"_q) || parser.isSet(u"setting"_q)),
			"Use --plugin with --menu or --setting.");
		Check(!parser.isSet(u"check"_q) || plugin.isEmpty(), "--check applies to the built-in scenarios.");
		if (app.platformName() == u"offscreen"_q) {
			Check(parser.isSet(u"screenshot"_q) || parser.isSet(u"check"_q) || parser.isSet(u"click"_q),
				"Use --screenshot or --check when no graphical display is available.");
		}
		auto integration = Integration(argc, argv);
		auto queue = Ui::MainQueueProcessor();
		auto concurrentTimers = base::ConcurrentTimerEnvironment();
		auto animations = Ui::Animations::Manager();
		const auto ratio = std::clamp(int(std::ceil(app.devicePixelRatio())), 1, 3);
		style::SetDevicePixelRatio(ratio);
		const auto scale = parser.value(u"scale"_q).toInt();
		Check(scale >= style::kScaleMin && scale <= style::MaxScaleForRatio(ratio), "UI scale is unsupported.");
		style::SetScale(scale);
		style::internal::StartFonts();
		style::StartManager(scale);
		ApplyPalette(parser.value(u"palette"_q));
		Ui::Emoji::Init();
		auto preview = Preview(scenario, parser.value(u"screenshot"_q), parser.values(u"click"_q), parser.isSet(u"check"_q));
		preview.resize(std::clamp(parser.value(u"width"_q).toInt(), 420, 2400),
			std::clamp(parser.value(u"height"_q).toInt(), 360, 1800));
		preview.show();
		preview.start(plugin, parser.value(u"menu"_q), parser.value(u"setting"_q), parser.value(u"python"_q),
			parser.value(u"dependencies"_q));
		return app.exec();
	} catch (const std::exception &error) {
		qCritical("%s", error.what());
		return 1;
	}
}
