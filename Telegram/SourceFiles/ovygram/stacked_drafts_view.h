#pragma once

#include "base/object_ptr.h"
#include "base/flat_map.h"
#include "ui/rp_widget.h"
#include "ui/text/text_entity.h"

namespace Ui {
class AbstractButton;
class InputField;
class PopupMenu;
class ScrollArea;
class VerticalLayout;
} // namespace Ui

namespace style {
struct InputField;
struct IconButton;
} // namespace style

namespace Ovygram {

struct DraftReplyPreview {
	QString name;
	QString text;
};

void AddStackedDraftMenuItem(not_null<Ui::PopupMenu*> menu, Fn<void()> add);

[[nodiscard]] QMargins FloatingComposerMargins(int width);
void PaintFloatingComposer(QPainter &p, const QRect &bounds, QColor background);

class StackedDraftsView final : public Ui::RpWidget {
public:
	struct Style {
		const style::InputField *field = nullptr;
		const style::IconButton *close = nullptr;
		Fn<Ui::AbstractButton*(QWidget*)> createSend;
		int sendPadding = 0;
		int replyHeight = 0;
	};
	struct Actions {
		Fn<void(not_null<Ui::InputField*>)> initField;
		Fn<void(quint64, not_null<Ui::AbstractButton*>)> initSend;
		Fn<void(quint64, const TextWithTags&)> changed;
		Fn<void(quint64)> send;
		Fn<void(quint64)> discard;
		Fn<void(quint64)> clearReply;
	};

	StackedDraftsView(QWidget *parent, Style style, Actions actions);
	~StackedDraftsView();

	void add(quint64 id, const TextWithTags &text, DraftReplyPreview reply,
		anim::type animated, int initialHeight = 0);
	void remove(quint64 id);
	void reset();
	void setReply(quint64 id, DraftReplyPreview reply);
	void setHeightLimit(int limit);
	void trackPrimary(not_null<Ui::InputField*> field);
	[[nodiscard]] quint64 focusedDraft() const;
	[[nodiscard]] Ui::InputField *field(quint64 id) const;

protected:
	int resizeGetHeight(int width) override;
	void resizeEvent(QResizeEvent *event) override;
	void paintEvent(QPaintEvent *event) override;

private:
	class Row;
	class Reveal;
	void updateSize();

	const Style _style;
	const Actions _actions;
	const not_null<Ui::ScrollArea*> _scroll;
	const not_null<Ui::VerticalLayout*> _layout;
	base::flat_map<quint64, Reveal*> _rows;
	int _limit = 0;
	quint64 _lastFocused = 0;
	bool _resizing = false;
};

} // namespace Ovygram
