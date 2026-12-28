#pragma once
#include "export-symbol-helper.hpp"
#include "filter-combo-box.hpp"

namespace advss {

class ADVSS_EXPORT LazyFilterComboBox : public FilterComboBox {
	Q_OBJECT

public:
	using FilterComboBox::FilterComboBox;
	void showPopup() override;

protected:
	void focusInEvent(QFocusEvent *event) override;

signals:
	void ItemsNeeded();
};

} // namespace advss
