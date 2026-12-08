#include "ovygram/message_info.h"

#include "api/api_common.h"
#include "base/unixtime.h"
#include "core/file_location.h"
#include "data/components/scheduled_messages.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_forum_topic.h"
#include "data/data_media_types.h"
#include "data/data_message_reaction_id.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_helpers.h"
#include "main/main_session.h"
#include "ovygram/details_view.h"
#include "ovygram/i18n.h"
#include "ovygram/media_metadata.h"
#include "ovygram/protected_ui.h"
#include "storage/file_download.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "window/window_session_controller.h"

#include <QtCore/QDateTime>

#include <numeric>

namespace Ovygram {
namespace {

[[nodiscard]] bool CanShowMessageInfo(HistoryItem *item) {
	return item && !item->isEmpty() && !item->isSponsored()
		&& !item->isFakeHistoryItem()
		&& (item->isHistoryEntry() || item->isScheduled());
}

[[nodiscard]] QString PeerIdText(PeerId id) {
	return QString::number(id.value & PeerId::kChatTypeMask);
}

[[nodiscard]] QString DateText(TimeId date) {
	return base::unixtime::parse(date).toString(u"yyyy-MM-dd HH:mm:ss t"_q);
}

using MediaDateRow = std::pair<QString, QString>;

[[nodiscard]] MediaDateRow MediaDateStatus(QStringView en, QStringView ru) {
	return { Tr(u"Media date", u"Дата медиа"), Tr(en, ru) };
}

[[nodiscard]] MediaDateRow DescribeMediaDate(MediaDate date) {
	switch (date.kind) {
	case MediaDate::Kind::Recorded:
		return { Tr(u"Recording date", u"Дата записи"), std::move(date.value) };
	case MediaDate::Kind::Created:
		return { Tr(u"Media creation date", u"Дата создания медиа"), std::move(date.value) };
	case MediaDate::Kind::Tagged:
		return { Tr(u"Date in media tags", u"Дата в тегах медиа"), std::move(date.value) };
	case MediaDate::Kind::Missing:
		return MediaDateStatus(u"No date in the file", u"В файле нет даты");
	case MediaDate::Kind::Unreadable:
		return MediaDateStatus(u"Could not read the file", u"Не удалось прочитать файл");
	}
	Unexpected("Media date kind.");
}

[[nodiscard]] bool CanReadMediaDate(not_null<DocumentData*> document) {
	if (document->isVoiceMessage() || document->forbidsFileSave()) {
		return false;
	}
	const auto mime = document->mimeString();
	return document->isVideoMessage() || document->isVideoFile()
		|| document->isAudioFile()
		|| mime.startsWith(u"video/"_q, Qt::CaseInsensitive)
		|| mime.startsWith(u"audio/"_q, Qt::CaseInsensitive);
}

[[nodiscard]] rpl::producer<MediaDateRow> MessageMediaDate(
		not_null<DocumentData*> document,
		FullMsgId id) {
	return rpl::make_producer<MediaDateRow>([=](auto consumer) {
		auto lifetime = rpl::lifetime();
		const auto reading = lifetime.make_state<bool>(false);
		const auto media = document->createMediaView();
		const auto downloading = [] {
			return MediaDateStatus(u"Downloading media…", u"Медиа загружается…");
		};
		const auto update = [=] {
			if (*reading) {
				return;
			}
			const auto bytes = media->bytes();
			const auto location = bytes.isEmpty()
				? document->location(true)
				: Core::FileLocation();
			if (!bytes.isEmpty() || (!location.isEmpty() && !location.inMediaCache())) {
				*reading = true;
				consumer.put_next(MediaDateStatus(u"Reading the file…", u"Читаем файл…"));
				crl::async([=] {
					auto result = MediaDate();
					if (!bytes.isEmpty()) {
						result = ReadMediaDate(QString(), bytes);
					} else if (location.accessEnable()) {
						const auto guard = gsl::finally([&] { location.accessDisable(); });
						result = ReadMediaDate(location.name(), QByteArray());
					}
					crl::on_main([consumer, result = std::move(result)]() mutable {
						consumer.put_next(DescribeMediaDate(std::move(result)));
						consumer.put_done();
					});
				});
			} else if (document->loading()) {
				consumer.put_next(downloading());
			} else if (document->status == FileDownloadFailed) {
				consumer.put_next(MediaDateStatus(u"Could not download the media",
					u"Не удалось загрузить медиа"));
			} else {
				consumer.put_next(MediaDateStatus(u"Download the media in chat to check",
					u"Загрузите медиа в чате, чтобы проверить дату"));
			}
		};
		document->owner().documentLoadProgress() | rpl::filter([=](auto changed) {
			return changed == document && !changed->loading();
		}) | rpl::on_next(update, lifetime);
		update();
		// The normal loader can read small files in memory without exporting a copy.
		if (!*reading && !document->loading() && !document->cancelled()
			&& document->status == FileReady && document->hasRemoteLocation()
			&& !document->uploading() && document->size > 0
			&& document->size <= Storage::kMaxFileInMemory) {
			document->save(id, QString());
			if (document->loading()) {
				consumer.put_next(downloading());
			}
		}
		return lifetime;
	});
}

[[nodiscard]] QString MediaType(not_null<Data::Media*> media) {
	if (const auto document = media->document()) {
		if (document->isVoiceMessage()) return Tr(u"Voice message", u"Голосовое сообщение");
		if (document->isVideoMessage()) return Tr(u"Video message", u"Видеосообщение");
		if (document->sticker()) return Tr(u"Sticker", u"Стикер");
		if (document->isAnimation()) return Tr(u"Animation", u"Анимация");
		if (document->isVideoFile()) return Tr(u"Video", u"Видео");
		if (document->isAudioFile()) return Tr(u"Audio", u"Аудио");
		return Tr(u"File", u"Файл");
	}
	if (media->photo()) return Tr(u"Photo", u"Фото");
	if (media->webpage()) return Tr(u"Link preview", u"Предпросмотр ссылки");
	if (media->sharedContact()) return Tr(u"Contact", u"Контакт");
	if (media->call()) return Tr(u"Call", u"Звонок");
	if (media->location()) return Tr(u"Location", u"Геопозиция");
	if (media->poll()) return Tr(u"Poll", u"Опрос");
	if (media->todolist()) return Tr(u"Checklist", u"Список задач");
	if (media->storyId()) return Tr(u"Story", u"История");
	return Tr(u"Attachment", u"Вложение");
}

[[nodiscard]] MessageInfo CollectMessageInfo(
		not_null<HistoryItem*> item,
		bool allowCopy) {
	const auto peer = item->history()->peer;
	auto result = MessageInfo{ .allowCopy = allowCopy };
	const auto add = [&](QStringView en, QStringView ru, QString value) {
		if (!value.isEmpty()) {
			result.rows.emplace_back(Tr(en, ru), std::move(value));
		}
	};
	const auto addId = [&](QStringView en, QStringView ru, auto value) {
		add(en, ru, QString::number(value));
	};
	const auto scheduled = item->isScheduled();
	if (IsServerMsgId(item->id)) {
		addId(u"Message ID", u"ID сообщения", item->id.bare);
	} else if (scheduled && !item->isSending() && !item->hasFailed()) {
		const auto id = item->history()->session().scheduledMessages().lookupId(item);
		addId(u"Message ID", u"ID сообщения", id.bare);
	} else {
		addId(u"Local message ID", u"Локальный ID сообщения", item->id.bare);
	}
	if (item->hasFailed()) {
		add(u"Status", u"Статус", Tr(u"Sending failed", u"Не удалось отправить"));
	} else if (item->isSending()) {
		add(u"Status", u"Статус", Tr(u"Sending", u"Отправляется"));
	}
	add(u"Chat", u"Чат", peer->name());
	add(u"Chat ID", u"ID чата", PeerIdText(peer->id));
	const auto sender = item->author();
	add(u"Sender", u"Отправитель", sender->name());
	add(u"Sender ID", u"ID отправителя", PeerIdText(sender->id));
	if (const auto signedBy = item->Get<HistoryMessageSigned>()) {
		if (!signedBy->isAnonymousRank) {
			add(u"Signature", u"Подпись", signedBy->author);
		}
	}
	if (const auto date = item->date()) {
		if (scheduled) {
			add(u"Scheduled for", u"Запланировано на",
				(date == Api::kScheduledUntilOnlineTimestamp)
				? Tr(u"When online", u"Когда получатель будет онлайн")
				: DateText(date));
		} else {
			add(u"Sent", u"Отправлено", DateText(date));
		}
	}
	if (const auto edited = item->Get<HistoryMessageEdited>(); edited && edited->date) {
		add(u"Edited", u"Изменено", DateText(edited->date));
	}
	if (const auto bot = item->viaBot()) {
		add(u"Via bot", u"Через бота", bot->name());
		add(u"Bot ID", u"ID бота", PeerIdText(bot->id));
	}
	if (const auto forwarded = item->Get<HistoryMessageForwarded>();
			forwarded && !item->computeDropForwardedInfo()) {
		if (const auto from = forwarded->originalSender) {
			add(u"Forwarded from", u"Переслано от", from->name());
			add(u"Original sender ID", u"ID исходного отправителя", PeerIdText(from->id));
		} else if (const auto hidden = forwarded->originalHiddenSenderInfo.get()) {
			add(u"Forwarded from", u"Переслано от", hidden->name);
		}
		if (forwarded->originalDate) {
			add(u"Original date", u"Исходная дата", DateText(forwarded->originalDate));
		}
		if (forwarded->originalId) {
			addId(u"Original message ID", u"ID исходного сообщения", forwarded->originalId.bare);
		}
		add(u"Original signature", u"Исходная подпись", forwarded->originalPostAuthor);
	}
	if (const auto reply = item->replyToFullId(); reply.msg) {
		addId(u"Reply to message ID", u"ID сообщения в ответе", reply.msg.bare);
		if (reply.peer != peer->id) {
			add(u"Reply chat ID", u"ID чата в ответе", PeerIdText(reply.peer));
		}
	} else if (const auto story = item->replyToStory()) {
		addId(u"Reply to story ID", u"ID истории в ответе", story.story);
		add(u"Story author ID", u"ID автора истории", PeerIdText(story.peer));
	}
	if (const auto topic = item->topic()) {
		addId(u"Topic ID", u"ID темы", topic->rootId().bare);
	}
	if (const auto group = item->groupId()) {
		addId(u"Album ID", u"ID альбома", group.raw());
	}
	if (item->hasViews()) {
		addId(u"Views", u"Просмотры", item->viewsCount());
	}
	if (const auto views = item->Get<HistoryMessageViews>()) {
		if (views->forwardsCount >= 0) {
			addId(u"Forwards", u"Пересылки", views->forwardsCount);
		}
		if (views->replies.count >= 0) {
			addId(u"Replies", u"Ответы", item->repliesCount());
		}
	}
	const auto &reactions = item->reactions();
	if (!reactions.empty() && !item->reactionsAreTags()) {
		const auto count = std::accumulate(
			begin(reactions), end(reactions), int64(0), [](int64 sum, const auto &r) {
				return sum + r.count;
			});
		addId(u"Reactions", u"Реакции", count);
	}
	if (item->isPinned()) {
		add(u"Pinned", u"Закреплено", Tr(u"Yes", u"Да"));
	}
	if (const auto media = item->media()) {
		add(u"Media", u"Медиа", MediaType(media));
		if (allowCopy && !item->forbidsSaving()
			&& !item->isMediaSensitive() && !media->hasSpoiler()) {
			if (const auto document = media->document()) {
				addId(u"File ID", u"ID файла", document->id);
				add(u"File name", u"Имя файла", document->filename());
				add(u"MIME type", u"Тип MIME", document->mimeString());
				if (document->size > 0) {
					add(u"File size", u"Размер файла", Ui::FormatSizeText(document->size));
				}
				if (CanReadMediaDate(document)) {
					result.mediaDate = MessageMediaDate(document, item->fullId());
				}
			} else if (const auto photo = media->photo()) {
				addId(u"Photo ID", u"ID фото", photo->id);
			}
		}
	}
	if (allowCopy) {
		const auto &original = item->originalText();
		result.text = original.text;
		for (const auto &entity : original.entities) {
			if (entity.type() == EntityType::Spoiler) {
				result.text.replace(entity.offset(), entity.length(),
					QString(entity.length(), QChar(0x259A)));
			}
		}
	}
	return result;
}

} // namespace

void AddMessageInfoAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item,
		bool allowCopy) {
	if (!CanShowMessageInfo(item)) {
		return;
	}
	const auto weak = base::make_weak(controller.get());
	const auto id = item->fullId();
	AddMessageInfoMenuItem(menu, [=] {
		const auto window = weak.get();
		if (!window) {
			return;
		}
		const auto item = window->session().data().message(id);
		if (!CanShowMessageInfo(item)) {
			return;
		}
		window->show(Box([
			info = CollectMessageInfo(item, allowCopy
				&& item->history()->peer->allowsForwarding()
				&& !item->forbidsForward()
				&& !item->isEphemeral()
				&& !IsAnchoredEphemeral(item)
				&& item->computeUnavailableReason().isEmpty())
		](not_null<Ui::GenericBox*> box) mutable {
			ProtectSurface(box);
			BuildMessageInfoBox(box, std::move(info));
		}));
	});
}

} // namespace Ovygram
