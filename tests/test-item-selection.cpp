#include "catch.hpp"

#include <item-selection-helpers.hpp>

#include <obs.hpp>

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>

#include <memory>
#include <string>
#include <vector>

Q_DECLARE_METATYPE(advss::Item *);

namespace {

using namespace advss;

bool acceptDialog = false;
int dialogCount = 0;

std::shared_ptr<Item> createItem()
{
	return std::make_shared<Item>("new");
}

bool askForSettings(QWidget *, Item &)
{
	dialogCount++;
	return acceptDialog;
}

class SelectionFixture {
public:
	explicit SelectionFixture(bool filter)
	{
		acceptDialog = false;
		dialogCount = 0;
		FilterComboBox::SetFilterBehaviourEnabled(filter);
		_items = {std::make_shared<Item>("a"),
			  std::make_shared<Item>("b"),
			  std::make_shared<Item>("d")};
		_selection = std::make_unique<ItemSelection>(_items, createItem,
							     askForSettings);
		QObject::connect(_selection.get(),
				 &ItemSelection::SelectionChanged,
				 [this](const QString &name) {
					 _reported = name.toStdString();
				 });
	}

	~SelectionFixture()
	{
		FilterComboBox::SetFilterBehaviourEnabled(false);
	}

	ItemSelection &Selection() { return *_selection; }
	QComboBox *List() { return _selection->findChild<QComboBox *>(); }
	QPushButton *ModifyButton()
	{
		return _selection->findChild<QPushButton *>();
	}
	void SelectAddEntry() { List()->setCurrentIndex(List()->count() - 1); }

	void RequireSelected(const std::string &name)
	{
		REQUIRE(List()->currentText().toStdString() == name);
		REQUIRE(_reported == name);
		REQUIRE(ModifyButton()->isEnabled() == !name.empty());
	}

private:
	std::deque<std::shared_ptr<Item>> _items;
	std::unique_ptr<ItemSelection> _selection;
	std::string _reported;
};

// Enters the given names one after another and cancels the dialog afterwards
void answerNameDialogs(QObject *context, QStringList names,
		       QStringList &initialTexts)
{
	QTimer::singleShot(
		0, context, [context, names, &initialTexts]() mutable {
			auto dialog = qobject_cast<QDialog *>(
				QApplication::activeModalWidget());
			REQUIRE(dialog);
			auto lineEdit = dialog->findChild<QLineEdit *>();
			initialTexts << lineEdit->text();
			if (names.empty()) {
				dialog->reject();
				return;
			}
			lineEdit->setText(names.takeFirst());
			answerNameDialogs(context, names, initialTexts);
			dialog->accept();
		});
}

QStringList renameSelectedItem(ItemSelection &selection,
			       const QStringList &names)
{
	QAction action;
	action.setProperty("item",
			   QVariant::fromValue(selection.GetCurrentItem()));
	QObject::connect(&action, SIGNAL(triggered()), &selection,
			 SLOT(RenameItem()));
	QStringList initialTexts;
	answerNameDialogs(&action, names, initialTexts);
	action.trigger();
	return initialTexts;
}

} // namespace

TEST_CASE("Item selection add entry", "[item-selection]")
{
	const bool filter = GENERATE(false, true);
	SelectionFixture f(filter);

	SECTION("Cancel restores the selected item")
	{
		f.Selection().SetItem("b");
		f.SelectAddEntry();
		REQUIRE(dialogCount == 1);
		f.RequireSelected("b");

		f.SelectAddEntry();
		REQUIRE(dialogCount == 2);
		f.RequireSelected("b");
	}

	SECTION("Cancel without selected item")
	{
		f.Selection().SetItem("");
		f.SelectAddEntry();
		REQUIRE(dialogCount == 1);
		f.RequireSelected("");
	}

	SECTION("Cancel after selection was cleared")
	{
		f.Selection().SetItem("b");
		f.Selection().SetItem("");
		f.SelectAddEntry();
		f.RequireSelected("");
	}

	SECTION("Cancel after selected item was renamed")
	{
		f.Selection().SetItem("b");
		OBSDataAutoRelease data = obs_data_create();
		obs_data_set_string(data, "name", "c");
		f.Selection().GetCurrentItem()->Load(data);
		QMetaObject::invokeMethod(&f.Selection(), "RenameItem",
					  Q_ARG(QString, "b"),
					  Q_ARG(QString, "c"));
		f.SelectAddEntry();
		f.RequireSelected("c");
	}

	SECTION("Accept selects the new item")
	{
		f.Selection().SetItem("b");
		acceptDialog = true;
		f.SelectAddEntry();
		REQUIRE(dialogCount == 1);
		f.RequireSelected("new");
	}
}

