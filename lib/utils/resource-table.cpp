#include "resource-table.hpp"
#include "obs-module-helper.hpp"
#include "plugin-state-helpers.hpp"
#include "ui-helpers.hpp"

#include <obs.hpp>

#include <QCollator>
#include <QGridLayout>
#include <QHeaderView>
#include <QMenu>
#include <QScopedValueRollback>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTimer>

#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace advss {

static std::map<std::string, std::vector<double>> columnWidthFractions;

static void saveColumnWidths(obs_data_t *data)
{
	OBSDataAutoRelease tables = obs_data_create();
	for (const auto &[name, widths] : columnWidthFractions) {
		OBSDataArrayAutoRelease array = obs_data_array_create();
		for (const auto width : widths) {
			OBSDataAutoRelease entry = obs_data_create();
			obs_data_set_double(entry, "width", width);
			obs_data_array_push_back(array, entry);
		}
		obs_data_set_array(tables, name.c_str(), array);
	}
	obs_data_set_obj(data, "tableColumnWidths", tables);
}

static void loadColumnWidths(obs_data_t *data)
{
	columnWidthFractions.clear();
	OBSDataAutoRelease tables = obs_data_get_obj(data, "tableColumnWidths");
	for (auto item = obs_data_first(tables); item;
	     obs_data_item_next(&item)) {
		OBSDataArrayAutoRelease array = obs_data_item_get_array(item);
		auto &widths =
			columnWidthFractions[obs_data_item_get_name(item)];
		for (size_t i = 0; i < obs_data_array_count(array); i++) {
			OBSDataAutoRelease entry =
				obs_data_array_item(array, i);
			widths.emplace_back(
				obs_data_get_double(entry, "width"));
		}
	}
}

static bool setup()
{
	AddSaveStep(saveColumnWidths);
	AddLoadStep(loadColumnWidths);
	return true;
}

static bool setupDone = setup();

static std::vector<double> &getColumnWidths(const QString &tableName,
					    int columnCount)
{
	auto &widths = columnWidthFractions[tableName.toStdString()];
	if (widths.size() != static_cast<size_t>(columnCount)) {
		widths.assign(columnCount, 1.0 / columnCount);
	}
	return widths;
}

static constexpr int sortValueRole = Qt::UserRole;

static std::optional<double> getNumericValue(const QTableWidgetItem &item)
{
	const auto sortValue = item.data(sortValueRole);
	if (sortValue.isValid()) {
		return sortValue.toDouble();
	}

	bool isNumber = false;
	const double value = item.text().toDouble(&isNumber);
	if (!isNumber || std::isnan(value)) {
		return {};
	}
	return value;
}

static int compareNaturally(const QString &text, const QString &other)
{
	static const QCollator collator = []() {
		QCollator collator;
		collator.setNumericMode(true);
		collator.setCaseSensitivity(Qt::CaseInsensitive);
		return collator;
	}();
	return collator.compare(text, other);
}

namespace {
class SortableItem : public QTableWidgetItem {
public:
	using QTableWidgetItem::QTableWidgetItem;

	bool operator<(const QTableWidgetItem &other) const override
	{
		const auto value = getNumericValue(*this);
		const auto otherValue = getNumericValue(other);
		if (value && otherValue) {
			return *value < *otherValue;
		}
		if (value || otherValue) {
			return value.has_value();
		}
		return compareNaturally(text(), other.text()) < 0;
	}
};
} // namespace

static void sortTable(QTableWidget *table)
{
	const auto header = table->horizontalHeader();
	table->sortByColumn(header->sortIndicatorSection(),
			    header->sortIndicatorOrder());
}

static void setSortIndicatorStyle(QHeaderView *header)
{
	const QString style =
		"QHeaderView::up-arrow, QHeaderView::down-arrow {"
		" subcontrol-origin: padding;"
		" subcontrol-position: center right;"
		" right: 4px; width: 12px; height: 12px; }"
		"QHeaderView::up-arrow { image: url(theme:%1/up.svg); }"
		"QHeaderView::down-arrow { image: url(theme:%1/down.svg); }";
	header->setStyleSheet(
		style.arg(GetThemeTypeName() == "Light" ? "Light" : "Dark"));
}

