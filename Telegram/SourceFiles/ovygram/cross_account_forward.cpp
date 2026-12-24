#include "ovygram/cross_account_forward.h"

#include "api/api_polls.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/random.h"
#include "base/timer.h"
#include "base/weak_ptr.h"
#include "chat_helpers/message_field.h"
#include "core/file_location.h"
#include "data/business/data_shortcut_messages.h"
#include "data/data_channel.h"
#include "data/data_cloud_file.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_forum.h"
#include "data/data_forum_topic.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_poll.h"
#include "data/data_saved_messages.h"
#include "data/data_saved_sublist.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_helpers.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "ovygram/extra_features.h"
#include "ovygram/i18n.h"
#include "storage/file_upload.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "styles/style_boxes.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/image/image.h"
#include "ui/image/image_location.h"
#include "ui/layers/show.h"
#include "ui/userpic_view.h"

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QUuid>

#include <algorithm>
#include <deque>
#include <memory>

namespace Ovygram {
namespace {

constexpr auto kDownloadTimeout = crl::time(180 * 1000);
constexpr auto kTempRetentionSeconds = qint64(3600);

struct TargetRef {
	PeerId peerId = 0;
	MsgId topicRootId = 0;
	PeerId monoforumPeerId = 0;
	QString displayName;
};

[[nodiscard]] TargetRef MakeTargetRef(not_null<Data::Thread*> thread) {
	const auto peer = thread->peer();
	return {
		.peerId = peer->id,
		.topicRootId = thread->topicRootId(),
		.monoforumPeerId = thread->monoforumPeerId(),
		.displayName = peer->isSelf()
			? Tr(u"Saved Messages", u"Избранное")
			: peer->name(),
	};
}

[[nodiscard]] Data::Thread *ResolveTarget(
		not_null<Main::Session*> session,
		const TargetRef &ref) {
	const auto peer = session->data().peerLoaded(ref.peerId);
	if (!peer) {
		return nullptr;
	}
	const auto history = session->data().history(peer);
	if (ref.topicRootId) {
		const auto forum = history->asForum();
		return forum ? forum->topicFor(ref.topicRootId) : nullptr;
	}
	if (ref.monoforumPeerId) {
		const auto monoforum = peer->monoforum();
		if (!monoforum) {
			return nullptr;
		}
		const auto sublistPeer = session->data().peerLoaded(
			ref.monoforumPeerId);
		return sublistPeer ? monoforum->sublist(sublistPeer).get() : nullptr;
	}
	return history;
}

[[nodiscard]] QString CrossForwardTempRoot() {
	const auto base = QStandardPaths::writableLocation(
		QStandardPaths::TempLocation);
	return QDir(base).filePath(u"ovygram_cross_forward"_q);
}

void CleanupOldTempDirectories() {
	auto root = QDir(CrossForwardTempRoot());
	if (!root.exists()) {
		return;
	}
	const auto cutoff = QDateTime::currentDateTimeUtc().addSecs(
		-kTempRetentionSeconds);
	const auto entries = root.entryInfoList(
		QDir::Dirs | QDir::NoDotAndDotDot);
	for (const auto &entry : entries) {
		if (entry.lastModified().toUTC() < cutoff) {
			QDir(entry.absoluteFilePath()).removeRecursively();
		}
	}
}

[[nodiscard]] QString SanitizeFileName(const QString &raw, const QString &fallback) {
	auto name = QFileInfo(raw).fileName().trimmed();
	name.replace(QRegularExpression(u"[\\\\/:*?\"<>|\\x00-\\x1f]"_q), u"_"_q);
	if (name.isEmpty() || name == u"."_q || name == u".."_q) {
		return fallback;
	}
	return name;
}

[[nodiscard]] QString ExtensionForMime(const QString &mime) {
	const auto lower = mime.toLower();
	if (lower == u"image/jpeg"_q || lower == u"image/jpg"_q) {
		return u".jpg"_q;
	} else if (lower == u"image/png"_q) {
		return u".png"_q;
	} else if (lower == u"image/webp"_q) {
		return u".webp"_q;
	} else if (lower == u"image/gif"_q) {
		return u".gif"_q;
	} else if (lower == u"video/mp4"_q) {
		return u".mp4"_q;
	} else if (lower == u"video/webm"_q) {
		return u".webm"_q;
	} else if (lower == u"audio/ogg"_q || lower == u"audio/opus"_q) {
		return u".ogg"_q;
	} else if (lower == u"audio/mpeg"_q || lower == u"audio/mp3"_q) {
		return u".mp3"_q;
	} else if (lower == u"audio/mp4"_q || lower == u"audio/m4a"_q) {
		return u".m4a"_q;
	} else if (lower == u"audio/flac"_q) {
		return u".flac"_q;
	} else if (lower == u"application/pdf"_q) {
		return u".pdf"_q;
	}
	return QString();
}

[[nodiscard]] QString MakeTempFilePath(
		const QString &preferredName,
		const QString &mime) {
	const auto dirPath = QDir(CrossForwardTempRoot()).filePath(
		QUuid::createUuid().toString(QUuid::WithoutBraces));
	QDir().mkpath(dirPath);
	const auto ext = ExtensionForMime(mime);
	const auto fallback = u"file"_q + ext;
	auto name = SanitizeFileName(preferredName, fallback);
	if (QFileInfo(name).suffix().isEmpty() && !ext.isEmpty()) {
		name += ext;
	}
	return QDir(dirPath).filePath(name);
}

[[nodiscard]] TextWithTags EntitiesToTags(const TextWithEntities &text) {
	return {
		text.text,
		TextUtilities::ConvertEntitiesToTextTags(text.entities),
	};
}

[[nodiscard]] QString FormatSuccessToast(
		const std::vector<TargetRef> &targets,
		const QString &accountName) {
	if (targets.size() == 1) {
		return Tr(
			u"Forwarded to \"%1\" (%2)",
			u"Переслано в «%1» (%2)")
			.arg(targets.front().displayName, accountName);
	}
	const auto count = int(targets.size());
	const auto chats = TrCount(
		count,
		u"%1 chat",
		u"%1 chats",
		u"%1 чат",
		u"%1 чата",
		u"%1 чатов");
	return Tr(
		u"Forwarded to %1 (%2)",
		u"Переслано в %1 (%2)")
		.arg(chats, accountName);
}

void ShowToast(const std::shared_ptr<Ui::Show> &show, const QString &text) {
	if (show && show->valid() && !text.isEmpty()) {
		show->showToast(text);
	}
}

struct PreparedPhotoData {
	QImage image;
	QByteArray bytes;
	TextWithTags caption;
	bool spoiler = false;
	bool invertCaption = false;
};

struct PreparedDocData {
	QString filePath;
	QString displayName;
	TextWithTags caption;
	SendMediaType mediaType = SendMediaType::File;
	bool spoiler = false;
	bool invertCaption = false;
	bool isVoice = false;
	bool isVideoMessage = false;
	VoiceWaveform voiceWaveform;
	crl::time voiceDuration = 0;
};

struct PreparedPollData {
	TextWithEntities question;
	struct Answer {
		TextWithEntities text;
		QByteArray option;
		bool correct = false;
	};
	std::vector<Answer> answers;
	TextWithEntities solution;
	PollData::Flags flags;
	TimeId closePeriod = 0;
};

struct PreparedUnit {
	enum class Kind {
		Text,
		Photo,
		Document,
		Album,
		Contact,
		Location,
		Poll,
		Dice,
		Sticker,
	};

