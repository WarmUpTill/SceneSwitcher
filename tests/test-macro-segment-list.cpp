#include "catch.hpp"
#include "ui-test-helpers.hpp"

#include <macro-segment-list.hpp>
#include <section.hpp>

#include <QEventLoop>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace {

using namespace advss;
using namespace advss::test;

class TestSegmentEdit : public MacroSegmentEdit {
public:
	TestSegmentEdit() : MacroSegmentEdit()
	{
		_contentLayout->addWidget(_section);
		auto layout = new QVBoxLayout(this);
		layout->addWidget(_frame);
		connect(_section, &Section::Collapsed, this,
			[this](bool value) { collapsed = value; });
	}

	std::shared_ptr<MacroSegment> Data() const override { return {}; }
	void SetSegmentEnabled(bool) override {}
	void SetupWidgets(bool) override
	{
		if (_allWidgetsAreSetup) {
			return;
		}
		content = new QWidget;
		content->setFixedHeight(200);
		_section->SetContent(content, collapsed);
		_allWidgetsAreSetup = true;
	}

	QToolButton *Toggle() const
	{
		return _section->findChild<QToolButton *>();
	}
	bool ContentVisible() const { return content && content->isVisible(); }

	bool collapsed = false;
	QWidget *content = nullptr;
};

void wait(int ms)
{
	QEventLoop loop;
	QTimer::singleShot(ms, &loop, &QEventLoop::quit);
	loop.exec();
}

struct ListFixture {
	ListFixture()
	{
		list.resize(400, 300);
		list.show();
		list.SetVisibilityCheckEnable(false);
		for (int i = 0; i < 60; i++) {
			segments.emplace_back(new TestSegmentEdit);
			list.Add(segments.back());
		}
		ProcessEvents();
		list.SetVisibilityCheckEnable(true);
		wait(50);
	}

	MacroSegmentList list;
	std::vector<TestSegmentEdit *> segments;
};

} // namespace

TEST_CASE_METHOD(ListFixture, "Collapse segments which are not set up yet",
		 "[macro-segment-list]")
{
	REQUIRE(segments.front()->content);
	REQUIRE_FALSE(segments.back()->content);

	list.SetCollapsed(true);
	REQUIRE(segments.front()->collapsed);
	REQUIRE(segments.back()->collapsed);

	segments.back()->SetupWidgets(false);
	REQUIRE_FALSE(segments.back()->ContentVisible());
}

TEST_CASE_METHOD(ListFixture, "Expand segments which are not set up yet",
		 "[macro-segment-list]")
{
	auto segment = segments.back();
	REQUIRE_FALSE(segment->content);
	segment->collapsed = true;

	list.SetCollapsed(false);
	REQUIRE_FALSE(segment->collapsed);

	segment->SetupWidgets(false);
	REQUIRE(segment->ContentVisible());
}

TEST_CASE_METHOD(ListFixture, "Toggle segment which is not set up yet",
		 "[macro-segment-list]")
{
	auto segment = segments.back();
	REQUIRE_FALSE(segment->content);

	segment->Toggle()->click();
	REQUIRE_FALSE(segment->collapsed);
	segment->Toggle()->click();
	REQUIRE(segment->collapsed);
}

TEST_CASE_METHOD(ListFixture, "Set up segments revealed by collapsing others",
		 "[macro-segment-list]")
{
	list.verticalScrollBar()->setValue(600);
	ProcessEvents();
	list.SetCollapsed(true);
	wait(500);

	REQUIRE(list.verticalScrollBar()->value() == 600);
	int visibleCount = 0;
	for (const auto segment : segments) {
		const auto pos = segment->mapTo(list.viewport(), QPoint(0, 0));
		const QRect rect(pos, segment->size());
		if (list.viewport()->rect().intersects(rect)) {
			visibleCount++;
			REQUIRE(segment->content);
		}
	}
	REQUIRE(visibleCount > 0);
	REQUIRE_FALSE(segments.back()->content);
}