ResourceTable::ResourceTable(QWidget *parent, const QString &help,
			     const QString &addToolTip,
			     const QString &removeToolTip,
			     const QStringList &headers,
			     const std::function<void()> &openSettings)
	: QWidget(parent),
	  _table(new QTableWidget()),
	  _add(new QToolButton()),
	  _remove(new QToolButton()),
	  _help(new QLabel(help)),
	  _sortAfterUpdateTimer(new QTimer(this))
{
	_add->setProperty("themeID",
			  QVariant(QString::fromUtf8("addIconSmall")));
	_add->setProperty("class", QVariant(QString::fromUtf8("icon-plus")));
	_add->setToolTip(addToolTip);

	_remove->setProperty("themeID",
			     QVariant(QString::fromUtf8("removeIconSmall")));
	_remove->setProperty("class",
			     QVariant(QString::fromUtf8("icon-trash")));
	_remove->setToolTip(removeToolTip);

	_help->setWordWrap(true);
	_help->setAlignment(Qt::AlignCenter);
	_help->setAttribute(Qt::WA_TransparentForMouseEvents);

	_table->setColumnCount(headers.size());
	_table->horizontalHeader()->setSectionResizeMode(
		QHeaderView::ResizeMode::Interactive);
	_table->setHorizontalHeaderLabels(headers);
	QWidget::connect(_table->horizontalHeader(),
			 &QHeaderView::sectionResized, this,
			 [this](int column, int, int width) {
				 StoreColumnWidth(column, width);
			 });
	_table->horizontalHeader()->setSortIndicator(0, Qt::AscendingOrder);
	_table->horizontalHeader()->setSortIndicatorShown(true);
	setSortIndicatorStyle(_table->horizontalHeader());
	QWidget::connect(_table->horizontalHeader(),
			 &QHeaderView::sortIndicatorChanged, this,
			 [this]() { sortTable(_table); });

	_sortAfterUpdateTimer->setSingleShot(true);
	_sortAfterUpdateTimer->setInterval(0);
	QWidget::connect(_sortAfterUpdateTimer, &QTimer::timeout, this,
			 [this]() { sortTable(_table); });
	QWidget::connect(
		_table, &QTableWidget::itemChanged, this,
		[this](QTableWidgetItem *item) {
			if (item->column() ==
			    _table->horizontalHeader()->sortIndicatorSection()) {
				_sortAfterUpdateTimer->start();
			}
		});

	_table->verticalHeader()->hide();
	_table->setCornerButtonEnabled(false);
	_table->setShowGrid(false);
	_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	_table->setSelectionBehavior(QAbstractItemView::SelectRows);

	auto helpAndTableLayout = new QGridLayout();
	helpAndTableLayout->setContentsMargins(0, 0, 0, 0);
	helpAndTableLayout->addWidget(_table, 0, 0);
	helpAndTableLayout->addWidget(_help, 0, 0, Qt::AlignCenter);

	auto controlLayout = new QHBoxLayout;
	controlLayout->setContentsMargins(0, 0, 0, 0);
	controlLayout->addWidget(_add);
	controlLayout->addWidget(_remove);
	controlLayout->addStretch();

	auto layout = new QVBoxLayout();
	layout->addLayout(helpAndTableLayout);
	layout->addLayout(controlLayout);
	setLayout(layout);

	QWidget::connect(_add, SIGNAL(clicked()), this, SLOT(Add()));
	QWidget::connect(_remove, SIGNAL(clicked()), this, SLOT(Remove()));
	QWidget::connect(_table, &QTableWidget::cellDoubleClicked,
			 [openSettings]() { openSettings(); });

	auto settingsShortcut = new QShortcut(QKeySequence("F2"), this);
	settingsShortcut->setContext(Qt::WidgetWithChildrenShortcut);
	QWidget::connect(settingsShortcut, &QShortcut::activated, this,
			 openSettings);
	auto removeShortcut = new QShortcut(QKeySequence("Del"), this);
	removeShortcut->setContext(Qt::WidgetWithChildrenShortcut);
	QWidget::connect(removeShortcut, &QShortcut::activated, this,
			 [this]() { Remove(); });

	auto newShortcut = new QShortcut(QKeySequence("Ctrl+N"), this);
	newShortcut->setContext(Qt::WidgetWithChildrenShortcut);
	QWidget::connect(newShortcut, &QShortcut::activated, this,
			 [this]() { Add(); });

	const auto showContextMenu = [this, addToolTip, removeToolTip,
				      openSettings](const QPoint &pos) {
		const auto selectedRowCount =
			_table->selectionModel()->selectedRows().size();
		QMenu menu;

		auto add =
			menu.addAction(addToolTip, this, [this]() { Add(); });
		add->setShortcut(QKeySequence("Ctrl+N"));
		menu.addSeparator();

		auto settings = menu.addAction(
			obs_module_text("AdvSceneSwitcher.item.properties"),
			this, openSettings);
		settings->setShortcut(QKeySequence("F2"));
		settings->setEnabled(selectedRowCount == 1);

		auto remove = menu.addAction(removeToolTip, this,
					     [this]() { Remove(); });
		remove->setShortcut(QKeySequence("Del"));
		remove->setEnabled(selectedRowCount > 0);

		menu.exec(_table->viewport()->mapToGlobal(pos));
	};
	_table->setContextMenuPolicy(Qt::CustomContextMenu);
	QWidget::connect(_table, &QWidget::customContextMenuRequested, this,
			 showContextMenu);
}

