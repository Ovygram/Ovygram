#pragma once

#include "ovygram/i18n_rpl.h"
#include "ui/ui_utility.h"
#include "styles/style_boxes.h"
#include "styles/style_widgets.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"

#include <QtCore/QFile>
#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QLibrary>
#include <QtCore/QMap>
#include <QtCore/QTimer>

namespace Ovygram::SecretChats {

// The TDLib client has its own authorization, updates and encrypted database.
// No secret message, key or login field passes through the plugin bridge.
struct Config {
	QString library;
	QByteArray sha256;
	QString directory;
	QByteArray key;
	int apiId = 0;
	QString apiHash;
	qint64 userId = 0;
	QString phone;
	bool test = false;
};

class Client final {
public:
	using Object = QJsonObject;

	Client(not_null<Ui::GenericBox*> box, Config config)
	: _config(std::move(config))
	, _library(_config.library) {
		box->setTitle(TrValue(u"Secret chats · TDLib"_q, u"Секретные чаты · TDLib"_q));
		box->setWidth(style::ConvertScale(455));
		_status = box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(
			u"Separate Telegram session on this computer. Only text messages are supported. Keep this panel open to receive updates."_q,
			u"Отдельный сеанс Telegram на компьютере. Поддерживаются текстовые сообщения. Для получения обновлений оставьте панель открытой."_q), st::boxLabel));
		_content = box->addRow(object_ptr<Ui::FlatLabel>(box, QString(), st::boxLabel));
		const auto wrap = box->addRow(object_ptr<Ui::RpWidget>(box));
		_password = Ui::CreateChild<Ui::PasswordInput>(wrap, st::defaultInputField,
			TrValue(u"Login code or password"_q, u"Код входа или пароль"_q));
		wrap->resize(wrap->width(), st::defaultInputField.heightMin);
		wrap->widthValue() | rpl::on_next([this](int width) {
			_password->resize(width, _password->height());
		}, wrap->lifetime());
		_field = box->addRow(object_ptr<Ui::InputField>(box, st::defaultInputField,
			Ui::InputField::Mode::NoNewlines, TrValue(u"@username, list number or message"_q,
				u"@имя, номер из списка или сообщение"_q)));
		_password->hide();
		_field->hide();
		box->addButton(TrValue(u"Continue"_q, u"Продолжить"_q), [this] { submit(); });
		box->addButton(TrValue(u"Back"_q, u"Назад"_q), [this] {
			if (_ready && _current) {
				send({ {"@type", "closeChat"}, {"chat_id", _current} });
				_current = 0;
				list();
			}
		});
		box->addButton(TrValue(u"Close"_q, u"Закрыть"_q), [=] { box->closeBox(); });
		QObject::connect(&_timer, &QTimer::timeout, [this] { poll(); });
	}

	~Client() {
		_timer.stop();
		if (_client) {
			_destroy(_client);
		}
	}

	void submit() {
		if (!_client && !_ready) {
			start();
			return;
		}
		if (!_ready) {
			const auto value = _password->getLastText();
			if (value.isEmpty()) return;
			_password->setText(QString());
			if (_auth == "authorizationStateWaitCode") {
				send({ {"@type", "checkAuthenticationCode"}, {"code", value} });
			} else if (_auth == "authorizationStateWaitPassword") {
				send({ {"@type", "checkAuthenticationPassword"}, {"password", value} });
			}
			return;
		}
		const auto text = _field->getLastText().trimmed();
		if (text.isEmpty()) return;
		if (_current) {
			if (!writable()) return;
			send({ {"@type", "sendMessage"}, {"chat_id", _current},
				{"input_message_content", Object{
					{"@type", "inputMessageText"}, {"text", Object{
						{"@type", "formattedText"}, {"text", text} }},
					{"link_preview_options", Object{
						{"@type", "linkPreviewOptions"}, {"is_disabled", true} }} }} });
		} else if (text.startsWith('@') && text.size() > 1) {
			send({ {"@type", "searchPublicChat"}, {"username", text.mid(1)}, {"@extra", "resolve"} });
		} else {
			const auto index = text.toInt() - 1;
			if (index < 0 || index >= _order.size()) {
				_field->showError();
				return;
			}
			select(_order[index]);
		}
		_field->setText(QString());
	}

	void receive(const Object &event) {
		const auto type = event.value("@type").toString();
		const auto extra = event.value("@extra").toString();
		if (type == "updateAuthorizationState") {
			authorize(event.value("authorization_state").toObject().value("@type").toString());
		} else if (type == "user" && extra == "self") {
			if (event.value("id").toInteger() != _config.userId) {
				_status->setText(Tr(u"Different account. Signing out.", u"Другой аккаунт. Завершаем сеанс."));
				send({ {"@type", "logOut"} });
				return;
			}
			_ready = true;
			_field->show();
			list();
			send({ {"@type", "loadChats"}, {"limit", 100}, {"@extra", "load"} });
		} else if (type == "ok" && extra == "load" && _ready) {
			send({ {"@type", "loadChats"}, {"limit", 100}, {"@extra", "load"} });
		} else if (type == "updateSecretChat") {
			const auto chat = event.value("secret_chat").toObject();
			_secrets[chat.value("id").toInt()] = chat;
			if (_ready && _current) header();
		} else if (type == "updateNewChat" || type == "chat") {
			const auto chat = (type == "chat") ? event : event.value("chat").toObject();
			const auto kind = chat.value("type").toObject();
			const auto id = chat.value("id").toInteger();
			if (extra == "resolve" && _ready) {
				if (kind.value("@type") == "chatTypePrivate") {
					send({ {"@type", "createNewSecretChat"}, {"user_id", kind.value("user_id")},
						{"@extra", "create"} });
				} else {
					_field->showError();
				}
			} else if (kind.value("@type") == "chatTypeSecret") {
				if (!_chats.contains(id)) _order.push_back(id);
				_chats[id] = chat;
				if (_ready && extra == "create") select(id);
				else if (_ready && !_current) list();
			}
		} else if (type == "messages" && _current && extra == QString::number(_current)) {
			QStringList lines;
			QJsonArray read;
			for (const auto &entry : event.value("messages").toArray()) {
				const auto message = entry.toObject();
				if (message.value("chat_id").toInteger() != _current) continue;
				const auto content = message.value("content").toObject();
				if (content.value("@type") != "messageText") continue;
				const auto text = content.value("text").toObject().value("text").toString();
				const auto outgoing = message.value("is_outgoing").toBool();
				lines.prepend((outgoing ? Tr(u"You · ", u"Вы · ") : u"› "_q) + text);
				if (!outgoing && message.value("id").toInteger() > _read.value(_current)) {
					read.append(message.value("id"));
				}
			}
			_content->setText(lines.join(u"\n"_q));
			if (!read.isEmpty()) {
				_read[_current] = read.first().toInteger();
				send({ {"@type", "viewMessages"}, {"chat_id", _current},
					{"message_ids", read}, {"force_read", true} });
			}
		} else if (type == "updateNewMessage" || type == "updateMessageSendSucceeded"
				|| type == "updateDeleteMessages" || type == "updateMessageContent") {
			const auto id = event.value("message").toObject().value("chat_id")
				.toInteger(event.value("chat_id").toInteger());
			if (_current && id == _current) history();
		} else if ((type == "error" && extra != "load") || type == "updateMessageSendFailed") {
			_status->setText(Tr(u"Request failed. Check the input and connection.",
				u"Ошибка запроса. Проверьте ввод и подключение."));
		}
	}

