#include "catch.hpp"

#include <slider-spinbox.hpp>
#include <variable-spinbox.hpp>

#include <QApplication>
#include <QKeyEvent>

static void typeText(QWidget *widget, const QString &text)
{
	for (const auto &character : text) {
		QKeyEvent event(QEvent::KeyPress, 0, Qt::NoModifier,
				QString(character));
		QApplication::sendEvent(widget, &event);
	}
}

TEST_CASE("Type decimals in VariableDoubleSpinBox", "[variable-spinbox]")
{
	const auto [text, expected] = GENERATE(table<const char *, double>(
		{{"42.75", 42.75}, {"-3.25", -3.25}, {"0.05", 0.05}}));

	advss::VariableDoubleSpinBox widget;
	widget.setMinimum(-100.0);
	widget.setMaximum(200.0);
	widget.setSuffix("%");
	widget.SetValue(advss::NumberVariable<double>(35.5));

	auto spinBox = widget.SpinBox();
	spinBox->selectAll();
	typeText(spinBox, text);

	REQUIRE(spinBox->text() == QString(text) + "%");
	REQUIRE(widget.Value().GetFixedValue() == Approx(expected));
}

TEST_CASE("SetFixedValue updates VariableDoubleSpinBox", "[variable-spinbox]")
{
	advss::VariableDoubleSpinBox widget;
	widget.SetFixedValue(12.5);

	REQUIRE(widget.SpinBox()->value() == 12.5);
	REQUIRE(widget.Value().GetFixedValue() == 12.5);
}

TEST_CASE("SetFixedValue updates VariableSpinBox", "[variable-spinbox]")
{
	advss::VariableSpinBox widget;
	widget.SetFixedValue(12);

	REQUIRE(widget.SpinBox()->value() == 12);
	REQUIRE(widget.Value().GetFixedValue() == 12);
}

TEST_CASE("Type decimals in SliderSpinBox", "[slider-spinbox]")
{
	advss::SliderSpinBox widget(0.0, 1.0);
	auto spinBox = widget.findChild<QDoubleSpinBox *>();
	auto slider = widget.findChild<QSlider *>();
	REQUIRE(spinBox);
	REQUIRE(slider);

	double value = 0.0;
	QObject::connect(
		&widget, &advss::SliderSpinBox::DoubleValueChanged,
		[&value](const advss::NumberVariable<double> &newValue) {
			value = newValue.GetFixedValue();
		});

	spinBox->selectAll();
	typeText(spinBox, "0.29123");

	REQUIRE(spinBox->text() == "0.29123");
	REQUIRE(value == Approx(0.29123));
	REQUIRE(slider->value() == 29);
}

TEST_CASE("Move slider of SliderSpinBox", "[slider-spinbox]")
{
	advss::SliderSpinBox widget(0.0, 1.0);
	auto spinBox = widget.findChild<QDoubleSpinBox *>();
	auto slider = widget.findChild<QSlider *>();
	REQUIRE(spinBox);
	REQUIRE(slider);

	for (int position = 1; position <= 100; position++) {
		slider->setValue(position);
		REQUIRE(slider->value() == position);
		REQUIRE(spinBox->value() == Approx(position / 100.0));
	}
}
