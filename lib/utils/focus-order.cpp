#include "focus-order.hpp"

#include <QGridLayout>
#include <QScrollArea>
#include <QSet>
#include <QSplitter>
#include <QWidget>

#include <algorithm>
#include <utility>
#include <vector>

namespace advss {

namespace {

class FocusOrderCollector {
public:
	void AddWidget(QWidget *widget);
	const std::vector<QWidget *> &Widgets() const { return _widgets; }

private:
	void AddLayout(QLayout *layout);
	void AddItem(QLayoutItem *item);

	QSet<QWidget *> _visited;
	std::vector<QWidget *> _widgets;
};

} // namespace

static bool isTabStop(const QWidget *widget)
{
	return (widget->focusPolicy() & Qt::TabFocus) && !widget->focusProxy();
}

void FocusOrderCollector::AddWidget(QWidget *widget)
{
	if (!widget || widget->isWindow() || !widget->isVisible() ||
	    _visited.contains(widget)) {
		return;
	}
	_visited.insert(widget);

	if (isTabStop(widget)) {
		_widgets.emplace_back(widget);
	}

	if (auto splitter = qobject_cast<QSplitter *>(widget)) {
		for (int i = 0; i < splitter->count(); ++i) {
			AddWidget(splitter->handle(i));
			AddWidget(splitter->widget(i));
		}
	} else if (auto scrollArea = qobject_cast<QScrollArea *>(widget)) {
		AddWidget(scrollArea->widget());
	} else {
		AddLayout(widget->layout());
	}

	for (auto child : widget->children()) {
		AddWidget(qobject_cast<QWidget *>(child));
	}
}

void FocusOrderCollector::AddLayout(QLayout *layout)
{
	if (!layout) {
		return;
	}

	auto grid = qobject_cast<QGridLayout *>(layout);
	if (!grid) {
		for (int i = 0; i < layout->count(); ++i) {
			AddItem(layout->itemAt(i));
		}
		return;
	}

	// Grid items are stored in insertion order
	std::vector<std::pair<std::pair<int, int>, QLayoutItem *>> items;
	for (int i = 0; i < grid->count(); ++i) {
		int row, column, rowSpan, columnSpan;
		grid->getItemPosition(i, &row, &column, &rowSpan, &columnSpan);
		items.push_back({{row, column}, grid->itemAt(i)});
	}
	std::stable_sort(items.begin(), items.end(),
			 [](const auto &a, const auto &b) {
				 return a.first < b.first;
			 });
	for (const auto &[_, item] : items) {
		AddItem(item);
	}
}

void FocusOrderCollector::AddItem(QLayoutItem *item)
{
	if (!item) {
		return;
	}
	AddWidget(item->widget());
	AddLayout(item->layout());
}

static QWidget *getTabStopBefore(const QWidget *root)
{
	auto widget = root->previousInFocusChain();
	while (widget != root &&
	       (root->isAncestorOf(widget) || !isTabStop(widget))) {
		widget = widget->previousInFocusChain();
	}
	return widget == root ? nullptr : widget;
}

void SetFocusOrderFromLayout(QWidget *root)
{
	FocusOrderCollector collector;
	collector.AddWidget(root);
	const auto &widgets = collector.Widgets();
	if (widgets.empty()) {
		return;
	}

	if (auto previous = getTabStopBefore(root)) {
		QWidget::setTabOrder(previous, widgets.front());
	}
	for (size_t i = 1; i < widgets.size(); ++i) {
		QWidget::setTabOrder(widgets[i - 1], widgets[i]);
	}
}

} // namespace advss
