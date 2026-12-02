#pragma once

#include "data/data_drafts.h"
#include "ovygram/stacked_drafts_view.h"
#include "base/weak_ptr.h"

class PeerData;
class SendPaymentHelper;
namespace Data {
class Thread;
} // namespace Data
namespace Api {
struct SendOptions;
} // namespace Api
namespace Window {
class SessionController;
} // namespace Window

namespace Ovygram {

class StackedDrafts final {
public:
	StackedDrafts(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		const style::InputField &fieldStyle,
		Fn<PeerData*()> sendAs);
	~StackedDrafts();

	[[nodiscard]] not_null<StackedDraftsView*> view() const;
	void setThread(Data::Thread *thread);
	void add(Data::Draft draft, Fn<int()> clearPrimary);
	bool replyToFocused(FullReplyTo reply);

private:
	struct Entry {
		quint64 id = 0;
		Data::Draft draft;
	};

	[[nodiscard]] std::vector<Entry> read() const;
	void write(const std::vector<Entry> &entries);
	[[nodiscard]] DraftReplyPreview preview(const FullReplyTo &reply) const;
	void resolvePreview(quint64 id, const FullReplyTo &reply);
	void setupSendMenu(quint64 id, not_null<Ui::AbstractButton*> button);
	void changeText(quint64 id, const TextWithTags &text);
	bool changeReply(quint64 id, FullReplyTo reply);
	void remove(quint64 id);
	void send(quint64 id, Api::SendOptions options);

	const not_null<Window::SessionController*> _controller;
	const Fn<PeerData*()> _sendAs;
	const std::unique_ptr<SendPaymentHelper> _payment;
	const object_ptr<StackedDraftsView> _view;
	base::weak_ptr<Data::Thread> _thread;
	QByteArray _key;
};

} // namespace Ovygram