TEST_CASE("Item selection keeps selected item if other item is removed",
	  "[item-selection]")
{
	const bool filter = GENERATE(false, true);
	SelectionFixture f(filter);
	f.Selection().SetItem("d");
	QMetaObject::invokeMethod(&f.Selection(), "RemoveItem",
				  Q_ARG(QString, "a"));
	f.RequireSelected("d");
}

TEST_CASE("Item selection inserts new items in sorted order",
	  "[item-selection]")
{
	SelectionFixture f(GENERATE(false, true));
	f.Selection().SetItem("b");
	for (const auto name : {"c", "e", "0", "c"}) {
		QMetaObject::invokeMethod(&f.Selection(), "AddItem",
					  Q_ARG(QString, name));
	}

	QStringList entries;
	for (int i = 0; i < f.List()->count() - 2; i++) {
		entries << f.List()->itemText(i);
	}
	REQUIRE(entries == QStringList{"0", "a", "b", "c", "d", "e"});
	f.RequireSelected("b");
}

TEST_CASE("Item selection adds first item above the separator",
	  "[item-selection]")
{
	std::deque<std::shared_ptr<Item>> items;
	ItemSelection selection(items, createItem, askForSettings);
	QMetaObject::invokeMethod(&selection, "AddItem", Q_ARG(QString, "a"));
	REQUIRE(selection.findChild<QComboBox *>()->itemText(0) == "a");
}

TEST_CASE("Item selection modify button is only enabled for selected items",
	  "[item-selection]")
{
	SelectionFixture f(GENERATE(false, true));
	f.Selection().SetItem("");
	REQUIRE_FALSE(f.ModifyButton()->isEnabled());

	f.Selection().SetItem("b");
	REQUIRE(f.ModifyButton()->isEnabled());

	QObject::connect(&f.Selection(), &ItemSelection::ItemRenamed,
			 [&f](const QString &oldName, const QString &name) {
				 QMetaObject::invokeMethod(
					 &f.Selection(), "RenameItem",
					 Q_ARG(QString, oldName),
					 Q_ARG(QString, name));
			 });
	renameSelectedItem(f.Selection(), {"c"});
	f.RequireSelected("c");

	QMetaObject::invokeMethod(&f.Selection(), "RemoveItem",
				  Q_ARG(QString, "c"));
	f.RequireSelected("");
}

TEST_CASE("Item selection rename asks again for invalid names",
	  "[item-selection]")
{
	SelectionFixture f(GENERATE(false, true));
	f.Selection().SetItem("b");
	const auto item = f.Selection().GetCurrentItem();
	const auto initialTexts =
		renameSelectedItem(f.Selection(), {"a", "", "d"});
	REQUIRE(initialTexts == QStringList{"b", "a", "a", "d"});
	REQUIRE(item->Name() == "b");
	f.RequireSelected("b");
}

TEST_CASE("Item selection cancel add after typing", "[item-selection]")
{
	SelectionFixture f(true);
	f.Selection().SetItem("b");
	f.List()->setEditText("Adv");
	f.SelectAddEntry();
	REQUIRE(dialogCount == 1);
	f.RequireSelected("b");
}
