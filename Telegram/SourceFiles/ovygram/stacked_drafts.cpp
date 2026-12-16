#include "ovygram/stacked_drafts.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/event_filter.h"
#include "base/random.h"
#include "chat_helpers/message_field.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/components/ephemeral_messages.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/stickers/data_custom_emoji.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_helpers.h"
#include "history/view/history_view_schedule_box.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "menu/menu_send.h"
#include "ovygram/extra_features.h"
#include "ovygram/i18n.h"
#include "storage/storage_account.h"
#include "ui/controls/send_button.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_chat_helpers.h"

#include <QtCore/QDataStream>

namespace Ovygram {
namespace {

constexpr auto kStorageVersion = quint32(2);

void WriteWebPage(QDataStream &stream, const Data::WebPageDraft &page) {
	const auto flags = quint8(
		(page.forceLargeMedia ? 1 : 0)
		| (page.forceSmallMedia ? 2 : 0)
		| (page.invert ? 4 : 0)
		| (page.manual ? 8 : 0)
		| (page.removed ? 16 : 0));
	stream << quint64(page.id) << page.url << flags;
}

Data::WebPageDraft ReadWebPage(QDataStream &stream) {
	auto id = quint64();
	auto url = QString();
	auto flags = quint8();
	stream >> id >> url >> flags;
	return {
		.id = WebPageId(id),
		.url = std::move(url),
		.forceLargeMedia = (flags & 1) != 0,
		.forceSmallMedia = (flags & 2) != 0,
		.invert = (flags & 4) != 0,
		.manual = (flags & 8) != 0,
		.removed = (flags & 16) != 0,
	};
}

void WriteReply(QDataStream &stream, const FullReplyTo &reply) {
	stream << quint64(reply.messageId.peer.value) << qint64(reply.messageId.msg.bare)
		<< quint64(reply.storyId.peer.value) << qint32(reply.storyId.story)
		<< reply.quote.text
		<< TextUtilities::SerializeTags(TextUtilities::ConvertEntitiesToTextTags(reply.quote.entities))
		<< qint32(reply.quoteOffset) << qint32(reply.todoItemId) << reply.pollOption;
}

FullReplyTo ReadReply(QDataStream &stream) {
	auto peer = quint64(), storyPeer = quint64();
	auto message = qint64();
	auto story = qint32(), offset = qint32(), todo = qint32();
	auto quote = QString();
	auto tags = QByteArray(), option = QByteArray();
	stream >> peer >> message >> storyPeer >> story >> quote >> tags >> offset >> todo >> option;
	return {
		.messageId = { PeerId(peer), MsgId(message) },
		.quote = { quote, TextUtilities::ConvertTextTagsToEntities(
			TextUtilities::DeserializeTags(tags, quote.size())) },
		.storyId = { PeerId(storyPeer), story },
		.quoteOffset = offset,
		.todoItemId = todo,
		.pollOption = std::move(option),
	};
}

} // namespace

StackedDrafts::StackedDrafts(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		const style::InputField &fieldStyle,
		Fn<PeerData*()> sendAs)
: _controller(controller)
, _sendAs(std::move(sendAs))
, _payment(std::make_unique<SendPaymentHelper>())
, _view(parent, StackedDraftsView::Style{
	.field = &fieldStyle,
	.close = &st::historyReplyCancel,
	.createSend = [](QWidget *parent) {
		return Ui::CreateChild<Ui::SendButton>(parent, st::historySend);
	},
	.sendPadding = st::historySendPadding,
}, StackedDraftsView::Actions{
	.initField = [=](not_null<Ui::InputField*> field) {
		InitMessageField(controller, field, [=](not_null<DocumentData*> document) {
			return _thread && Data::AllowEmojiWithoutPremium(_thread->peer(), document);
		});
		field->setSubmitSettings(Core::App().settings().sendSubmitWay());
		field->setEditLinkCallback(DefaultEditLinkCallback(controller->uiShow(), field));
	},
	.initSend = [=](quint64 id, not_null<Ui::AbstractButton*> button) {
		setupSendMenu(id, button);
	},
	.changed = [=](quint64 id, const TextWithTags &text) { changeText(id, text); },
	.send = [=](quint64 id) { send(id, {}); },
	.discard = [=](quint64 id) { remove(id); },
	.clearReply = [=](quint64 id) { changeReply(id, {}); },
}) {
}

StackedDrafts::~StackedDrafts() = default;

not_null<StackedDraftsView*> StackedDrafts::view() const {
	return _view.data();
}

void StackedDrafts::setThread(Data::Thread *thread) {
	if (_thread.get() == thread && (thread || _key.isEmpty())) return;
	_thread = thread ? base::make_weak(thread) : base::weak_ptr<Data::Thread>();
	_view->reset();
	_key = thread
		? ("ovygram.stacked-drafts/" + QByteArray::number(quint64(thread->peer()->id.value))
			+ '/' + QByteArray::number(thread->topicRootId().bare)
			+ '/' + QByteArray::number(quint64(thread->monoforumPeerId().value)))
		: QByteArray();
	for (const auto &entry : read()) {
		_view->add(entry.id, entry.draft.textWithTags, preview(entry.draft.reply), anim::type::instant);
		resolvePreview(entry.id, entry.draft.reply);
	}
}

auto StackedDrafts::read() const -> std::vector<Entry> {
	if (!_thread || _key.isEmpty()) return {};
	const auto data = _controller->session().local().readPref<QByteArray>(_key.toStdString());
	if (data.isEmpty()) return {};
	auto stream = QDataStream(data);
	stream.setVersion(QDataStream::Qt_5_15);
	auto version = quint32(), count = quint32();
	stream >> version >> count;
	if ((version != 1 && version != kStorageVersion)
		|| count > quint32(data.size()) / sizeof(quint64)) return {};
	auto result = std::vector<Entry>();
	result.reserve(count);
	for (auto i = quint32(); i != count; ++i) {
		auto entry = Entry();
		auto tags = QByteArray();
		auto &text = entry.draft.textWithTags;
		stream >> entry.id >> text.text >> tags;
		text.tags = TextUtilities::DeserializeTags(tags, text.text.size());
		entry.draft.reply = ReadReply(stream);
		entry.draft.reply.topicRootId = _thread->topicRootId();
		entry.draft.reply.monoforumPeerId = _thread->monoforumPeerId();
		if (version >= 2) {
			entry.draft.webpage = ReadWebPage(stream);
		}
		if (stream.status() != QDataStream::Ok || !entry.id) return {};
		result.push_back(std::move(entry));
	}
	return result;
}

void StackedDrafts::write(const std::vector<Entry> &entries) {
	auto &storage = _controller->session().local();
	const auto key = _key.toStdString();
	if (entries.empty()) {
		storage.clearPref(key);
		return;
	}
	auto data = QByteArray();
	auto stream = QDataStream(&data, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_15);
	stream << kStorageVersion << quint32(entries.size());
	for (const auto &entry : entries) {
		const auto &draft = entry.draft;
		stream << entry.id << draft.textWithTags.text
			<< TextUtilities::SerializeTags(draft.textWithTags.tags);
		WriteReply(stream, draft.reply);
		WriteWebPage(stream, draft.webpage);
	}
	storage.writePref<QByteArray>(key, std::move(data));
}

DraftReplyPreview StackedDrafts::preview(const FullReplyTo &reply) const {
	if (!reply.replying()) return {};
	const auto item = _controller->session().data().message(reply.messageId);
	return {
		.name = item ? item->author()->name() : Tr(u"Reply", u"Ответ"),
		.text = !reply.quote.text.isEmpty()
			? reply.quote.text
			: item ? item->originalText().text
			: Tr(u"Message", u"Сообщение"),
	};
}

void StackedDrafts::resolvePreview(quint64 id, const FullReplyTo &reply) {
	const auto itemId = reply.messageId;
	if (!IsServerMsgId(itemId.msg) || !itemId.peer) return;
	const auto field = _view->field(id);
	auto &session = _controller->session();
	if (!field || session.data().message(itemId)) return;
	session.api().requestMessageData(
		session.data().peer(itemId.peer), itemId.msg, crl::guard(field, [=] {
			const auto entries = read();
			const auto it = ranges::find(entries, id, &Entry::id);
			if (it != end(entries) && it->draft.reply.messageId == itemId) {
				_view->setReply(id, preview(it->draft.reply));
			}
		}));
}

void StackedDrafts::setupSendMenu(quint64 id, not_null<Ui::AbstractButton*> button) {
	const auto menu = button->lifetime().make_state<base::unique_qptr<Ui::PopupMenu>>();
	base::install_event_filter(button, [=](not_null<QEvent*> event) {
		if (event->type() != QEvent::ContextMenu || !_thread || button->isDisabled()) {
			return base::EventFilterResult::Continue;
		}
		const auto entries = read();
		const auto it = ranges::find(entries, id, &Entry::id);
		if (it == end(entries)) return base::EventFilterResult::Continue;
		const auto peer = _thread->peer();
		if (_controller->session().ephemeralMessages().isEphemeralBotReply(it->draft.reply.messageId)) {
			return base::EventFilterResult::Continue;
		}
		const auto type = peer->starsPerMessageChecked()
			? SendMenu::Type::SilentOnly
			: peer->isSelf()
			? SendMenu::Type::Reminder
			: HistoryView::CanScheduleUntilOnline(peer)
			? SendMenu::Type::ScheduledToUser
			: SendMenu::Type::Scheduled;
		*menu = base::make_unique_q<Ui::PopupMenu>(button, st::popupMenuWithIcons);
		const auto show = _controller->uiShow();
		const auto callback = SendMenu::DefaultCallback(show, crl::guard(button, [=](Api::SendOptions options) {
			send(id, options);
		}));
		if (SendMenu::FillSendMenu(menu->get(), show, {
			.type = type,
			.barePeerId = peer->id.value,
			.bareTopicRootId = _thread->topicRootId().bare,
		}, callback) != SendMenu::FillMenuResult::Prepared) {
			return base::EventFilterResult::Continue;
		}
		(*menu)->popupPrepared();
		return base::EventFilterResult::Cancel;
	});
}

void StackedDrafts::add(Data::Draft draft, Fn<int()> clearPrimary) {
	if (!_thread || draft.textWithTags.text.trimmed().isEmpty()) return;
	auto entries = read();
	auto id = quint64();
	do {
		id = base::RandomValue<quint64>();
	} while (!id || ranges::contains(entries, id, &Entry::id));
	entries.push_back({ id, std::move(draft) });
	write(entries);
	const auto initialHeight = clearPrimary();
	const auto &saved = entries.back().draft;
	_view->add(id, saved.textWithTags, preview(saved.reply), anim::type::normal, initialHeight);
	resolvePreview(id, saved.reply);
}

void StackedDrafts::changeText(quint64 id, const TextWithTags &text) {
	auto entries = read();
	const auto it = ranges::find(entries, id, &Entry::id);
	if (it == end(entries)) return;
	it->draft.textWithTags = text;
	if (!it->draft.webpage.manual
		&& !it->draft.webpage.url.isEmpty()
		&& !text.text.contains(it->draft.webpage.url)) {
		it->draft.webpage.url.clear();
		it->draft.webpage.id = 0;
	}
	write(entries);
}

bool StackedDrafts::changeReply(quint64 id, FullReplyTo reply) {
	auto entries = read();
	const auto it = ranges::find(entries, id, &Entry::id);
	if (it == end(entries)) return false;
	it->draft.reply = std::move(reply);
	write(entries);
	_view->setReply(id, preview(it->draft.reply));
	resolvePreview(id, it->draft.reply);
	return true;
}

bool StackedDrafts::replyToFocused(FullReplyTo reply) {
	const auto id = _view->focusedDraft();
	return id && changeReply(id, std::move(reply));
}

void StackedDrafts::remove(quint64 id) {
	auto entries = read();
	const auto it = ranges::find(entries, id, &Entry::id);
	if (it != end(entries)) {
		entries.erase(it);
		write(entries);
	}
	_view->remove(id);
}

void StackedDrafts::send(quint64 id, Api::SendOptions options) {
	if (!_thread) return;
	const auto field = _view->field(id);
	if (!field) return;
	const auto entries = read();
	const auto it = ranges::find(entries, id, &Entry::id);
	if (it == end(entries)) {
		_view->remove(id);
		return;
	}
	auto text = field->getTextWithAppliedMarkdown();
	if (text.text.trimmed().isEmpty()) return;
	auto action = Api::SendAction(_thread.get(), options);
	action.replyTo = it->draft.reply;
	action.options.sendAs = _sendAs();
	action.options.suggest = {};
	action.clearDraft = false;
	action.stackedDraft = true;
	auto message = Api::MessageToSend(action);
	message.textWithTags = std::move(text);
	message.webPage = it->draft.webpage;
	if (ExtraFeatureEnabled(ExtraFeature::NoPreview)) {
		message.webPage.removed = true;
	}
	const auto ephemeral = _controller->session().ephemeralMessages().wouldSend(message);
	if (options.scheduled && ephemeral) {
		_controller->showToast(tr::lng_ephemeral_cant_schedule(tr::now));
		return;
	}
	auto request = SendingErrorRequest{
		.topicRootId = _thread->topicRootId(),
		.text = &message.textWithTags,
		.ignoreSlowmodeCountdown = (options.scheduled != 0),
		.ignoreRestrictions = ephemeral,
	};
	request.messagesCount = ComputeSendingMessagesCount(action.history, request);
	if (const auto error = GetErrorForSending(_thread.get(), request)) {
		Data::ShowSendErrorToast(_controller, _thread->peer(), error);
		return;
	}
	if (!ephemeral && !_payment->check(
			_controller, _thread->peer(), action.options, request.messagesCount,
			crl::guard(field, [=](int approved) {
				auto paid = options;
				paid.starsApproved = approved;
				send(id, paid);
			}))) {
		return;
	}
	if (_controller->session().api().sendMessage(std::move(message))) {
		remove(id);
	}
}

} // namespace Ovygram
