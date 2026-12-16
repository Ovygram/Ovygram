#include "ovygram/forward_copy.h"

#include "ovygram/extra_features.h"
#include "ovygram/i18n.h"
#include "apiwrap.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_document_media.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "storage/storage_media_prepare.h"
#include "storage/localimageloader.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"
#include "styles/style_boxes.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>

namespace Ovygram {
namespace {

bool IsAllowedMedia(const Data::Media *media) {
	if (!media) {
		return true;
	}
	if (media->invoice()) {
		return false;
	}
	return media->photo() || media->document() || media->webpage();
}

// Keep the job and its media views alive until every selected attachment is
// complete. Never silently replace a failed attachment with its caption.
class CopyJob final : public QObject {
public:
	CopyJob(not_null<Main::Session*> session, Data::ResolvedForwardDraft draft,
		Api::SendAction action, FnMut<void()> done)
	: QObject(), _session(session), _draft(std::move(draft))
	, _action(action), _done(std::move(done)) {
		session->lifetime().add([weak = QPointer<CopyJob>(this)] { if (weak) delete weak.data(); });
		_action.clearDraft = false;
		if (!_directory->isValid()) { fail(); return; }
		auto index = 0;
		for (const auto item : _draft.items) {
			Entry entry;
			entry.id = item->fullId();
			if (const auto media = item->media()) {
				if (!IsAllowedMedia(media)) { fail(); return; }
				if (const auto document = media->document()) {
					entry.document = document->createMediaView();
					auto fileName = QFileInfo(document->filename()).fileName();
					if (fileName.isEmpty()) {
						fileName = document->isVideoMessage()
							? u"round.mp4"_q
							: document->isVoiceMessage()
							? u"voice.ogg"_q
							: document->isVideoFile()
							? u"video.mp4"_q
							: u"file"_q;
					}
					entry.path = _directory->filePath(QString::number(index++)
						+ u"-"_q + fileName);
					document->save(Data::FileOrigin(item->fullId()), entry.path);
				} else if (const auto photo = media->photo()) {
					entry.photo = photo->createMediaView();
					entry.path = _directory->filePath(QString::number(index++) + u".jpg"_q);
					photo->load(Data::FileOrigin(item->fullId()));
				}
			}
			_entries.push_back(std::move(entry));
		}
		connect(&_timer, &QTimer::timeout, this, [this] { check(); });
		_timer.start(150);
		check();
	}

private:
	struct Entry {
		FullMsgId id;
		QString path;
		QByteArray voiceBytes;
		std::shared_ptr<Data::DocumentMedia> document;
		std::shared_ptr<Data::PhotoMedia> photo;
	};
	void fail() {
		_timer.stop();
		Ui::Toast::Show(Tr(u"Could not prepare the messages. Nothing was forwarded.",
			u"Не удалось подготовить сообщения. Ничего не переслано."));
		deleteLater();
	}
	void check() {
		if (!ExtraFeatureEnabled(ExtraFeature::SaveProtectedMedia)) { fail(); return; }
		if (++_ticks > 6000) { fail(); return; }
		for (const auto &entry : _entries) {
			const auto item = _session->data().message(entry.id);
			if (!item || item->isEphemeral()) { fail(); return; }
			if (const auto media = item->media(); !IsAllowedMedia(media)) {
				fail(); return;
			}
			if (entry.document) {
				const auto document = entry.document->owner();
				if (document->loading()) return;
				if (document->cancelled() || document->status == FileDownloadFailed
					|| QFileInfo(entry.path).size() != document->size) { fail(); return; }
			} else if (entry.photo && !entry.photo->loaded()) {
				const auto photo = entry.photo->owner();
				if (photo->failed(Data::PhotoSize::Large)) { fail(); return; }
				return;
			}
		}
		_timer.stop();
		auto prepared = Ui::PreparedList();
		// Materialize all media first, so preparation failures cannot yield a
		// partial album or text-only substitutes.
		for (auto &entry : _entries) {
			const auto item = _session->data().message(entry.id);
			if (!entry.document && !entry.photo) continue;
			if (entry.document && (entry.document->owner()->isVoiceMessage()
				|| entry.document->owner()->isVideoMessage())) {
				auto input = QFile(entry.path);
				if (!input.open(QIODevice::ReadOnly)) { fail(); return; }
				entry.voiceBytes = input.readAll();
				if (entry.voiceBytes.size() != entry.document->owner()->size) { fail(); return; }
				continue;
			}
			if (entry.photo && !entry.photo->saveToFile(entry.path)) { fail(); return; }
			auto list = Storage::PrepareMediaList(QStringList{ entry.path },
				st::sendMediaPreviewSize, _session->premium());
			if (list.error != Ui::PreparedList::Error::None || list.files.empty()) { fail(); return; }
			auto &file = list.files.front();
			if (entry.document) file.displayName = entry.document->owner()->filename();
			if (_draft.options != Data::ForwardOptions::NoNamesAndCaptions) {
				const auto &text = item->originalText();
				file.caption = { text.text, TextUtilities::ConvertEntitiesToTextTags(text.entities) };
			}
			const auto directory = _directory;
			file.temporaryPath = std::shared_ptr<const QString>(new QString(entry.path),
				[directory](const QString *path) { delete path; });
			prepared.files.push_back(std::move(file));
		}
		auto fileIndex = 0;
		for (auto i = size_t(0); i < _entries.size(); ++i) {
			const auto item = _session->data().message(_entries[i].id);
			if (!_entries[i].document && !_entries[i].photo) {
				const auto &text = item->originalText();
				if (!text.empty()) {
					auto message = Api::MessageToSend(_action);
					message.textWithTags = { text.text, TextUtilities::ConvertEntitiesToTextTags(text.entities) };
					_session->api().sendMessage(std::move(message));
				}
				continue;
			}
			const auto document = _entries[i].document ? _entries[i].document->owner().get() : nullptr;
			if (document && (document->isVoiceMessage() || document->isVideoMessage())) {
				_session->api().sendVoiceMessage(std::move(_entries[i].voiceBytes),
					document->voice() ? document->voice()->waveform : VoiceWaveform(), document->duration(),
					document->isVideoMessage(), nullptr, _action);
				continue;
			}
			auto list = Ui::PreparedList();
			list.files.push_back(std::move(prepared.files[fileIndex++]));
			const auto groupId = item->groupId();
			while (groupId && i + 1 < _entries.size()) {
				const auto next = _session->data().message(_entries[i + 1].id);
				if (!next || next->groupId() != groupId
					|| (!_entries[i + 1].document && !_entries[i + 1].photo)) break;
				list.files.push_back(std::move(prepared.files[fileIndex++]));
				++i;
			}
			const auto photoVideo = ranges::any_of(list.files, [](const Ui::PreparedFile &file) {
				return file.type == Ui::PreparedFile::Type::Photo
					|| file.type == Ui::PreparedFile::Type::Video;
			});
			const auto type = (!document || document->isVideoFile() || document->isGifv()
				|| (list.files.size() > 1 && photoVideo)) ? SendMediaType::Photo : SendMediaType::File;
			const auto album = list.files.size() > 1 ? std::make_shared<SendingAlbum>() : nullptr;
			_session->api().sendFiles(std::move(list), type, album, _action);
		}
		if (_done) _done();
		deleteLater();
	}
	const not_null<Main::Session*> _session;
	Data::ResolvedForwardDraft _draft;
	Api::SendAction _action;
	FnMut<void()> _done;
	std::shared_ptr<QTemporaryDir> _directory = std::make_shared<QTemporaryDir>();
	std::vector<Entry> _entries;
	QTimer _timer;
	int _ticks = 0;
};
} // namespace

bool NeedsForwardCopy(not_null<HistoryItem*> item) {
	if (!ExtraFeatureEnabled(ExtraFeature::SaveProtectedMedia)) {
		return false;
	}
	const auto media = item->media();
	const auto hasTtlMedia = media && media->ttlSeconds();
	return item->forbidsForwardRaw()
		|| !item->history()->peer->allowsForwardingRaw()
		|| hasTtlMedia;
}

void ForwardCopy(not_null<Main::Session*> session, Data::ResolvedForwardDraft draft,
		Api::SendAction action, FnMut<void()> done) {
	new CopyJob(session, std::move(draft), action, std::move(done));
}
} // namespace Ovygram
