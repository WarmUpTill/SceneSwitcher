#include "catch.hpp"
#include "ui-test-helpers.hpp"

#include <focus-order.hpp>
#include <layout-helpers.hpp>
#include <mouse-wheel-guard.hpp>
#include <section.hpp>

#include <QApplication>
#include <QComboBox>
#include <QEventLoop>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

using namespace advss;
using namespace advss::test;

class TestWindow : public QWidget {
public:
	TestWindow()
		: before(new QLineEdit(this)),
		  content(new QWidget(this)),
		  after(new QLineEdit(this))
	{
		before->setObjectName("before");
		after->setObjectName("after");
		auto layout = new QVBoxLayout(this);
		layout->addWidget(before);
		layout->addWidget(content);
		layout->addWidget(after);
	}

	std::string Order(bool next = true)
	{
		show();
		activateWindow();
		ProcessEvents();

		QWidget *start = next ? before : after;
		start->setFocus();
		QStringList names;
		for (int i = 0; i < 50; ++i) {
			names << focusWidget()->objectName();
			focusNextPrevChild(next);
			if (focusWidget() == start) {
				break;
			}
		}
		return names.join(" ").toStdString();
	}

	QLineEdit *before;
	QWidget *content;
	QLineEdit *after;

protected:
	bool focusNextPrevChild(bool next) override
	{
		SetFocusOrderFromLayout(content);
		return QWidget::focusNextPrevChild(next);
	}
};

template<typename T> T *create(const QString &name, QWidget *parent = nullptr)
{
	auto widget = new T(parent);
	widget->setObjectName(name);
	return widget;
}

} // namespace

TEST_CASE("Focus order follows placeholder order", "[focus-order]")
{
	TestWindow window;
	auto a = create<QLineEdit>("a", window.content);
	auto b = create<QComboBox>("b", window.content);
	auto c = create<QSpinBox>("c", window.content);
	b->setEditable(true);

	auto layout = new QHBoxLayout(window.content);
	PlaceWidgets("x{{c}}y{{a}}z{{b}}", layout,
		     {{"{{a}}", a}, {"{{b}}", b}, {"{{c}}", c}});

	REQUIRE(window.Order() == "before c a b after");
	REQUIRE(window.Order(false) == "after b a c before");
}

TEST_CASE("Focus order follows inserted and moved widgets", "[focus-order]")
{
	TestWindow window;
	auto layout = new QVBoxLayout(window.content);
	auto a = create<QLineEdit>("a");
	auto b = create<QLineEdit>("b");
	layout->addWidget(a);
	layout->addWidget(b);
	REQUIRE(window.Order() == "before a b after");

	layout->insertWidget(1, create<QLineEdit>("c"));
	REQUIRE(window.Order() == "before a c b after");

	layout->removeWidget(a);
	layout->addWidget(a);
	REQUIRE(window.Order() == "before c b a after");

	b->hide();
	REQUIRE(window.Order() == "before c a after");

	b->show();
	REQUIRE(window.Order() == "before c b a after");
}

TEST_CASE("Focus order follows grid positions", "[focus-order]")
{
	TestWindow window;
	auto layout = new QGridLayout(window.content);
	layout->addWidget(create<QLineEdit>("11"), 1, 1);
	layout->addWidget(create<QLineEdit>("00"), 0, 0);
	layout->addWidget(create<QLineEdit>("10"), 1, 0);
	layout->addWidget(create<QLineEdit>("01"), 0, 1);

	REQUIRE(window.Order() == "before 00 01 10 11 after");
}

TEST_CASE("Focus order includes splitter handles and scroll areas",
	  "[focus-order]")
{
	TestWindow window;
	auto button2 = create<QToolButton>("button2", window.content);
	auto button1 = create<QToolButton>("button1", window.content);
	button1->setFocusPolicy(Qt::TabFocus);
	button2->setFocusPolicy(Qt::TabFocus);

	auto splitter = new QSplitter(Qt::Vertical);
	auto scrollArea = create<QScrollArea>("scrollArea");
	auto scrollContent = new QWidget;
	auto scrollLayout = new QVBoxLayout(scrollContent);
	scrollArea->setWidget(scrollContent);
	scrollArea->setWidgetResizable(true);
	splitter->addWidget(scrollArea);
	splitter->addWidget(create<QLineEdit>("bottom"));

	auto toolbar = new QToolBar;
	toolbar->addWidget(button1);
	toolbar->addSeparator();
	toolbar->addWidget(button2);
	auto handleLayout = new QHBoxLayout;
	handleLayout->addWidget(toolbar);
	splitter->handle(1)->setLayout(handleLayout);
	splitter->setHandleWidth(32);

	auto layout = new QVBoxLayout(window.content);
	layout->addWidget(splitter);
	scrollLayout->addWidget(create<QLineEdit>("late"));
	window.resize(400, 400);

	REQUIRE(window.Order() ==
		"before scrollArea late button1 button2 bottom after");
}

TEST_CASE("Mouse wheel guard does not add tab stops", "[focus-order]")
{
	TestWindow window;
	auto layout = new QVBoxLayout(window.content);
	layout->addWidget(create<QLabel>("label"));
	layout->addWidget(create<QWidget>("container"));
	layout->addWidget(create<QSpinBox>("spinBox"));
	for (auto widget : window.content->findChildren<QWidget *>()) {
		PreventMouseWheelAdjustWithoutFocus(widget);
	}

	REQUIRE(window.Order() == "before spinBox after");
}

TEST_CASE("Collapsed sections are skipped", "[focus-order]")
{
	TestWindow window;
	auto layout = new QVBoxLayout(window.content);
	auto section = new Section(10);
	section->findChild<QToolButton *>()->setObjectName("toggle");
	auto content = new QWidget;
	auto contentLayout = new QVBoxLayout(content);
	contentLayout->addWidget(create<QLineEdit>("content"));
	section->SetContent(content, true);
	layout->addWidget(section);

	auto setCollapsed = [section](bool collapsed) {
		QEventLoop loop;
		QObject::connect(section, &Section::AnimationFinished, &loop,
				 &QEventLoop::quit);
		section->SetCollapsed(collapsed);
		loop.exec();
	};

	REQUIRE(window.Order() == "before toggle after");

	setCollapsed(false);
	REQUIRE(window.Order() == "before toggle content after");
	REQUIRE(content->height() >= content->sizeHint().height());

	setCollapsed(true);
	REQUIRE(window.Order() == "before toggle after");
}