private:
	void start() {
		QFile library(_config.library);
		QCryptographicHash hash(QCryptographicHash::Sha256);
		if (_config.sha256.isEmpty() || !library.open(QIODevice::ReadOnly)
				|| !hash.addData(&library) || hash.result().toHex() != _config.sha256) {
			_status->setText(Tr(u"A build with verified TDLib is required.",
				u"Нужна сборка с проверенной библиотекой TDLib."));
			return;
		}
		const auto create = reinterpret_cast<void*(*)()>(_library.resolve("td_json_client_create"));
		_destroy = reinterpret_cast<void(*)(void*)>(_library.resolve("td_json_client_destroy"));
		_send = reinterpret_cast<void(*)(void*, const char*)>(_library.resolve("td_json_client_send"));
		_receive = reinterpret_cast<const char*(*)(void*, double)>(_library.resolve("td_json_client_receive"));
		if (!create || !_destroy || !_send || !_receive || !(_client = create())) {
			_status->setText(Tr(u"TDLib failed to load", u"Не удалось загрузить TDLib"));
			return;
		}
		_timer.start(120);
		send({ {"@type", "getAuthorizationState"} });
	}

	void send(const Object &query) {
		if (_client) _send(_client, QJsonDocument(query).toJson(QJsonDocument::Compact).constData());
	}
	void poll() {
		for (auto i = 0; i < 100; ++i) {
			const auto data = _receive(_client, 0.);
			if (!data) break;
			receive(QJsonDocument::fromJson(data).object());
		}
	}
	void authorize(const QString &state) {
		_auth = state;
		_password->hide();
		if (state == "authorizationStateWaitTdlibParameters") {
			send({ {"@type", "setTdlibParameters"}, {"api_id", _config.apiId},
				{"api_hash", _config.apiHash}, {"database_directory", _config.directory},
				{"database_encryption_key", QString::fromLatin1(_config.key.toBase64())},
				{"use_test_dc", _config.test}, {"use_file_database", true},
				{"use_message_database", true}, {"use_chat_info_database", true},
				{"use_secret_chats", true}, {"system_language_code", I18n::UiLanguage()},
				{"device_model", "Ovygram Desktop"}, {"application_version", "1.0"} });
		} else if (state == "authorizationStateWaitPhoneNumber") {
			send({ {"@type", "setAuthenticationPhoneNumber"}, {"phone_number", _config.phone} });
		} else if (state == "authorizationStateWaitCode" || state == "authorizationStateWaitPassword") {
			_status->setText(state == "authorizationStateWaitCode"
				? Tr(u"Enter the Telegram code", u"Введите код из Telegram")
				: Tr(u"Enter the two-step verification password", u"Введите облачный пароль"));
			_password->show();
			_password->setFocusFast();
		} else if (state == "authorizationStateReady") {
			send({ {"@type", "getMe"}, {"@extra", "self"} });
		} else {
			_ready = false;
			_content->setText(QString());
			_status->setText(Tr(u"This login step is unavailable", u"Этот этап входа недоступен"));
		}
	}
	void list() {
		_field->setText(QString());
		_status->setText(Tr(u"Enter a number to open a chat or @username to start one.",
			u"Введите номер чата из списка или @имя для нового чата."));
		QStringList lines;
		auto index = 0;
		for (const auto id : _order) {
			lines.append(QString::number(++index) + u" · "_q + _chats[id].value("title").toString());
		}
		_content->setText(lines.join(u"\n"_q));
	}
	void select(qint64 id) {
		_current = id;
		_content->setText(QString());
		header();
		send({ {"@type", "openChat"}, {"chat_id", id} });
		history();
	}
	void history() {
		send({ {"@type", "getChatHistory"}, {"chat_id", _current}, {"limit", 30},
			{"@extra", QString::number(_current)} });
	}
	Object secret() const {
		return _secrets.value(_chats.value(_current).value("type").toObject().value("secret_chat_id").toInt());
	}
	bool writable() const {
		return secret().value("state").toObject().value("@type") == "secretChatStateReady";
	}
	void header() {
		const auto fingerprint = QByteArray::fromBase64(secret().value("key_hash").toString().toLatin1());
		_status->setText(_chats[_current].value("title").toString() + u"\n"_q
			+ (writable() ? Tr(u"Key · ", u"Ключ · ") + QString::fromLatin1(fingerprint.toHex(' '))
				: Tr(u"Pending or closed", u"Ожидает подтверждения или закрыт")));
	}

	Config _config;
	QLibrary _library;
	void *_client = nullptr;
	void (*_send)(void*, const char*) = nullptr;
	void (*_destroy)(void*) = nullptr;
	const char *(*_receive)(void*, double) = nullptr;
	QTimer _timer;
	Ui::FlatLabel *_status = nullptr;
	Ui::FlatLabel *_content = nullptr;
	Ui::InputField *_field = nullptr;
	Ui::PasswordInput *_password = nullptr;
	QString _auth;
	bool _ready = false;
	qint64 _current = 0;
	QList<qint64> _order;
	QMap<int, Object> _secrets;
	QMap<qint64, Object> _chats;
	QMap<qint64, qint64> _read;
};

} // namespace Ovygram::SecretChats
