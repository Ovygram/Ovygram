#include "ovygram/plugin_widgets.h"
#include "ovygram/plugin_install.h"

#include "ovygram/plugin_elements.h"
#include "core/application.h"
#include "ui/wrap/vertical_layout.h"
#include "ovygram/protected_ui.h"

#include <QtCore/QJsonArray>
#include <QtCore/QMetaProperty>
#include <QtCore/QPointer>
#include <QtGui/QKeyEvent>
#include <QtGui/QCursor>
#include <QtGui/QKeySequence>
#include <QtGui/QMouseEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <typeinfo>
#include <vector>

#ifndef _MSC_VER
#include <cxxabi.h>
#endif // !_MSC_VER

namespace Ovygram::Widgets {
namespace {

constexpr auto kHandleProperty = "_ovygram_handle";
constexpr auto kMaximumTreeNodes = 3000;
constexpr auto kMaximumDepth = 32;

struct Selector {
	QString className;
	QString ancestor;
	QString name;
	QString accessible;
	QString element;
	int index = -1;
};

struct Rule {
	QString installationId;
	Selector selector;
	QString action; // "hide", "click" or "available".
	QString position;
	bool replace = false;
	bool contextual = false;
	std::vector<QPointer<QWidget>> hidden; // Hidden by this rule, to restore.
};

struct KeyRule {
	QString installationId;
	QKeySequence sequence;
	QString element; // Only while the focus is inside this element.
	bool replace = false;
	bool exclusive = false;
};

class Filter final : public QObject {
protected:
	bool eventFilter(QObject *watched, QEvent *e) override;
};

struct State {
	std::map<quint64, QPointer<QWidget>> handles;
	quint64 nextHandle = 0;
	std::map<QString, Rule> rules; // Rule ID -> rule.
	std::map<QWidget*, std::function<QJsonObject()>> placementContexts;
	std::map<QString, KeyRule> keys; // Rule ID -> key rule.
	std::function<void(QJsonObject)> send;
	std::unique_ptr<Filter> filter;
	struct KeyIdentity {
		const QEvent *event = nullptr;
		quint64 timestamp = 0;
		int key = 0;
		int modifiers = 0;

