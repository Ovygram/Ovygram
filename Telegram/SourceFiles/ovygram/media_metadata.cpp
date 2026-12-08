#include "ovygram/media_metadata.h"

#include "ffmpeg/ffmpeg_bytes_io_wrap.h"

#include <QtCore/QDateTime>

#include <array>

namespace Ovygram {
namespace {

using Kind = MediaDate::Kind;

[[nodiscard]] QString FormatDate(const char *text) {
	const auto value = QString::fromUtf8(text).trimmed();
	if (const auto date = QDate::fromString(value, Qt::ISODate);
			value.size() == 10 && date.isValid()) {
		return date.toString(Qt::ISODate);
	}
	const auto time = QDateTime::fromString(value, Qt::ISODate);
	if (!time.isValid()) {
		return {};
	}
	auto result = time.toString(u"yyyy-MM-dd HH:mm:ss"_q);
	if (time.timeSpec() == Qt::UTC) {
		result += u" UTC"_q;
	} else if (time.timeSpec() == Qt::OffsetFromUTC) {
		result += u" "_q + time.toString(u"ttt"_q);
	}
	return result;
}

[[nodiscard]] QString ReadTag(const AVDictionary *tags, const char *key) {
	const auto entry = av_dict_get(tags, key, nullptr, 0);
	return entry ? FormatDate(entry->value) : QString();
}

[[nodiscard]] MediaDate ReadDate(const AVFormatContext &format) {
	constexpr auto kTags = std::array{
		std::pair("com.apple.quicktime.creationdate", Kind::Recorded),
		std::pair("recording_time", Kind::Recorded),
		std::pair("recording_date", Kind::Recorded),
		std::pair("date_recorded", Kind::Recorded),
		std::pair("recorded_at", Kind::Recorded),
		std::pair("creation_time", Kind::Created),
		std::pair("date", Kind::Tagged),
		std::pair("encoding_time", Kind::Tagged),
	};
	// MP4 commonly has container-level tags, while Ogg/Opus uses stream tags.
	for (const auto &[key, kind] : kTags) {
		if (auto value = ReadTag(format.metadata, key); !value.isEmpty()) {
			return { kind, std::move(value) };
		}
		for (auto i = 0U; i != format.nb_streams; ++i) {
			const auto stream = format.streams[i];
			const auto type = stream->codecpar->codec_type;
			if (type == AVMEDIA_TYPE_AUDIO
				|| (type == AVMEDIA_TYPE_VIDEO
					&& !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC))) {
				if (auto value = ReadTag(stream->metadata, key); !value.isEmpty()) {
					return { kind, std::move(value) };
				}
			}
		}
	}
	return { Kind::Missing };
}

} // namespace

MediaDate ReadMediaDate(const QString &path, const QByteArray &bytes) {
	using namespace FFmpeg;
	auto file = ReadFileWrap();
	auto memory = ReadBytesWrap();
	auto format = FormatPointer();
	if (!bytes.isEmpty()) {
		memory.size = bytes.size();
		memory.data = reinterpret_cast<const uchar*>(bytes.constData());
		format = MakeFormatPointer(
			&memory, &ReadBytesWrap::Read, nullptr, &ReadBytesWrap::Seek);
	} else if (!path.isEmpty()) {
		file.file.setFileName(path);
		if (file.file.open(QIODevice::ReadOnly) && !file.file.isSequential()) {
			format = MakeFormatPointer(
				&file, &ReadFileWrap::Read, nullptr, &ReadFileWrap::Seek);
		}
	}
	return format ? ReadDate(*format) : MediaDate();
}

} // namespace Ovygram
