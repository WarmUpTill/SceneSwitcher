#include "lazy-filter-combo-box.hpp"

#include <QFocusEvent>

namespace advss {

void LazyFilterComboBox::showPopup()
{
	emit ItemsNeeded();
	FilterComboBox::showPopup();
}

void LazyFilterComboBox::focusInEvent(QFocusEvent *event)
{
	FilterComboBox::focusInEvent(event);

	// Ignore focus returning from the popup or another window
	const auto reason = event->reason();
	if (reason == Qt::PopupFocusReason ||
	    reason == Qt::ActiveWindowFocusReason) {
		return;
	}
	emit ItemsNeeded();
}

} // namespace advss