		friend bool operator==(const KeyIdentity &, const KeyIdentity &) = default;
	};
	KeyIdentity lastKey;
};

State &Get() {
	// Leaked on purpose: the filter must outlive every widget.
	static const auto result = new State();
	return *result;
}

[[nodiscard]] QString ClassName(const QWidget *widget) {
	const auto raw = typeid(*widget).name();
#ifdef _MSC_VER
	auto result = QString::fromLatin1(raw);
	for (const auto prefix : { "class ", "struct " }) {
		if (result.startsWith(QLatin1String(prefix))) {
			result = result.mid(int(strlen(prefix)));
		}
	}
	return result;
#else // _MSC_VER
	auto status = 0;
	const auto demangled = abi::__cxa_demangle(raw, nullptr, nullptr, &status);
	const auto result = QString::fromLatin1(
		(status == 0 && demangled) ? demangled : raw);
	std::free(demangled);
	return result;
#endif // _MSC_VER
}

quint64 HandleOf(QWidget *widget) {
	const auto existing = widget->property(kHandleProperty);
	if (existing.isValid()) {
		return existing.toULongLong();
	}
	auto &state = Get();
	if (state.handles.size() >= 4096) {
		// Handles of destroyed widgets are useless, forget them.
		std::erase_if(state.handles, [](const auto &entry) {
			return !entry.second;
		});
	}
	const auto handle = ++state.nextHandle;
	state.handles.emplace(handle, widget);
	widget->setProperty(kHandleProperty, handle);
	return handle;
}

[[nodiscard]] Selector ParseSelector(const QJsonObject &value) {
	auto result = Selector{
		.className = value.value(u"cls"_q).toString(),
		.ancestor = value.value(u"ancestor"_q).toString(),
		.name = value.value(u"name"_q).toString(),
		.accessible = value.value(u"accessible"_q).toString(),
		.element = value.value(u"element"_q).toString(),
		.index = value.value(u"index"_q).toInt(-1),
	};
	if (result.className.isEmpty() && result.name.isEmpty()
		&& result.accessible.isEmpty() && result.element.isEmpty()) {
		throw std::runtime_error(
			"A selector needs cls, name, accessible or element.");
	}
	return result;
}

[[nodiscard]] bool MatchesSelf(QWidget *widget, const Selector &selector) {
	if (InstallationUiActive() || ProtectedFromPlugins(widget)) return false;
	if (!selector.className.isEmpty()
		&& ClassName(widget) != selector.className) {
		return false;
	} else if (!selector.name.isEmpty()
		&& widget->objectName() != selector.name) {
		return false;
	} else if (!selector.accessible.isEmpty()
		&& widget->accessibleName() != selector.accessible) {
		return false;
	} else if (!selector.element.isEmpty()
		&& widget->property("_ovygram_element").toString() != selector.element) {
		return false;
	} else if (!selector.ancestor.isEmpty()) {
		auto parent = widget->parentWidget();
		while (parent && ClassName(parent) != selector.ancestor) {
			parent = parent->parentWidget();
		}
		if (!parent) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool Matches(QWidget *widget, const Selector &selector) {
	if (!MatchesSelf(widget, selector)) {
		return false;
	} else if (selector.index < 0) {
		return true;
	}
	// index counts matching siblings under the same parent.
	const auto parent = widget->parentWidget();
	if (!parent) {
		return selector.index == 0;
	}
	auto index = 0;
	for (const auto child : parent->children()) {
		const auto sibling = qobject_cast<QWidget*>(child);
		if (!sibling || !MatchesSelf(sibling, selector)) {
			continue;
		} else if (sibling == widget) {
			return index == selector.index;
		}
		++index;
	}
	return false;
}

[[nodiscard]] Rule *HidingRule(QWidget *widget) {
	for (auto &[id, rule] : Get().rules) {
		if (rule.action == u"hide"_q && Matches(widget, rule.selector)) {
			return &rule;
		}
	}
	return nullptr;
}

[[nodiscard]] bool HiddenByRule(QWidget *widget) {
	return HidingRule(widget) != nullptr;
}

void HideMatching(QWidget *widget) {
	if (widget->isHidden()) {
		return;
	} else if (const auto rule = HidingRule(widget)) {
		widget->hide();
		const auto known = std::find(
			begin(rule->hidden),
			end(rule->hidden),
			widget);
		if (known == end(rule->hidden)) {
			rule->hidden.emplace_back(widget);
		}
	}
}

// Shows what removed rules hid. A widget another rule still hides moves to
// that rule, so it is shown when that rule is removed too.
void Restore(std::vector<QPointer<QWidget>> hidden) {
	for (const auto &widget : hidden) {
		if (!widget || !widget->isHidden()) {
			continue;
		} else if (const auto rule = HidingRule(widget.data())) {
			const auto known = std::find(
				begin(rule->hidden),
				end(rule->hidden),
				widget);
			if (known == end(rule->hidden)) {
				rule->hidden.push_back(widget);
			}
		} else {
			widget->show();
		}
	}
}

void ApplyToAll() {
	auto widgets = std::vector<QPointer<QWidget>>();
	const auto all = QApplication::allWidgets();
	widgets.reserve(all.size());
	for (const auto widget : all) {
		widgets.emplace_back(widget);
	}
	for (const auto &widget : widgets) {
		if (widget) {
			HideMatching(widget.data());
		}
	}
}

void EnsureFilter() {
	auto &state = Get();
	if (!state.filter) {
		state.filter = std::make_unique<Filter>();
		qApp->installEventFilter(state.filter.get());
	}
}

void Send(const QString &installationId, const QString &type, const QString &ruleId) {
	if (const auto &send = Get().send) {
		send(QJsonObject{
			{ u"installation_id"_q, installationId },
			{ u"type"_q, type },
			{ u"rule_id"_q, ruleId },
		});
	}
}

[[nodiscard]] bool InsideElement(QObject *watched, const QString &element) {
	if (element.isEmpty()) {
		return true;
	}
	for (auto widget = qobject_cast<QWidget*>(watched); widget;
			widget = widget->parentWidget()) {
		if (widget->property("_ovygram_element").toString() == element) {
			return true;
		}
	}
	return false;
}

// Key rules that match this key event in this widget.
[[nodiscard]] std::vector<std::pair<QString, QString>> MatchingKeys(
		QObject *watched,
		QKeyEvent *key,
		bool &replace) {
	auto result = std::vector<std::pair<QString, QString>>();
	const auto pressed = QKeySequence(key->keyCombination());
	for (const auto &[id, rule] : Get().keys) {
		if (rule.exclusive && (Core::App().passcodeLocked() || ProtectedSurfaceExists())) continue;
		if (rule.sequence.matches(pressed) == QKeySequence::ExactMatch
			&& InsideElement(watched, rule.element)) {
			replace = replace || rule.replace;
			result.emplace_back(rule.installationId, id);
		}
	}
	return result;
}

QJsonArray Positions(QWidget *widget);

// Resolve selectors after Qt has finished showing and laying out the widget.
void ReportMountTargets(QWidget *widget) {
	const auto weak = QPointer<QWidget>(widget);
	QMetaObject::invokeMethod(widget, [weak] {
		if (!weak || !weak->isVisible() || InstallationUiActive()
			|| Core::App().passcodeLocked()) {
			return;
		}
		const auto positions = Positions(weak);
		if (positions.isEmpty()) return;
		auto &state = Get();
		auto matches = std::vector<std::tuple<QString, QString, bool>>();
		for (const auto &[id, rule] : state.rules) {
			if (rule.action != u"available"_q || !positions.contains(rule.position)
				|| !Matches(weak, rule.selector)) {
				continue;
			}
			// Never match a plugin's own descendants recursively.
			auto owned = false;
			for (auto w = weak.data(); w != nullptr; w = w->parentWidget()) {
				if (w->property("_ovygram_inserted").toBool()) { owned = true; break; }
			}
			if (owned || !state.send) continue;
			matches.emplace_back(rule.installationId, id, rule.contextual);
		}
		for (const auto &[owner, id, contextual] : matches) {
			if (!weak || !state.send || ProtectedFromPlugins(weak)) return;
			auto value = QJsonValue(HandleFor(weak));
			if (contextual) {
				const auto provider = state.placementContexts.find(weak.data());
				auto context = (provider == end(state.placementContexts))
					? QJsonObject()
					: provider->second();
				context.insert(u"handle"_q, value);
				context.insert(u"window"_q, HandleFor(weak->window()));
				context.insert(u"name"_q, weak->objectName());
				value = std::move(context);
			}
			state.send(QJsonObject{
				{ u"installation_id"_q, owner }, { u"type"_q, u"widget_available"_q },
				{ u"rule_id"_q, id }, { u"value"_q, value },
			});
		}
	}, Qt::QueuedConnection);
}

bool Filter::eventFilter(QObject *watched, QEvent *e) {
	if (InstallationUiActive() || Core::App().passcodeLocked() || ProtectedFromPlugins(watched)) return false;
	const auto type = e->type();
	auto &state = Get();
	if (type == QEvent::ShortcutOverride && !state.keys.empty()) {
		// Accepting the override delivers the key as a KeyPress instead of
		// triggering a Telegram shortcut, so a replacing rule wins.
		auto replace = false;
		const auto key = static_cast<QKeyEvent*>(e);
		if (qobject_cast<QWidget*>(watched)
			&& !MatchingKeys(watched, key, replace).empty()
			&& replace) {
			e->accept();
			return true;
		}
		return false;
	}
	if (type == QEvent::Show) {
		if (const auto widget = qobject_cast<QWidget*>(watched)) {
			if (std::any_of(state.rules.begin(), state.rules.end(), [](const auto &entry) {
				return entry.second.action == u"available"_q;
			})) ReportMountTargets(widget);
			if (!state.rules.empty() && HiddenByRule(widget)) {
				const auto weak = QPointer<QWidget>(widget);
				QMetaObject::invokeMethod(this, [=] {
					if (weak) {
						HideMatching(weak.data());
					}
				}, Qt::QueuedConnection);
			}
		}
	} else if (type == QEvent::MouseButtonPress
		|| type == QEvent::MouseButtonRelease) {
		const auto widget = qobject_cast<QWidget*>(watched);
		const auto mouse = static_cast<QMouseEvent*>(e);
		if (!widget || mouse->button() != Qt::LeftButton) {
			return false;
		}
		auto replace = false;
		auto matched = std::vector<std::pair<QString, QString>>();
		for (const auto &[id, rule] : state.rules) {
			if (rule.action == u"click"_q && Matches(widget, rule.selector)) {
				replace = replace || rule.replace;
				matched.emplace_back(rule.installationId, id);
			}
		}
		if (type == QEvent::MouseButtonRelease
			&& widget->rect().contains(mouse->position().toPoint())) {
			for (const auto &[installationId, id] : matched) {
				Send(installationId, u"widget_click"_q, id);
			}
		}
		return replace;
	} else if (type == QEvent::KeyPress && !state.keys.empty()) {
		const auto key = static_cast<QKeyEvent*>(e);
		// A key event travels from the focus widget up its parents as the
		// same object; QWindow gets a separate one. Handle each event once.
		// The address alone isn't enough: Qt creates key events on the
		// stack, so every press usually has the same address.
		const auto identity = State::KeyIdentity{
			.event = e,
			.timestamp = key->timestamp(),
			.key = key->key(),
			.modifiers = int(key->modifiers()),
		};
		if (key->isAutoRepeat()
			|| !qobject_cast<QWidget*>(watched)
			|| state.lastKey == identity) {
			return false;
		}
		state.lastKey = identity;
		auto replace = false;
		const auto matched = MatchingKeys(watched, key, replace);
		if (!matched.empty()) {
			for (const auto &[installationId, id] : matched) {
				Send(installationId, u"key"_q, id);
			}
			// Delivered to every widget on the way, so report it once.
			return replace;
		}
	}
	return false;
}

[[nodiscard]] QJsonValue ToJson(const QVariant &value) {
	switch (value.typeId()) {
	case QMetaType::QRect: {
		const auto rect = value.toRect();
		return QJsonArray{ rect.x(), rect.y(), rect.width(), rect.height() };
	}
	case QMetaType::QSize: {
		const auto size = value.toSize();
		return QJsonArray{ size.width(), size.height() };
	}
	case QMetaType::QPoint: {
		const auto point = value.toPoint();
		return QJsonArray{ point.x(), point.y() };
	}
	}
	const auto json = QJsonValue::fromVariant(value);
	return json.isNull() ? QJsonValue(value.toString()) : json;
}

[[nodiscard]] QVariant FromJson(const QJsonValue &value, int typeId) {
	const auto list = value.toArray();
	switch (typeId) {
	case QMetaType::QRect:
		return QRect(list.at(0).toInt(), list.at(1).toInt(),
			list.at(2).toInt(), list.at(3).toInt());
	case QMetaType::QSize:
		return QSize(list.at(0).toInt(), list.at(1).toInt());
	case QMetaType::QPoint:
		return QPoint(list.at(0).toInt(), list.at(1).toInt());
	}
	auto result = value.toVariant();
	if (!result.convert(QMetaType(typeId))) {
		throw std::runtime_error("The value doesn't fit the property type.");
	}
	return result;
}

QJsonArray Positions(QWidget *widget) {
	auto positions = QJsonArray();
	if (!ProtectedFromPlugins(widget) && !CouldCoverProtected(widget, u"geometry"_q)) {
		if (dynamic_cast<Ui::VerticalLayout*>(widget) || qobject_cast<QBoxLayout*>(widget->layout())) {
			positions.push_back(u"inside"_q);
		}
		const auto owner = widget->parentWidget();
		const auto box = owner ? qobject_cast<QBoxLayout*>(owner->layout()) : nullptr;
		if (ProtectedFromPlugins(owner)) return positions;
		const auto parent = dynamic_cast<Ui::VerticalLayout*>(owner);
		if (parent) {
			for (auto i = 0; i < parent->count(); ++i) {
				if (parent->widgetAt(i).get() != widget) continue;
				positions.push_back(u"before"_q);
				positions.push_back(u"after"_q);
				break;
			}
		} else if (box && box->indexOf(widget) >= 0) {
			positions.push_back(u"before"_q);
			positions.push_back(u"after"_q);
		}
	}
	return positions;
}

QJsonObject Describe(QWidget *widget, int depth, int maxDepth, int &count) {
	++count;
	const auto geometry = widget->geometry();
	auto result = QJsonObject{
		// Empty for a container of a protected surface: it is listed to
		// reach its other children, but can't be addressed itself.
		{ u"handle"_q, HandleFor(widget) },
		{ u"cls"_q, ClassName(widget) },
		{ u"visible"_q, widget->isVisible() },
		{ u"geometry"_q, QJsonArray{
			geometry.x(), geometry.y(), geometry.width(), geometry.height() } },
	};
	result.insert(u"positions"_q, Positions(widget));
	if (!widget->objectName().isEmpty()) {
		result.insert(u"name"_q, widget->objectName());
	}
	if (!widget->accessibleName().isEmpty()) {
		result.insert(u"accessible"_q, widget->accessibleName());
	}
	const auto element = widget->property("_ovygram_element").toString();
	if (!element.isEmpty()) {
		result.insert(u"element"_q, element);
	}
	if (depth < maxDepth) {
		auto children = QJsonArray();
		for (const auto child : widget->children()) {
			const auto childWidget = qobject_cast<QWidget*>(child);
			if (childWidget
				&& count < kMaximumTreeNodes
				&& !InsideProtected(childWidget)) {
				children.push_back(Describe(childWidget, depth + 1, maxDepth, count));
			}
		}
		if (!children.isEmpty()) {
			result.insert(u"children"_q, children);
		}
	}
	return result;
}

[[nodiscard]] QWidget *Required(const QJsonValue &handle) {
	const auto result = Resolve(handle);
	if (!result) {
		throw std::runtime_error("The widget no longer exists.");
	}
	return result;
}

} // namespace

QWidget *Resolve(const QJsonValue &handle) {
	if (InstallationUiActive() || Core::App().passcodeLocked()) return nullptr;
	auto &handles = Get().handles;
	const auto i = handles.find(handle.toString().toULongLong());
	if (i == end(handles)) {
		return nullptr;
	} else if (!i->second) {
		handles.erase(i);
		return nullptr;
	} else if (ProtectedFromPlugins(i->second.data())) {
		return nullptr;
	}
	return i->second.data();
}

void RegisterPlacementContext(QWidget *widget, std::function<QJsonObject()> describe) {
	Get().placementContexts[widget] = std::move(describe);
	QObject::connect(widget, &QObject::destroyed, [widget] {
		Get().placementContexts.erase(widget);
	});
}

void SetEventSender(std::function<void(QJsonObject)> send) {
	Get().send = std::move(send);
}

void Handle(const QJsonObject &command) {
	const auto method = command.value(u"method"_q).toString();
	const auto installationId = command.value(u"installation_id"_q).toString();
	const auto ruleId = command.value(u"rule_id"_q).toString();
	auto &state = Get();
	if (const auto i = state.rules.find(ruleId); i != state.rules.end() && i->second.installationId != installationId) {
		throw std::runtime_error("Widget rule belongs to another installation.");
	}
	if (const auto i = state.keys.find(ruleId); i != state.keys.end() && i->second.installationId != installationId) {
		throw std::runtime_error("Key rule belongs to another installation.");
	}
	if (method == u"ui.widgets.rule"_q) {
		const auto action = command.value(u"action"_q).toString();
		if (ruleId.isEmpty() || (action != u"hide"_q && action != u"click"_q && action != u"available"_q)) {
			throw std::runtime_error("Invalid widget rule.");
		}
		const auto position = command.value(u"position"_q).toString(u"inside"_q);
		if (action == u"available"_q && position != u"inside"_q
			&& position != u"before"_q && position != u"after"_q) {
			throw std::runtime_error("Invalid widget placement position.");
		}
		auto rule = Rule{
			.installationId = installationId,
			.selector = ParseSelector(command.value(u"selector"_q).toObject()),
			.action = action,
			.position = position,
			.replace = command.value(u"replace"_q).toBool(),
			.contextual = command.value(u"contextual"_q).toBool(),
		};
		// A replaced rule may have hidden widgets the new one doesn't.
		auto previous = std::vector<QPointer<QWidget>>();
		if (const auto i = state.rules.find(ruleId); i != end(state.rules)) {
			previous = std::move(i->second.hidden);
		}
		state.rules[ruleId] = std::move(rule);
		EnsureFilter();
		if (action == u"hide"_q) {
			ApplyToAll();
		} else if (action == u"available"_q) {
			for (const auto widget : QApplication::allWidgets()) {
				if (widget->isVisible() && Matches(widget, state.rules.at(ruleId).selector)) {
					ReportMountTargets(widget);
				}
			}
		}
		Restore(std::move(previous));
	} else if (method == u"ui.widgets.unrule"_q) {
		auto hidden = std::vector<QPointer<QWidget>>();
		if (const auto i = state.rules.find(ruleId); i != end(state.rules)) {
			hidden = std::move(i->second.hidden);
			state.rules.erase(i);
		}
		state.keys.erase(ruleId);
		Restore(std::move(hidden));
	} else if (method == u"ui.keys.add"_q) {
		const auto sequence = QKeySequence(
			command.value(u"sequence"_q).toString(),
			QKeySequence::PortableText);
		if (ruleId.isEmpty() || sequence.isEmpty() || sequence.count() != 1) {
			throw std::runtime_error("Invalid key sequence, use e.g. Ctrl+Shift+K.");
		}
		const auto exclusive = command.value(u"exclusive"_q).toBool();
		for (const auto &[other, binding] : state.keys) {
			if (other != ruleId && (exclusive || binding.exclusive) && binding.sequence == sequence) {
				throw std::runtime_error("Plugin shortcut already belongs to another action.");
			}
		}
		state.keys[ruleId] = KeyRule{
			.installationId = installationId,
			.sequence = sequence,
			.element = command.value(u"element"_q).toString(),
			.replace = command.value(u"replace"_q).toBool(),
			.exclusive = exclusive,
		};
		EnsureFilter();
	} else if (method == u"ui.widgets.set"_q) {
		const auto widget = Required(command.value(u"handle"_q));
		const auto name = command.value(u"property"_q).toString().toLatin1();
		const auto meta = widget->metaObject();
		const auto index = meta->indexOfProperty(name.constData());
		if (index < 0 || !meta->property(index).isWritable()) {
			throw std::runtime_error("Unknown or read-only property.");
		}
		if (CouldCoverProtected(widget, QString::fromLatin1(name))) {
			throw std::runtime_error(
				"Layout of this window is locked while Ovygram's plugin manager is open.");
		}
		const auto property = meta->property(index);
		property.write(
			widget,
			FromJson(command.value(u"value"_q), property.metaType().id()));
	} else {
		throw std::runtime_error("Unknown widgets command.");
	}
}

QJsonValue Request(const QJsonObject &command) {
	const auto method = command.value(u"method"_q).toString();
	if (method == u"widgets.tree"_q) {
		if (Core::App().passcodeLocked() || InstallationUiActive()) {
			return QJsonValue(QJsonValue::Null);
		}
		auto root = command.contains(u"root"_q)
			&& !command.value(u"root"_q).isNull()
			? Required(command.value(u"root"_q))
			: QApplication::activeWindow();
		if (!root) {
			const auto windows = QApplication::topLevelWidgets();
			for (const auto window : windows) {
				if (window->isVisible()) {
					root = window;
					break;
				}
			}
		}
		if (!root || InsideProtected(root)) {
			return QJsonValue(QJsonValue::Null);
		}
		auto count = 0;
		return Describe(
			root,
			0,
			std::clamp(command.value(u"depth"_q).toInt(8), 1, kMaximumDepth),
			count);
	} else if (method == u"widgets.at_cursor"_q) {
		const auto target = QApplication::widgetAt(QCursor::pos());
		if (!target || Core::App().passcodeLocked() || InstallationUiActive() || ProtectedFromPlugins(target)) {
			return QJsonValue(QJsonValue::Null);
		}
		auto count = 0;
		return Describe(target, 0, 0, count);
	} else if (method == u"widgets.get"_q) {
		const auto widget = Required(command.value(u"handle"_q));
		const auto name = command.value(u"property"_q).toString().toLatin1();
		const auto value = widget->property(name.constData());
		if (!value.isValid()) {
			throw std::runtime_error("Unknown property.");
		}
		return ToJson(value);
	}
	throw std::runtime_error("Unknown widgets request.");
}

void RemovePlugin(const QString &installationId) {
	auto &state = Get();
	auto hidden = std::vector<QPointer<QWidget>>();
	std::erase_if(state.rules, [&](auto &entry) {
		if (entry.second.installationId != installationId) {
			return false;
		}
		for (auto &widget : entry.second.hidden) {
			hidden.push_back(std::move(widget));
		}
		return true;
	});
	std::erase_if(state.keys, [&](const auto &entry) {
		return entry.second.installationId == installationId;
	});
	Restore(std::move(hidden));
}

QString HandleFor(QWidget *widget) {
	if (InstallationUiActive() || Core::App().passcodeLocked() || ProtectedFromPlugins(widget)) return QString();
	return QString::number(HandleOf(widget));
}

QString ClassNameOf(const QWidget *widget) {
	return ClassName(widget);
}

QJsonValue VariantToJson(const QVariant &value) {
	return ToJson(value);
}

QVariant JsonToVariant(const QJsonValue &value, int typeId) {
	return FromJson(value, typeId);
}

} // namespace Ovygram::Widgets
