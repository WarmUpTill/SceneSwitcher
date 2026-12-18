#include "catch.hpp"

#include <utility.hpp>

#include <limits>

TEST_CASE("ReplaceAll", "[utility]")
{
	std::string input;
	auto result = advss::ReplaceAll(input, "", "");
	REQUIRE_FALSE(result);
	REQUIRE(input == "");

	input = "testing";
	result = advss::ReplaceAll(input, "not there", "sleep");
	REQUIRE_FALSE(result);
	REQUIRE(input == "testing");

	input = "testing";
	result = advss::ReplaceAll(input, "test", "sleep");
	REQUIRE(result);
	REQUIRE(input == "sleeping");
}

TEST_CASE("CompareIgnoringLineEnding", "[utility]")
{
	QString s1;
	QString s2;
	REQUIRE(advss::CompareIgnoringLineEnding(s1, s2));

	s1 = "test";
	s2 = "test";
	REQUIRE(advss::CompareIgnoringLineEnding(s1, s2));

	s1 = "test";
	s2 = "something else";
	REQUIRE_FALSE(advss::CompareIgnoringLineEnding(s1, s2));

	s1 = "test\r\nwith line ending";
	s2 = "test\nwith line ending";
	REQUIRE(advss::CompareIgnoringLineEnding(s1, s2));
}

TEST_CASE("ToString", "[utility]")
{
	REQUIRE(advss::ToString(1.0) == "1");
	REQUIRE(advss::ToString(-1.0) == "-1");
	REQUIRE(advss::ToString(-1.0) == "-1");
	REQUIRE(advss::ToString(-1.23) == "-1.23");
	REQUIRE(advss::ToString(0.0) == "0");
	REQUIRE(advss::ToString(0.1 + 0.2) == "0.3");
	REQUIRE(advss::ToString(10.0 / 3.0) == "3.33333333333333");
	REQUIRE(advss::ToString(12345.678) == "12345.678");
	REQUIRE(advss::ToString(1000000.0) == "1000000");
	REQUIRE(advss::ToString(1234568.0) == "1234568");
	REQUIRE(advss::ToString(-1234567.5) == "-1234567.5");
	REQUIRE(advss::ToString(1766102400123.0) == "1766102400123");

	const auto infinity = std::numeric_limits<double>::infinity();
	REQUIRE(advss::ToString(infinity) == "inf");
	REQUIRE(advss::ToString(-infinity) == "-inf");
}
