#pragma once

#include "base/basic_types.h"
#include "ui/rp_widget.h"
#include "ui/style/style_core_types.h"

#include <QtCore/QString>
#include <QtGui/QPainter>

#include <vector>

namespace Ovygram {

struct ForwardAccountOption {
	uint64 id = 0;
	QString name;
	QString username;
	bool isSource = false;
	Fn<void(QPainter &p, int x, int y, int outerWidth, int size)> paintAvatar;
};

class ForwardAccountStrip final : public Ui::RpWidget {
public:
	ForwardAccountStrip(
		QWidget *parent,
		std::vector<ForwardAccountOption> accounts,
		uint64 selectedId,
		Fn<void(uint64)> onSelect,
		const style::color *bgOverride = nullptr);
	~ForwardAccountStrip();

	[[nodiscard]] uint64 selectedId() const {
		return _selectedId;
	}
	void setSelectedId(uint64 id);
	void updateAvatars();

protected:
	int resizeGetHeight(int newWidth) override;
	void resizeEvent(QResizeEvent *e) override;
	void paintEvent(QPaintEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;

private:
	class AvatarButton;

	void layoutItems();
	void ensureSelectedVisible();
	[[nodiscard]] int avatarsTotalWidth() const;
	[[nodiscard]] int reservedLabelWidth() const;
	[[nodiscard]] int avatarsViewportWidth() const;
	[[nodiscard]] int maxScrollLeft() const;
	[[nodiscard]] QColor backgroundColor() const;
	[[nodiscard]] const ForwardAccountOption *selectedOption() const;

	std::vector<ForwardAccountOption> _accounts;
	std::vector<AvatarButton*> _buttons;
	uint64 _selectedId = 0;
	Fn<void(uint64)> _onSelect;
	const style::color *_bgOverride = nullptr;
	int _scrollLeft = 0;
	bool _needsEnsureSelected = true;

};

} // namespace Ovygram