void ResourceTable::SetHelpVisible(bool visible) const
{
	_help->setVisible(visible);
}

void ResourceTable::HighlightAddButton(bool enable)
{
	if (_highlightConnection) {
		_highlightConnection->deleteLater();
		_highlightConnection = nullptr;
	}

	if (enable && HighlightUIElementsEnabled()) {
		_highlightConnection = HighlightWidget(_add, QColor(Qt::green));
	}
}

void ResourceTable::resizeEvent(QResizeEvent *)
{
	ApplyColumnWidths();
}

void ResourceTable::ApplyColumnWidths()
{
	const QScopedValueRollback<bool> guard(_applyingColumnWidths, true);
	const auto widths =
		getColumnWidths(objectName(), _table->columnCount());
	for (int i = 0; i < _table->columnCount(); ++i) {
		_table->horizontalHeader()->resizeSection(
			i, static_cast<int>(widths[i] * (_table->width() - 1)));
	}
}

void ResourceTable::StoreColumnWidth(int column, int width) const
{
	if (_applyingColumnWidths) {
		return;
	}
	getColumnWidths(objectName(), _table->columnCount())[column] =
		static_cast<double>(width) / (_table->width() - 1);
}

void AddItemTableRow(QTableWidget *table, const QStringList &cellLabels)
{
	int row = table->rowCount();
	table->setRowCount(row + 1);

	for (int col = 0; col < table->columnCount(); col++) {
		const auto cellLabel = cellLabels.value(col);
		auto *item = new SortableItem(cellLabel);
		item->setToolTip(cellLabel);
		table->setItem(row, col, item);
	}

	sortTable(table);
}

void UpdateItemTableRow(QTableWidget *table, int row,
			const QStringList &cellLabels)
{
	int col = 1; // Skip the name cell
	for (const auto &cellLabel : cellLabels) {
		auto item = table->item(row, col);
		item->setText(cellLabel);
		item->setToolTip(cellLabel);
		col++;
	}
}

void SetItemTableSortValue(QTableWidget *table, int row, int column,
			   double value)
{
	// Avoid filtering the table again for every changed sort value
	const QSignalBlocker blocker(table);
	table->item(row, column)->setData(sortValueRole, value);
}

void RenameItemTableRow(QTableWidget *table, const QString &oldName,
			const QString &newName)
{
	for (int row = 0; row < table->rowCount(); row++) {
		auto item = table->item(row, 0);
		if (!item) {
			continue;
		}

		if (item->text() == oldName) {
			item->setText(newName);
			sortTable(table);
			return;
		}
	}
	assert(false);
}

void RemoveItemTableRow(QTableWidget *table, const QString &name)
{
	for (int row = 0; row < table->rowCount(); ++row) {
		auto item = table->item(row, 0);
		if (item && item->text() == name) {
			table->removeRow(row);
			return;
		}
	}
	sortTable(table);
}

} // namespace advss
