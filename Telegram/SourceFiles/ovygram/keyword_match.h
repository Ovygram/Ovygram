#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>

namespace Ovygram::Keywords {

inline QString Normalize(QString word) {
	word.replace(QChar(u'ё'), QChar(u'е')).replace(QChar(u'Ё'), QChar(u'Е'));
	// Irregular diminutives have a different stem in the plural.
	static const auto endings = QRegularExpression(
		QStringLiteral("(?:енок|енка|енку|енком|енке|ята|ятам|ятами|ятах|ят|ики|ика|ику|иком|ике|иков|икам|иками|иках|ик|очка|очки|очкой|очку|ами|ями|ого|ему|ому|ая|ую|ое|ые|ой|ый|ий|ах|ях|ам|ям|ом|ов|ев|ет|ют|ла|ло|ли|а|я|у|ю|ы|и|е|о)$"),
		QRegularExpression::CaseInsensitiveOption);
	const auto match = endings.match(word);
	if (match.hasMatch() && match.capturedStart() >= 3) {
		word.truncate(match.capturedStart());
		// A past tense singular may be the only form ending in л.
		if (word.endsWith(QChar(u'л')) && word.size() > 3
				&& match.capturedLength() == 1) {
			word.chop(1);
		}
	} else if (word.size() > 3 && word.endsWith(QChar(u'л'))) {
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

inline QRegularExpression Expression(const QJsonObject &rule) {
	auto pattern = rule.value("pattern").toString();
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

inline bool Matches(const QJsonObject &rule, const QString &text) {
	const auto sensitive = rule.value("case").toBool();
	const auto exclude = rule.value("exclude").toString();
	if (!exclude.isEmpty() && text.contains(exclude,
			sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive)) {
		return false;
	}
	const auto similar = rule.value("similar").toBool() && !rule.value("regex").toBool();
	const auto pattern = rule.value("pattern").toString();
	if (pattern.isEmpty() || (similar && Phrase(pattern, sensitive).isEmpty())) {
		return false;
	}
	const auto re = Expression(rule);
	return re.isValid() && re.match(similar ? Phrase(text, sensitive) : text).hasMatch();
}

} // namespace Ovygram::Keywords