	Kind kind = Kind::Text;
	TextWithTags text;
	Data::WebPageDraft webPage;
	PreparedPhotoData photo;
	PreparedDocData document;
	struct AlbumItem {
		bool isPhoto = false;
		PreparedPhotoData photo;
		PreparedDocData document;
	};
	std::vector<AlbumItem> albumItems;
	SendMediaType albumMediaType = SendMediaType::Photo;
	Data::SharedContact contact;
	float64 lat = 0.;
	float64 lon = 0.;
	std::optional<PreparedPollData> poll;
	TextWithEntities pollText;
	QString diceEmoji;
	StickerSetIdentifier stickerSet;
	DocumentId stickerDocId = 0;
	QString stickerAlt;
	FullMsgId sourceItemId;
	bool invertCaption = false;
};

struct RawEntry {
	std::vector<FullMsgId> itemIds;
};

class CrossAccountTransfer final
	: public std::enable_shared_from_this<CrossAccountTransfer> {
public:
	explicit CrossAccountTransfer(CrossAccountForwardRequest &&request)
	: _show(std::move(request.show))
	, _sourceSession(base::make_weak(request.sourceSession.get()))
	, _targetSession(base::make_weak(request.targetSession.get()))
	, _targetAccountName(request.targetSession->user()->name())
	, _msgIds(std::move(request.msgIds))
	, _comment(std::move(request.comment))
	, _options(request.options)
	, _forwardOptions(request.forwardOptions)
	, _videoTimestamp(request.videoTimestamp)
	, _done(std::move(request.done)) {
		_targets.reserve(request.targets.size());
		for (const auto &thread : request.targets) {
			_targets.push_back(MakeTargetRef(thread));
		}
	}

	void start() {
		const auto source = _sourceSession.get();
		const auto target = _targetSession.get();
		if (!source || !target || _targets.empty()) {
			finish(false);
			return;
		}
		CleanupOldTempDirectories();

		const auto allowProtected = ExtraFeatureEnabled(
			ExtraFeature::SaveProtectedMedia);
		const auto rawItems = source->data().idsToItems(_msgIds);
		auto items = HistoryItemsList();
		items.reserve(rawItems.size());
		auto hadForbidden = false;
		for (const auto &item : rawItems) {
			if (item->forbidsForward() && !allowProtected) {
				hadForbidden = true;
				continue;
			}
			items.push_back(item);
		}
		if (items.empty()) {
			if (hadForbidden) {
				ShowToast(_show, Tr(
					u"Forwarding is restricted in this chat.",
					u"Пересылка из этого чата запрещена."));
			}
			finish(false);
			return;
		}

		// Try instant native forward when all source messages live in a single
		// channel/supergroup that the target account can also access.
		if (tryNativeChannelForward(source, target, items)) {
			return;
		}

		startCopyAndResend();
	}

private:
	[[nodiscard]] bool tryNativeChannelForward(
			not_null<Main::Session*> source,
			not_null<Main::Session*> target,
			const HistoryItemsList &items) {
		const auto firstPeer = items.front()->history()->peer;
		if (!firstPeer->isChannel()) {
			return false;
		}
		for (const auto &item : items) {
			if (item->history()->peer != firstPeer || !item->isRegular()) {
				return false;
			}
		}
		const auto sourceChannel = firstPeer->asChannel();
		if (!sourceChannel) {
			return false;
		}

		const auto ranges = CollectForwardRanges(items);
		auto mtpChunks = std::vector<QVector<MTPint>>();
		mtpChunks.reserve(ranges.size());
		for (const auto &range : ranges) {
			if (range.items.empty() || range.items.front()->isSavedMusicItem()) {
				return false;
			}
			auto ids = ForwardRangeIds(source, range);
			if (!ids.isEmpty()) {
				mtpChunks.push_back(std::move(ids));
			}
		}
		if (mtpChunks.empty()) {
			return false;
		}

		if (const auto loaded = target->data().peerLoaded(firstPeer->id)) {
			if (const auto targetChannel = loaded->asChannel()) {
				if (targetChannel->amIn()
					|| !targetChannel->username().isEmpty()) {
					sendNativeChannelForward(target, targetChannel, mtpChunks);
					return true;
				}
			}
		}

		const auto username = sourceChannel->username();
		if (username.isEmpty()) {
			return false;
		}
		const auto expectedPeerId = firstPeer->id;
		const auto self = shared_from_this();
		target->api().request(MTPcontacts_ResolveUsername(
			MTP_flags(0),
			MTP_string(username),
			MTP_string()
		)).done([=](const MTPcontacts_ResolvedPeer &result) {
			const auto strongTarget = self->_targetSession.get();
			if (!strongTarget) {
				self->finish(false);
				return;
			}
			strongTarget->data().processUsers(result.data().vusers());
			strongTarget->data().processChats(result.data().vchats());
			const auto resolvedId = peerFromMTP(result.data().vpeer());
			if (resolvedId != expectedPeerId) {
				self->startCopyAndResend();
				return;
			}
			const auto resolved = strongTarget->data().peerLoaded(resolvedId);
			if (const auto targetChannel = resolved ? resolved->asChannel() : nullptr) {
				self->sendNativeChannelForward(strongTarget, targetChannel, mtpChunks);
			} else {
				self->startCopyAndResend();
			}
		}).fail([=](const MTP::Error &) {
			self->startCopyAndResend();
		}).send();
		return true;
	}

	void sendNativeChannelForward(
			not_null<Main::Session*> target,
			not_null<ChannelData*> fromChannel,
			const std::vector<QVector<MTPint>> &mtpChunks) {
		auto resolvedTargets = std::vector<std::pair<not_null<Data::Thread*>, TargetRef>>();
		resolvedTargets.reserve(_targets.size());
		auto unresolvedCount = 0;
		for (const auto &ref : _targets) {
			if (const auto thread = ResolveTarget(target, ref)) {
				resolvedTargets.emplace_back(thread, ref);
			} else {
				++unresolvedCount;
			}
		}
		if (resolvedTargets.empty()) {
			ShowToast(_show, Tr(
				u"Selected chat or topic is no longer available.",
				u"Выбранный чат или тема больше недоступны."));
			finish(false);
			return;
		}

		using Flag = MTPmessages_ForwardMessages::Flag;
		const auto commonFlags = Flag(0)
			| Flag::f_with_my_score
			| (_options.scheduled ? Flag::f_schedule_date : Flag(0))
			| ((_options.scheduled && _options.scheduleRepeatPeriod)
				? Flag::f_schedule_repeat_period
				: Flag(0))
			| ((_forwardOptions != Data::ForwardOptions::PreserveInfo)
				? Flag::f_drop_author
				: Flag(0))
			| ((_forwardOptions == Data::ForwardOptions::NoNamesAndCaptions)
				? Flag::f_drop_media_captions
				: Flag(0))
			| (_videoTimestamp.has_value()
				? Flag::f_video_timestamp
				: Flag(0));

		auto totalItems = 0;
		for (const auto &chunk : mtpChunks) {
			totalItems += int(chunk.size());
		}

		struct NativeBatch {
			int remaining = 0;
			int failedCount = 0;
			std::vector<TargetRef> succeededTargets;
			std::vector<TargetRef> fallbackTargets;
			QString hardError;
		};
		const auto batch = std::make_shared<NativeBatch>();
		batch->remaining = int(resolvedTargets.size());
		batch->failedCount = unresolvedCount;
		const auto self = shared_from_this();
		const auto fromChannelId = fromChannel->id;

		auto remainingStars = _options.starsApproved;
		for (const auto &[thread, threadRef] : resolvedTargets) {
			const auto peer = thread->peer();
			const auto targetStars = std::min(
				remainingStars,
				totalItems * peer->starsPerMessageChecked());
			remainingStars -= targetStars;

			struct TargetChunkState {
				int remainingStars = 0;
				Fn<void(size_t)> sendNext;
			};
			const auto targetState = std::make_shared<TargetChunkState>();
			targetState->remainingStars = targetStars;
			targetState->sendNext = [=](size_t chunkIndex) {
				const auto finishTarget = [=](bool succeeded, bool fallback, const QString &hardError) {
					targetState->sendNext = nullptr;
					if (succeeded) {
						batch->succeededTargets.push_back(threadRef);
					} else if (fallback) {
						batch->fallbackTargets.push_back(threadRef);
					} else {
						if (!hardError.isEmpty()) {
							batch->hardError = hardError;
						}
						++batch->failedCount;
					}
					if (--batch->remaining == 0) {
						self->finishNativeBatch(
							std::move(batch->succeededTargets),
							std::move(batch->fallbackTargets),
							batch->failedCount,
							batch->hardError);
					}
				};

				const auto strongTarget = self->_targetSession.get();
				if (!strongTarget) {
					finishTarget(false, false, QString());
					return;
				}
				const auto currentFrom = strongTarget->data().peerLoaded(fromChannelId);
				const auto currentFromChannel = currentFrom ? currentFrom->asChannel() : nullptr;
				const auto currentThread = ResolveTarget(strongTarget, threadRef);
				if (!currentFromChannel || !currentThread) {
					finishTarget(false, chunkIndex == 0, QString());
					return;
				}

				const auto &chunkIds = mtpChunks[chunkIndex];
				const auto currentPeer = currentThread->peer();
				const auto history = currentThread->owningHistory();
				const auto topicRootId = currentThread->topicRootId();
				const auto realTopMsgId = (topicRootId == Data::ForumTopic::kGeneralId)
					? MsgId(0)
					: topicRootId;
				const auto sublistPeer = currentThread->maybeSublistPeer();

				const auto starsPaid = std::min(
					targetState->remainingStars,
					int(chunkIds.size()) * currentPeer->starsPerMessageChecked());
				targetState->remainingStars -= starsPaid;

				auto flags = commonFlags
					| (ShouldSendSilent(currentPeer, self->_options) ? Flag::f_silent : Flag(0))
					| (self->_options.shortcutId
						? Flag::f_quick_reply_shortcut
						: Flag(0))
					| (starsPaid ? Flag::f_allow_paid_stars : Flag(0))
					| (realTopMsgId ? Flag::f_top_msg_id : Flag(0))
					| (sublistPeer ? Flag::f_reply_to : Flag(0))
					| (self->_options.suggest ? Flag::f_suggested_post : Flag(0))
					| (self->_options.effectId ? Flag::f_effect : Flag(0));

				auto randoms = QVector<MTPlong>(chunkIds.size());
				for (auto &value : randoms) {
					value = base::RandomValue<MTPlong>();
				}

				strongTarget->api().request(MTPmessages_ForwardMessages(
					MTP_flags(flags),
					currentFromChannel->input(),
					MTP_vector<MTPint>(chunkIds),
					MTP_vector<MTPlong>(randoms),
					history->peer->input(),
					MTP_int(realTopMsgId),
					(sublistPeer
						? MTP_inputReplyToMonoForum(sublistPeer->input())
						: MTPInputReplyTo()),
					MTP_int(self->_options.scheduled),
					MTP_int(self->_options.scheduleRepeatPeriod),
					MTP_inputPeerEmpty(),
					Data::ShortcutIdToMTP(strongTarget, self->_options.shortcutId),
					MTP_long(self->_options.effectId),
					MTP_int(self->_videoTimestamp.value_or(0)),
					MTP_long(starsPaid),
					Api::SuggestToMTP(self->_options.suggest)
				)).done([=](const MTPUpdates &updates) {
					if (const auto activeTarget = self->_targetSession.get()) {
						activeTarget->api().applyUpdates(updates);
					}
					if (chunkIndex + 1 < mtpChunks.size()) {
						targetState->sendNext(chunkIndex + 1);
						return;
					}
					if (const auto activeTarget = self->_targetSession.get()) {
						if (!self->_comment.text.isEmpty()) {
							if (const auto t = ResolveTarget(activeTarget, threadRef)) {
								auto msg = Api::MessageToSend(
									Api::SendAction(t, self->_options));
								msg.textWithTags = self->_comment;
								msg.action.clearDraft = false;
								activeTarget->api().sendMessage(std::move(msg));
							}
						}
					}
					finishTarget(true, false, QString());
				}).fail([=](const MTP::Error &error) {
					const auto type = error.type();
					const auto isHardError = type.startsWith(u"ALLOW_PAYMENT_REQUIRED_"_q)
						|| type == u"CHAT_WRITE_FORBIDDEN"_q
						|| type.startsWith(u"SLOWMODE_WAIT_"_q)
						|| type == u"USER_IS_BLOCKED"_q;
					if (isHardError || chunkIndex > 0) {
						finishTarget(false, false, type);
					} else {
						finishTarget(false, true, QString());
					}
				}).send();
			};
			targetState->sendNext(0);
		}
	}

	void finishNativeBatch(
			std::vector<TargetRef> succeededTargets,
			std::vector<TargetRef> fallbackTargets,
			int failedCount,
			const QString &hardError) {
		if (!fallbackTargets.empty()) {
			_nativeSucceededTargets = std::move(succeededTargets);
			_failedTargetCount += failedCount;
			_targets = std::move(fallbackTargets);
			startCopyAndResend();
			return;
		}
		if (succeededTargets.empty()) {
			if (!hardError.isEmpty()) {
				ShowToast(_show, Tr(
					u"Could not forward: %1",
					u"Не удалось переслать: %1").arg(hardError));
			} else {
				ShowToast(_show, Tr(
					u"Could not forward messages.",
					u"Не удалось переслать сообщения."));
			}
			finish(false);
			return;
		}
		if (failedCount > 0) {
			const auto total = int(succeededTargets.size()) + failedCount;
			ShowToast(_show, Tr(
				u"Forwarded to %1 of %2 chats (%3)",
				u"Переслано в %1 из %2 чатов (%3)")
				.arg(succeededTargets.size())
				.arg(total)
				.arg(_targetAccountName));
			finish(true);
			return;
		}
		ShowToast(_show, FormatSuccessToast(succeededTargets, _targetAccountName));
		finish(true);
	}

	void startCopyAndResend() {
		const auto source = _sourceSession.get();
		const auto target = _targetSession.get();
		if (!source || !target) {
			finish(false);
			return;
		}

		const auto allowProtected = ExtraFeatureEnabled(
			ExtraFeature::SaveProtectedMedia);
		const auto rawItems = source->data().idsToItems(_msgIds);
		auto items = HistoryItemsList();
		for (const auto &item : rawItems) {
			if (!item->forbidsForward() || allowProtected) {
				items.push_back(item);
			}
		}
		if (items.empty()) {
			finish(false);
			return;
		}

		// Group items that belong to the same media album.
		_queue.clear();
		for (const auto &item : items) {
			const auto groupId = item->groupId();
			if (groupId && !_queue.empty()) {
				const auto prev = source->data().message(_queue.back().itemIds.back());
				if (prev && prev->groupId() == groupId) {
					_queue.back().itemIds.push_back(item->fullId());
					continue;
				}
			}
			_queue.push_back({ { item->fullId() } });
		}

		// Check if any media will need downloading from sourceSession to give immediate feedback.
		auto needsDownload = false;
		for (const auto &item : items) {
			if (const auto media = item->media()) {
				if (media->webpage()) {
					continue;
				}
				if (const auto photo = media->photo()) {
					const auto view = photo->activeMediaView();
					if (!view || !view->image(Data::PhotoSize::Large)) {
						needsDownload = true;
						break;
					}
				} else if (const auto doc = media->document()) {
					if (doc->sticker()) {
						continue;
					}
					const auto loc = doc->location(true);
					const auto view = doc->activeMediaView();
					const auto hasLocal = !loc.isEmpty() && loc.check();
					const auto hasBytes = view && view->loaded(true) && !view->bytes().isEmpty();
					if (!hasLocal && !hasBytes) {
						needsDownload = true;
						break;
					}
				}
			}
		}
		if (needsDownload) {
			ShowToast(_show, Tr(
				u"Preparing media for %1...",
				u"Подготовка медиа для «%1»...").arg(_targetAccountName));
		}

		processNextEntry();
	}

	void sendCommentIfNeeded(not_null<Main::Session*> target) {
		if (_commentSent || _comment.text.isEmpty()) {
			return;
		}
		_commentSent = true;
		for (const auto &ref : _targets) {
			if (const auto thread = ResolveTarget(target, ref)) {
				auto msg = Api::MessageToSend(Api::SendAction(thread, _options));
				msg.textWithTags = _comment;
				msg.action.clearDraft = false;
				target->api().sendMessage(std::move(msg));
			}
		}
	}

	void processNextEntry() {
		const auto source = _sourceSession.get();
		const auto target = _targetSession.get();
		if (!source || !target) {
			finish(false);
			return;
		}
		if (_queue.empty()) {
			if (_sentUnits == 0 && _nativeSucceededTargets.empty()) {
				ShowToast(_show, _hadMissingTarget
					? Tr(
						u"Selected chat or topic is no longer available.",
						u"Выбранный чат или тема больше недоступны.")
					: Tr(
						u"Could not forward messages.",
						u"Не удалось переслать сообщения."));
				finish(false);
				return;
			}
			if (_failedUnits > 0 || _failedTargetCount > 0 || _hadMissingTarget) {
				ShowToast(_show, Tr(
					u"Forwarded partially (%1)",
					u"Переслано частично (%1)").arg(_targetAccountName));
				finish(true);
				return;
			}
			auto allTargets = _nativeSucceededTargets;
			allTargets.insert(allTargets.end(), _targets.begin(), _targets.end());
			ShowToast(_show, FormatSuccessToast(allTargets, _targetAccountName));
			finish(true);
			return;
		}

		auto entry = std::move(_queue.front());
		_queue.pop_front();

		if (entry.itemIds.size() > 1) {
			prepareAlbumEntry(source, entry.itemIds);
			return;
		}
		const auto item = source->data().message(entry.itemIds.front());
		if (!item) {
			++_failedUnits;
			processNextEntry();
			return;
		}
		prepareSingleItem(source, item);
	}

	[[nodiscard]] TextWithTags captionForItem(not_null<HistoryItem*> item) const {
		if (_forwardOptions == Data::ForwardOptions::NoNamesAndCaptions) {
			return {};
		}
		return EntitiesToTags(item->originalText());
	}

	void prepareSingleItem(
			not_null<Main::Session*> source,
			not_null<HistoryItem*> item) {
		const auto media = item->media();
		const auto itemId = item->fullId();

		if (!media || media->webpage()) {
			auto unit = PreparedUnit();
			unit.kind = PreparedUnit::Kind::Text;
			unit.sourceItemId = itemId;
			unit.text = EntitiesToTags(item->originalText());
			if (media && media->webpage()) {
				unit.webPage = Data::WebPageDraft::FromItem(item);
				unit.webPage.id = 0; // Let target session resolve webpage from URL.
			}
			sendPreparedUnit(unit);
			processNextEntry();
			return;
		}

		if (const auto photo = media->photo()) {
			const auto caption = captionForItem(item);
			const auto spoiler = media->hasSpoiler();
			const auto invertCaption = item->invertMedia();
			const auto self = shared_from_this();
			downloadPhoto(source, photo, itemId, [=](QImage image, QByteArray bytes) {
				if (image.isNull() && bytes.isEmpty()) {
					++self->_failedUnits;
					self->processNextEntry();
					return;
				}
				auto unit = PreparedUnit();
				unit.kind = PreparedUnit::Kind::Photo;
				unit.sourceItemId = itemId;
				unit.photo = {
					.image = std::move(image),
					.bytes = std::move(bytes),
					.caption = caption,
					.spoiler = spoiler,
					.invertCaption = invertCaption,
				};
				self->sendPreparedUnit(unit);
				self->processNextEntry();
			});
			return;
		}

		if (const auto doc = media->document()) {
			if (const auto sticker = doc->sticker()) {
				auto unit = PreparedUnit();
				unit.kind = PreparedUnit::Kind::Sticker;
				unit.sourceItemId = itemId;
				unit.stickerSet = sticker->set;
				unit.stickerDocId = doc->id;
				unit.stickerAlt = sticker->alt;
				sendStickerOrFallback(source, doc, itemId, unit);
				return;
			}
			const auto caption = captionForItem(item);
			const auto spoiler = media->hasSpoiler();
			const auto invertCaption = item->invertMedia();
			const auto isVoice = doc->isVoiceMessage();
			const auto isVideoMessage = doc->isVideoMessage();
			const auto waveform = (isVoice && doc->voice())
				? doc->voice()->waveform
				: VoiceWaveform();
			const auto duration = doc->duration();
			const auto sendType = (doc->isVideoFile()
					|| isVideoMessage
					|| doc->isAnimation()
					|| doc->isGifv())
				? SendMediaType::Photo
				: SendMediaType::File;
			const auto displayName = doc->filename();
			const auto self = shared_from_this();
			downloadDocument(source, doc, itemId, [=](QString filePath) {
				if (filePath.isEmpty()) {
					++self->_failedUnits;
					self->processNextEntry();
					return;
				}
				auto unit = PreparedUnit();
				unit.kind = PreparedUnit::Kind::Document;
				unit.sourceItemId = itemId;
				unit.document = {
					.filePath = std::move(filePath),
					.displayName = displayName,
					.caption = caption,
					.mediaType = sendType,
					.spoiler = spoiler,
					.invertCaption = invertCaption,
					.isVoice = isVoice,
					.isVideoMessage = isVideoMessage,
					.voiceWaveform = waveform,
					.voiceDuration = duration,
				};
				self->sendPreparedUnit(unit);
				self->processNextEntry();
			});
			return;
		}

		if (const auto contact = media->sharedContact()) {
			auto unit = PreparedUnit();
			unit.kind = PreparedUnit::Kind::Contact;
			unit.contact = *contact;
			sendPreparedUnit(unit);
			processNextEntry();
			return;
		}

		if (const auto loc = media->location()) {
			if (const auto geo = std::get_if<GeoPointLocation>(
					&loc->location().file().data)) {
				auto unit = PreparedUnit();
				unit.kind = PreparedUnit::Kind::Location;
				unit.lat = geo->lat;
				unit.lon = geo->lon;
				sendPreparedUnit(unit);
				processNextEntry();
				return;
			}
		}

		if (const auto poll = media->poll()) {
			auto unit = PreparedUnit();
			unit.kind = PreparedUnit::Kind::Poll;
			auto copy = PreparedPollData{
				.question = poll->question,
				.solution = poll->solution,
				.flags = poll->flags()
					& ~(PollData::Flag::Closed
						| PollData::Flag::Creator
						| PollData::Flag::CanViewStats),
				.closePeriod = poll->closePeriod,
			};
			copy.answers.reserve(poll->answers.size());
			for (const auto &answer : poll->answers) {
				copy.answers.push_back({
					.text = answer.text,
					.option = answer.option,
					.correct = answer.correct,
				});
			}
			unit.poll = std::move(copy);
			unit.pollText = item->originalText();
			sendPreparedUnit(unit);
			processNextEntry();
			return;
		}

		if (const auto dice = dynamic_cast<const Data::MediaDice*>(media)) {
			auto unit = PreparedUnit();
			unit.kind = PreparedUnit::Kind::Dice;
			unit.diceEmoji = dice->emoji();
			sendPreparedUnit(unit);
			processNextEntry();
			return;
		}

		// Generic fallback for other media types (call summary, game, etc.).
		auto unit = PreparedUnit();
		unit.kind = PreparedUnit::Kind::Text;
		const auto text = item->originalText();
		unit.text = !text.text.isEmpty()
			? EntitiesToTags(text)
			: EntitiesToTags(media->notificationText());
		if (!unit.text.text.isEmpty()) {
			sendPreparedUnit(unit);
		}
		processNextEntry();
	}

	void prepareAlbumEntry(
			not_null<Main::Session*> source,
			const std::vector<FullMsgId> &itemIds) {
		struct AlbumState {
			std::vector<std::optional<PreparedUnit::AlbumItem>> items;
			int remaining = 0;
			SendMediaType mediaType = SendMediaType::Photo;
			bool hasFileType = false;
			bool hasMediaType = false;
		};
		const auto state = std::make_shared<AlbumState>();
		state->items.resize(itemIds.size());
		state->remaining = int(itemIds.size());
		const auto self = shared_from_this();

		const auto checkDone = [=] {
			if (--state->remaining > 0) {
				return;
			}
			auto unit = PreparedUnit();
			unit.kind = PreparedUnit::Kind::Album;
			unit.albumMediaType = state->hasMediaType
				? SendMediaType::Photo
				: SendMediaType::File;
			auto missingAny = false;
			for (auto &slot : state->items) {
				if (slot.has_value()) {
					unit.albumItems.push_back(std::move(*slot));
				} else {
					missingAny = true;
				}
			}
			if (missingAny || unit.albumItems.empty()) {
				++self->_failedUnits;
			} else {
				self->sendPreparedUnit(unit);
			}
			self->processNextEntry();
		};

		for (auto i = 0; i != int(itemIds.size()); ++i) {
			const auto itemId = itemIds[i];
			const auto item = source->data().message(itemId);
			const auto media = item ? item->media() : nullptr;
			if (!item || !media) {
				checkDone();
				continue;
			}
			const auto caption = captionForItem(item);
			const auto spoiler = media->hasSpoiler();
			const auto invertCaption = item->invertMedia();
			if (const auto photo = media->photo()) {
				state->hasMediaType = true;
				downloadPhoto(source, photo, itemId, [=](QImage image, QByteArray bytes) {
					if (!image.isNull() || !bytes.isEmpty()) {
						state->items[i] = PreparedUnit::AlbumItem{
							.isPhoto = true,
							.photo = {
								.image = std::move(image),
								.bytes = std::move(bytes),
								.caption = caption,
								.spoiler = spoiler,
								.invertCaption = invertCaption,
							},
						};
					}
					checkDone();
				});
			} else if (const auto doc = media->document()) {
				const auto isVideo = doc->isVideoFile()
					|| doc->isAnimation()
					|| doc->isGifv();
				if (isVideo) {
					state->hasMediaType = true;
				} else {
					state->hasFileType = true;
				}
				const auto displayName = doc->filename();
				downloadDocument(source, doc, itemId, [=](QString filePath) {
					if (!filePath.isEmpty()) {
						state->items[i] = PreparedUnit::AlbumItem{
							.isPhoto = false,
							.document = {
								.filePath = std::move(filePath),
								.displayName = displayName,
								.caption = caption,
								.mediaType = isVideo
									? SendMediaType::Photo
									: SendMediaType::File,
								.spoiler = spoiler,
								.invertCaption = invertCaption,
							},
						};
					}
					checkDone();
				});
			} else {
				checkDone();
			}
		}
	}

	void sendStickerOrFallback(
			not_null<Main::Session*> source,
			not_null<DocumentData*> doc,
			FullMsgId originId,
			const PreparedUnit &unit) {
		const auto target = _targetSession.get();
		if (!target) {
			finish(false);
			return;
		}
		const auto self = shared_from_this();
		const auto fallbackDownload = [=] {
			const auto strongSource = self->_sourceSession.get();
			if (!strongSource) {
				self->finish(false);
				return;
			}
			const auto item = strongSource->data().message(originId);
			const auto sourceDoc = (item && item->media())
				? item->media()->document()
				: nullptr;
			if (!sourceDoc) {
				++self->_failedUnits;
				self->processNextEntry();
				return;
			}
			const auto displayName = sourceDoc->filename();
			self->downloadDocument(
				strongSource,
				sourceDoc,
				originId,
				[=](QString filePath) {
					if (!filePath.isEmpty()) {
						auto fileUnit = PreparedUnit();
						fileUnit.kind = PreparedUnit::Kind::Document;
						fileUnit.document = {
							.filePath = std::move(filePath),
							.displayName = displayName,
							.mediaType = SendMediaType::File,
						};
						self->sendPreparedUnit(fileUnit);
					} else if (!unit.stickerAlt.isEmpty()) {
						auto textUnit = PreparedUnit();
						textUnit.kind = PreparedUnit::Kind::Text;
						textUnit.text = { unit.stickerAlt, {} };
						self->sendPreparedUnit(textUnit);
					} else {
						++self->_failedUnits;
					}
					self->processNextEntry();
				});
		};

		if (unit.stickerSet.shortName.isEmpty()) {
			fallbackDownload();
			return;
		}

		target->api().request(MTPmessages_GetStickerSet(
			MTP_inputStickerSetShortName(MTP_string(unit.stickerSet.shortName)),
			MTP_int(0)
		)).done([=](const MTPmessages_StickerSet &result) {
			const auto strongTarget = self->_targetSession.get();
			if (!strongTarget) {
				self->finish(false);
				return;
			}
			DocumentData *matched = nullptr;
			result.match([&](const MTPDmessages_stickerSet &data) {
				for (const auto &rawDoc : data.vdocuments().v) {
					const auto parsed = strongTarget->data().processDocument(rawDoc);
					if (parsed->id == unit.stickerDocId) {
						matched = parsed;
						break;
					}
				}
			}, [](const MTPDmessages_stickerSetNotModified &) {
			});
			if (!matched) {
				fallbackDownload();
				return;
			}
			self->sendCommentIfNeeded(strongTarget);
			auto queuedAny = false;
			for (const auto &ref : self->_targets) {
				if (const auto thread = ResolveTarget(strongTarget, ref)) {
					auto message = Api::MessageToSend(
						Api::SendAction(thread, self->_options));
					message.action.clearDraft = false;
					Api::SendExistingDocument(std::move(message), matched);
					queuedAny = true;
				} else {
					self->_hadMissingTarget = true;
				}
			}
			if (queuedAny) {
				++self->_sentUnits;
			} else {
				++self->_failedUnits;
			}
			self->processNextEntry();
		}).fail([=](const MTP::Error &) {
			fallbackDownload();
		}).send();
	}

	void downloadPhoto(
			not_null<Main::Session*> source,
			not_null<PhotoData*> photo,
			FullMsgId originId,
			Fn<void(QImage, QByteArray)> done) {
		const auto view = photo->createMediaView();
		view->wanted(Data::PhotoSize::Large, originId);

		auto extract = [=]() -> std::optional<std::pair<QImage, QByteArray>> {
			auto bytes = view->imageBytes(Data::PhotoSize::Large);
			auto *img = view->image(Data::PhotoSize::Large);
			if (!img && bytes.isEmpty()) {
				return std::nullopt;
			}
			auto qimg = img ? img->original() : QImage();
			if (qimg.isNull() && !bytes.isEmpty()) {
				qimg.loadFromData(bytes);
			}
			if (bytes.isEmpty() && !qimg.isNull()) {
				auto buffer = QBuffer(&bytes);
				if (buffer.open(QIODevice::WriteOnly)) {
					qimg.save(&buffer, "JPEG", 92);
				}
			}
			return std::make_pair(std::move(qimg), std::move(bytes));
		};

		if (auto ready = extract()) {
			done(std::move(ready->first), std::move(ready->second));
			return;
		}

		struct WaitState {
			std::shared_ptr<Data::PhotoMedia> view;
			Fn<void(QImage, QByteArray)> done;
			rpl::lifetime lifetime;
			base::Timer timeout;
			bool finished = false;
		};
		const auto wait = std::make_shared<WaitState>();
		wait->view = view;
		wait->done = std::move(done);
		const auto self = shared_from_this();

		auto complete = [wait](QImage image, QByteArray bytes) {
			if (wait->finished) {
				return;
			}
			wait->finished = true;
			const auto keepAlive = wait;
			auto cb = base::take(wait->done);
			wait->timeout.cancel();
			wait->timeout.setCallback(nullptr);
			wait->lifetime.destroy();
			wait->view.reset();
			if (cb) {
				cb(std::move(image), std::move(bytes));
			}
		};

		wait->timeout.setCallback([complete] {
			complete({}, {});
		});
		wait->timeout.callOnce(kDownloadTimeout);

		source->downloaderTaskFinished(
		) | rpl::on_next_done([=] {
			if (!self->_sourceSession) {
				complete({}, {});
				return;
			}
			if (auto ready = extract()) {
				complete(std::move(ready->first), std::move(ready->second));
			} else if (photo->failed(Data::PhotoSize::Large)) {
				complete({}, {});
			}
		}, [=] {
			complete({}, {});
		}, wait->lifetime);
	}

	void downloadDocument(
			not_null<Main::Session*> source,
			not_null<DocumentData*> doc,
			FullMsgId originId,
			Fn<void(QString)> done) {
		const auto view = doc->createMediaView();
		const auto preferredName = doc->filename();
		const auto mime = doc->mimeString();

		// 1. Check if already on disk.
		const auto loc = doc->location(true);
		if (!loc.isEmpty() && loc.accessEnable()) {
			const auto existingPath = loc.name();
			loc.accessDisable();
			if (QFileInfo::exists(existingPath)) {
				const auto tempCopy = MakeTempFilePath(
					preferredName.isEmpty() ? existingPath : preferredName,
					mime);
				if (QFile::copy(existingPath, tempCopy)) {
					done(tempCopy);
					return;
				}
				done(existingPath);
				return;
			}
		}

		// 2. Check if already in memory cache.
		if (view->loaded(true) && !view->bytes().isEmpty()) {
			const auto tempPath = MakeTempFilePath(preferredName, mime);
			auto file = QFile(tempPath);
			if (file.open(QIODevice::WriteOnly)
				&& file.write(view->bytes()) == view->bytes().size()) {
				file.close();
				done(tempPath);
				return;
			}
		}

		// 3. Download via source session into our temp path.
		const auto tempPath = MakeTempFilePath(preferredName, mime);
		doc->save(originId, tempPath, LoadFromCloudOrLocal, false);

		auto tryResolve = [=]() -> QString {
			if (QFileInfo::exists(tempPath) && !doc->loading()) {
				return tempPath;
			}
			const auto currentLoc = doc->location(true);
			if (!currentLoc.isEmpty() && currentLoc.accessEnable()) {
				const auto path = currentLoc.name();
				currentLoc.accessDisable();
				if (QFileInfo::exists(path) && !doc->loading()) {
					return path;
				}
			}
			if (view->loaded(true) && !view->bytes().isEmpty()) {
				auto file = QFile(tempPath);
				if (file.open(QIODevice::WriteOnly)
					&& file.write(view->bytes()) == view->bytes().size()) {
					file.close();
					return tempPath;
				}
			}
			return QString();
		};

		if (const auto ready = tryResolve(); !ready.isEmpty()) {
			done(ready);
			return;
		}

		struct WaitState {
			std::shared_ptr<Data::DocumentMedia> view;
			Fn<void(QString)> done;
			rpl::lifetime lifetime;
			base::Timer timeout;
			bool finished = false;
		};
		const auto wait = std::make_shared<WaitState>();
		wait->view = view;
		wait->done = std::move(done);
		const auto self = shared_from_this();

		auto complete = [wait](QString path) {
			if (wait->finished) {
				return;
			}
			wait->finished = true;
			const auto keepAlive = wait;
			auto cb = base::take(wait->done);
			wait->timeout.cancel();
			wait->timeout.setCallback(nullptr);
			wait->lifetime.destroy();
			wait->view.reset();
			if (cb) {
				cb(std::move(path));
			}
		};

		wait->timeout.setCallback([complete] {
			complete(QString());
		});
		wait->timeout.callOnce(kDownloadTimeout);

		source->downloaderTaskFinished(
		) | rpl::on_next_done([=] {
			if (!self->_sourceSession) {
				complete(QString());
				return;
			}
			if (const auto ready = tryResolve(); !ready.isEmpty()) {
				complete(ready);
			} else if (!doc->loading() || doc->cancelled()) {
				complete(QString());
			}
		}, [=] {
			complete(QString());
		}, wait->lifetime);
	}

	void sendPreparedUnit(const PreparedUnit &unit) {
		const auto target = _targetSession.get();
		if (!target) {
			++_failedUnits;
			return;
		}
		auto queuedAny = false;
		for (const auto &ref : _targets) {
			const auto thread = ResolveTarget(target, ref);
			if (!thread) {
				_hadMissingTarget = true;
				continue;
			}
			sendCommentIfNeeded(target);
			auto action = Api::SendAction(thread, _options);
			action.clearDraft = false;

			switch (unit.kind) {
			case PreparedUnit::Kind::Text: {
				if (unit.text.text.isEmpty()) {
					break;
				}
				auto msg = Api::MessageToSend(action);
				msg.textWithTags = unit.text;
				msg.webPage = unit.webPage;
				target->api().sendMessage(std::move(msg));
				queuedAny = true;
			} break;

			case PreparedUnit::Kind::Photo: {
				auto imgCopy = unit.photo.image;
				auto bytesCopy = unit.photo.bytes;
				auto list = Storage::PrepareMediaFromImage(
					std::move(imgCopy),
					std::move(bytesCopy),
					st::sendMediaPreviewSize);
				if (list.files.empty()) {
					break;
				}
				list.files.front().caption = unit.photo.caption;
				list.files.front().spoiler = unit.photo.spoiler;
				action.options.invertCaption = unit.photo.invertCaption;
				target->api().sendFiles(
					std::move(list),
					SendMediaType::Photo,
					nullptr,
					action);
				queuedAny = true;
			} break;

			case PreparedUnit::Kind::Document: {
				if (unit.document.isVoice || unit.document.isVideoMessage) {
					auto file = QFile(unit.document.filePath);
					if (file.open(QIODevice::ReadOnly)) {
						auto bytes = file.readAll();
						file.close();
						if (!bytes.isEmpty()) {
							target->api().sendVoiceMessage(
								std::move(bytes),
								unit.document.voiceWaveform,
								unit.document.voiceDuration,
								unit.document.isVideoMessage,
								nullptr,
								action);
							if (!unit.document.caption.text.isEmpty()) {
								auto captionMsg = Api::MessageToSend(action);
								captionMsg.textWithTags = unit.document.caption;
								target->api().sendMessage(std::move(captionMsg));
							}
							queuedAny = true;
							break;
						}
					}
				}
				auto list = Storage::PrepareMediaList(
					QStringList{ unit.document.filePath },
					st::sendMediaPreviewSize,
					target->premium());
				if (list.files.empty()) {
					break;
				}
				auto &prepared = list.files.front();
				prepared.caption = unit.document.caption;
				prepared.spoiler = unit.document.spoiler;
				if (!unit.document.displayName.isEmpty()) {
					prepared.displayName = unit.document.displayName;
				}
				action.options.invertCaption = unit.document.invertCaption;
				target->api().sendFiles(
					std::move(list),
					unit.document.mediaType,
					nullptr,
					action);
				queuedAny = true;
			} break;

			case PreparedUnit::Kind::Album: {
				auto combined = Ui::PreparedList();
				for (const auto &entry : unit.albumItems) {
					if (entry.isPhoto) {
						auto imgCopy = entry.photo.image;
						auto bytesCopy = entry.photo.bytes;
						auto one = Storage::PrepareMediaFromImage(
							std::move(imgCopy),
							std::move(bytesCopy),
							st::sendMediaPreviewSize);
						if (!one.files.empty()) {
							one.files.front().caption = entry.photo.caption;
							one.files.front().spoiler = entry.photo.spoiler;
							combined.files.push_back(std::move(one.files.front()));
						}
					} else {
						auto one = Storage::PrepareMediaList(
							QStringList{ entry.document.filePath },
							st::sendMediaPreviewSize,
							target->premium());
						if (!one.files.empty()) {
							auto &prepared = one.files.front();
							prepared.caption = entry.document.caption;
							prepared.spoiler = entry.document.spoiler;
							if (!entry.document.displayName.isEmpty()) {
								prepared.displayName = entry.document.displayName;
							}
							combined.files.push_back(std::move(prepared));
						}
					}
				}
				if (combined.files.empty()) {
					break;
				}
				const auto album = (combined.files.size() > 1)
					? std::make_shared<SendingAlbum>()
					: nullptr;
				target->api().sendFiles(
					std::move(combined),
					unit.albumMediaType,
					album,
					action);
				queuedAny = true;
			} break;

			case PreparedUnit::Kind::Contact: {
				target->api().shareContact(
					unit.contact.phoneNumber,
					unit.contact.firstName,
					unit.contact.lastName,
					action);
				queuedAny = true;
			} break;

			case PreparedUnit::Kind::Location: {
				Api::SendLocation(action, unit.lat, unit.lon);
				queuedAny = true;
			} break;

			case PreparedUnit::Kind::Poll: {
				if (unit.poll) {
					auto targetPoll = PollData(&target->data(), PollId(0));
					targetPoll.question = unit.poll->question;
					targetPoll.solution = unit.poll->solution;
					targetPoll.closePeriod = unit.poll->closePeriod;
					targetPoll.setFlags(unit.poll->flags);
					targetPoll.answers.reserve(unit.poll->answers.size());
					for (const auto &answer : unit.poll->answers) {
						auto copy = PollAnswer();
						copy.text = answer.text;
						copy.option = answer.option;
						copy.correct = answer.correct;
						targetPoll.answers.push_back(std::move(copy));
					}
					target->api().polls().create(
						targetPoll,
						unit.pollText,
						action,
						[] {},
						[](bool) {});
					queuedAny = true;
				}
			} break;

			case PreparedUnit::Kind::Dice: {
				auto msg = Api::MessageToSend(action);
				msg.textWithTags = { unit.diceEmoji, {} };
				Api::SendDice(msg);
				queuedAny = true;
			} break;

			case PreparedUnit::Kind::Sticker:
				break;
			}
		}
		if (queuedAny) {
			++_sentUnits;
		} else {
			++_failedUnits;
		}
	}

	void finish(bool) {
		if (const auto done = base::take(_done)) {
			done();
		}
	}

	std::shared_ptr<Ui::Show> _show;
	base::weak_ptr<Main::Session> _sourceSession;
	base::weak_ptr<Main::Session> _targetSession;
	QString _targetAccountName;
	MessageIdsList _msgIds;
	std::vector<TargetRef> _targets;
	TextWithTags _comment;
	Api::SendOptions _options;
	Data::ForwardOptions _forwardOptions = Data::ForwardOptions::PreserveInfo;
	std::optional<TimeId> _videoTimestamp;
	Fn<void()> _done;
	std::deque<RawEntry> _queue;
	std::vector<TargetRef> _nativeSucceededTargets;
	int _sentUnits = 0;
	int _failedUnits = 0;
	int _failedTargetCount = 0;
	bool _hadMissingTarget = false;
	bool _commentSent = false;

};

} // namespace

std::vector<not_null<Main::Session*>> AuthedSessions(
		not_null<Main::Session*> sourceSession) {
	auto result = std::vector<not_null<Main::Session*>>();
	for (const auto &account : sourceSession->domain().orderedAccounts()) {
		if (account->sessionExists()) {
			result.push_back(&account->session());
		}
	}
	return result;
}

object_ptr<ForwardAccountStrip> CreateForwardAccountStrip(
		not_null<Ui::RpWidget*> parent,
		not_null<Main::Session*> sourceSession,
		not_null<Main::Session*> selectedSession,
		Fn<void(not_null<Main::Session*>)> onSelect,
		const style::color *bgOverride) {
	if (!ExtraFeatureEnabled(ExtraFeature::ForwardFromAccount)) {
		return { nullptr };
	}
	const auto sessions = AuthedSessions(sourceSession);
	if (sessions.size() <= 1) {
		return { nullptr };
	}

	auto options = std::vector<ForwardAccountOption>();
	options.reserve(sessions.size());
	auto byId = std::make_shared<
		base::flat_map<uint64, base::weak_ptr<Main::Session>>
	>();
	for (const auto &session : sessions) {
		const auto self = session->user();
		self->loadUserpic();
		const auto id = self->id.value;
		const auto weakSession = base::make_weak(session.get());
		byId->emplace(id, weakSession);
		auto userpic = std::make_shared<Ui::PeerUserpicView>();
		options.push_back({
			.id = id,
			.name = self->name(),
			.username = self->username(),
			.isSource = (session == sourceSession),
			.paintAvatar = [=](
					QPainter &p,
					int x,
					int y,
					int outerWidth,
					int size) {
				if (const auto strong = weakSession.get()) {
					strong->user()->paintUserpicLeft(
						p,
						*userpic,
						x,
						y,
						outerWidth,
						size);
				}
			},
		});
	}

	auto strip = object_ptr<ForwardAccountStrip>(
		parent,
		std::move(options),
		selectedSession->user()->id.value,
		[byId, onSelect = std::move(onSelect)](uint64 id) {
			const auto i = byId->find(id);
			if (i != byId->end()) {
				if (const auto strong = i->second.get()) {
					if (onSelect) {
						onSelect(strong);
					}
				}
			}
		},
		bgOverride);
	const auto raw = strip.data();
	for (const auto &session : sessions) {
		session->downloaderTaskFinished(
		) | rpl::on_next([=] {
			raw->updateAvatars();
		}, raw->lifetime());
	}
	return strip;
}

void ForwardMessagesAcrossAccounts(CrossAccountForwardRequest &&request) {
	const auto transfer = std::make_shared<CrossAccountTransfer>(
		std::move(request));
	transfer->start();
}

} // namespace Ovygram
