#pragma once

#include "ovygram/i18n.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>

#include <utility>

namespace Ovygram::Keywords {

inline constexpr auto MaxPatternsPerRule = 20;

enum class ChatScope {
	All = 0,
	Include = 1,
	Exclude = 2,
};

struct TemplateValues {
	QString keyword;
	QString chat;
	QString link;
	QString sender;
	QString text;
};

inline bool IsLatinWord(const QString &word) {
	if (word.isEmpty()) {
		return false;
	}
	for (const auto ch : word) {
		const auto u = ch.unicode();
		if (!((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z'))) {
			return false;
		}
	}
	return true;
}

inline QString NormalizeEnglish(QString word) {
	if (word.size() < 4) {
		return word;
	}
	const auto lower = word.toLower();
	if (lower.endsWith(u"ies"_q)) {
		word.chop(3);
		word.append(word.back().isUpper() ? QChar(u'Y') : QChar(u'y'));
		return word;
	}
	if (lower.endsWith(u"ied"_q)) {
		word.chop(3);
		word.append(word.back().isUpper() ? QChar(u'Y') : QChar(u'y'));
		return word;
	}
	if (word.size() >= 5 && (lower.endsWith(u"ches"_q) || lower.endsWith(u"shes"_q)
			|| lower.endsWith(u"sses"_q) || lower.endsWith(u"xes"_q)
			|| lower.endsWith(u"zes"_q))) {
		word.chop(2);
	} else if (lower.endsWith(u's') && !lower.endsWith(u"ss"_q)
			&& !lower.endsWith(u"us"_q) && !lower.endsWith(u"is"_q)) {
		word.chop(1);
	}
	const auto afterPlural = word.toLower();
	auto strippedVerb = false;
	if (afterPlural.endsWith(u"ing"_q) && word.size() >= 6) {
		word.chop(3);
		strippedVerb = true;
	} else if (afterPlural.endsWith(u"ed"_q) && word.size() >= 5) {
		word.chop(2);
		strippedVerb = true;
	}
	if (strippedVerb && word.size() >= 4) {
		const auto last = word.at(word.size() - 1).toLower();
		const auto prev = word.at(word.size() - 2).toLower();
		if (last == prev && last != QChar(u'l') && last != QChar(u's') && last != QChar(u'z')) {
			word.chop(1);
		}
	}
	if (word.size() >= 5) {
		const auto tail = word.toLower();
		if (tail.endsWith(u'e') && !tail.endsWith(u"ee"_q) && !tail.endsWith(u"ie"_q)
				&& !tail.endsWith(u"ye"_q) && !tail.endsWith(u"oe"_q)
				&& !tail.endsWith(u"ue"_q)) {
			word.chop(1);
		}
	}
	return word;
}

inline QString Normalize(QString word) {
	if (IsLatinWord(word)) {
		return NormalizeEnglish(std::move(word));
	}
	word.replace(QChar(u'ё'), QChar(u'е')).replace(QChar(u'Ё'), QChar(u'Е'))
		.replace(QChar(u'ґ'), QChar(u'г')).replace(QChar(u'Ґ'), QChar(u'Г'));
	// Russian and Ukrainian inflectional / diminutive endings.
	static const auto endings = QRegularExpression(
		QStringLiteral("(?:енок|енка|енку|енком|енке|енята|енятам|енятами|енятах|еняти|енят|еня|ята|ятам|ятами|ятах|ят|ики|ика|ику|иком|ике|иков|икам|иками|иках|иків|ик|іки|іка|іку|іком|іків|ікам|іками|іках|ік|очка|очки|очку|очкою|очкой|очці|очок|ечка|ечки|ечку|ечкою|ечкой|ечці|ечок|ннями|нням|ннях|ння|нню|нь|ами|ями|ими|іми|ого|ему|ому|ові|еві|єві|ою|ею|єю|ая|яя|ую|юю|ое|ее|ые|ие|ой|ый|ий|ій|ей|их|іх|им|ім|ої|еї|єї|ів|їв|ах|ях|ам|ям|ом|ем|єм|ов|ев|єв|ють|ать|ять|уть|ить|їть|емо|ємо|имо|їмо|ете|єте|ите|їте|ет|єт|ют|еш|єш|иш|їш|ла|ло|ли|а|я|у|ю|ы|и|і|ї|е|є|о)$"),
		QRegularExpression::CaseInsensitiveOption);
	const auto endsWithPastMarker = [](const QString &s) {
		const auto tail = s.back().toLower();
		return tail == QChar(u'л') || tail == QChar(u'в');
	};
	const auto match = endings.match(word);
	if (match.hasMatch() && match.capturedStart() >= 3) {
		const auto stripped = match.captured(0).toLower();
		word.truncate(match.capturedStart());
		// Past tense singular may leave trailing л (RU) or в (UK); strip consistently so stems match.
		if (word.size() > 3 && endsWithPastMarker(word)) {
			word.chop(1);
		}
		// Ukrainian feminine instrumental (-ччю, -ттю, -ддю, etc.) doubles the final consonant.
		if (stripped == u"ю"_q && word.size() >= 4
				&& word.at(word.size() - 1).toLower() == word.at(word.size() - 2).toLower()) {
			word.chop(1);
		}
	} else if (word.size() > 3 && endsWithPastMarker(word)) {
		word.chop(1);
	}
	return word;
}

inline QString Phrase(QString text, bool sensitive) {
	static const auto separator = QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+"));
	auto words = (sensitive ? text : text.toCaseFolded()).split(separator, Qt::SkipEmptyParts);
	for (auto &word : words) {
		word = Normalize(word);
	}
	return words.join(QChar(u' '));
}

inline QStringList Patterns(const QJsonObject &rule) {
	auto result = QStringList();
	const auto array = rule.value("patterns").toArray();
	for (const auto &item : array) {
		const auto value = item.toString().trimmed();
		if (!value.isEmpty() && !result.contains(value)) {
			result.push_back(value);
		}
	}
	const auto primary = rule.value("pattern").toString().trimmed();
	if (!primary.isEmpty() && !result.contains(primary)) {
		result.prepend(primary);
	}
	return result;
}

inline QString PatternSummary(const QJsonObject &rule) {
	const auto list = Patterns(rule);
	if (list.isEmpty()) {
		return {};
	}
	if (list.size() <= 3) {
		return list.join(u" / "_q);
	}
	return list.mid(0, 2).join(u" / "_q) + u" +%1"_q.arg(list.size() - 2);
}

inline QRegularExpression Expression(const QJsonObject &rule, QString pattern) {
	if (!rule.value("regex").toBool()) {
		if (rule.value("similar").toBool()) {
			pattern = Phrase(pattern, rule.value("case").toBool());
		}
		pattern = QRegularExpression::escape(pattern);
		if (rule.value("whole").toBool() || rule.value("similar").toBool()) {
			pattern = QStringLiteral("(?<![\\p{L}\\p{N}_])") + pattern
				+ QStringLiteral("(?![\\p{L}\\p{N}_])");
		}
	}
	auto options = QRegularExpression::PatternOptions(
		QRegularExpression::UseUnicodePropertiesOption);
	if (!rule.value("case").toBool()) {
		options |= QRegularExpression::CaseInsensitiveOption;
	}
	return QRegularExpression(QStringLiteral("(*LIMIT_MATCH=50000)(*LIMIT_DEPTH=200)") + pattern, options);
}

inline QRegularExpression Expression(const QJsonObject &rule) {
	return Expression(rule, rule.value("pattern").toString());
}

inline bool MatchesChat(const QJsonObject &rule, quint64 peerIdValue) {
	const auto scope = rule.value("chatScope").toInt(0);
	if (scope != int(ChatScope::Include) && scope != int(ChatScope::Exclude)) {
		return true;
	}
	const auto id = QString::number(peerIdValue);
	const auto chats = rule.value("chats").toArray();
	auto found = false;
	for (const auto &entry : chats) {
		if (entry.toObject().value("id").toString() == id) {
			found = true;
			break;
		}
	}
	return (scope == int(ChatScope::Include)) ? found : !found;
}

inline QString MatchedKeyword(const QJsonObject &rule, const QString &text) {
	const auto sensitive = rule.value("case").toBool();
	const auto exclude = rule.value("exclude").toString();
	if (!exclude.isEmpty() && text.contains(exclude,
			sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive)) {
		return {};
	}
	const auto isRegex = rule.value("regex").toBool();
	const auto similar = rule.value("similar").toBool() && !isRegex;
	const auto haystack = similar ? Phrase(text, sensitive) : text;
	for (const auto &pattern : Patterns(rule)) {
		if (pattern.isEmpty() || (similar && Phrase(pattern, sensitive).isEmpty())) {
			continue;
		}
		const auto re = Expression(rule, pattern);
		if (!re.isValid()) {
			continue;
		}
		const auto match = re.match(haystack);
		if (match.hasMatch()) {
			if (isRegex) {
				const auto captured = match.captured(0);
				return captured.isEmpty() ? pattern : captured;
			}
			return pattern;
		}
	}
	return {};
}

inline bool Matches(const QJsonObject &rule, const QString &text) {
	return !MatchedKeyword(rule, text).isEmpty();
}

inline QString DefaultTemplate() {
	return Tr(
		u"Keyword match · {chat}\n{link}"_q,
		u"Совпадение · {chat}\n{link}"_q);
}

inline QString FormatAlertText(const QString &templ, const TemplateValues &values) {
	const auto source = templ.trimmed().isEmpty() ? DefaultTemplate() : templ;
	static const auto token = QRegularExpression(
		QStringLiteral("\\{(keyword|chat|link|sender|text)\\}"));
	auto result = QString();
	result.reserve(source.size() + 64);
	auto last = qsizetype(0);
	auto it = token.globalMatch(source);
	while (it.hasNext()) {
		const auto match = it.next();
		result.append(QStringView(source).sliced(last, match.capturedStart() - last));
		const auto name = match.capturedView(1);
		if (name == u"keyword"_q) {
			result.append(values.keyword);
		} else if (name == u"chat"_q) {
			result.append(values.chat);
		} else if (name == u"link"_q) {
			result.append(values.link);
		} else if (name == u"sender"_q) {
			result.append(values.sender);
		} else if (name == u"text"_q) {
			result.append(values.text);
		}
		last = match.capturedEnd();
	}
	result.append(QStringView(source).sliced(last));
	return result;
}

inline QString ChatScopeSummary(const QJsonObject &rule) {
	const auto scope = rule.value("chatScope").toInt(0);
	if (scope != int(ChatScope::Include) && scope != int(ChatScope::Exclude)) {
		return {};
	}
	const auto chats = rule.value("chats").toArray();
	auto names = QStringList();
	names.reserve(chats.size());
	for (const auto &entry : chats) {
		const auto name = entry.toObject().value("name").toString().trimmed();
		if (!name.isEmpty()) {
			names.push_back(name);
		}
	}
	const auto count = int(chats.size());
	if (!count) {
		return (scope == int(ChatScope::Include))
			? Tr(u"Only selected (none)"_q, u"Только выбранные (0)"_q)
			: Tr(u"Except selected (none)"_q, u"Кроме выбранных (0)"_q);
	}
	if (names.size() == count && count <= 2) {
		const auto joined = names.join(u", "_q);
		return (scope == int(ChatScope::Include))
			? Tr(u"Only: %1"_q, u"Только: %1"_q).arg(joined)
			: Tr(u"Except: %1"_q, u"Кроме: %1"_q).arg(joined);
	}
	return (scope == int(ChatScope::Include))
		? Tr(u"Only %1 chats"_q, u"Только в %1 чатах"_q).arg(count)
		: Tr(u"Except %1 chats"_q, u"Кроме %1 чатов"_q).arg(count);
}

} // namespace Ovygram::Keywords
