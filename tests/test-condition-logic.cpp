#include "catch.hpp"

#include <condition-logic.hpp>

TEST_CASE("Get and set", "[conditon-logic]")
{
	auto logic = advss::Logic(advss::Logic::Type::ROOT_NONE);
	REQUIRE(logic.GetType() == advss::Logic::Type::ROOT_NONE);

	logic.SetType(advss::Logic::Type::ROOT_NOT);
	REQUIRE(logic.GetType() == advss::Logic::Type::ROOT_NOT);

	logic.SetType(advss::Logic::Type::AND_NOT);
	REQUIRE(logic.GetType() == advss::Logic::Type::AND_NOT);
}

TEST_CASE("Root test", "[conditon-logic]")
{
	auto logic = advss::Logic(advss::Logic::Type::ROOT_NONE);
	REQUIRE(logic.IsRootType());
	logic.SetType(advss::Logic::Type::ROOT_NOT);
	REQUIRE(logic.IsRootType());
	logic.SetType(advss::Logic::Type::ROOT_LAST);
	REQUIRE(logic.IsRootType());

	logic.SetType(advss::Logic::Type::NONE);
	REQUIRE_FALSE(logic.IsRootType());
	logic.SetType(advss::Logic::Type::AND);
	REQUIRE_FALSE(logic.IsRootType());
	logic.SetType(advss::Logic::Type::OR);
	REQUIRE_FALSE(logic.IsRootType());
	logic.SetType(advss::Logic::Type::AND_NOT);
	REQUIRE_FALSE(logic.IsRootType());
	logic.SetType(advss::Logic::Type::OR_NOT);
	REQUIRE_FALSE(logic.IsRootType());
	logic.SetType(advss::Logic::Type::LAST);
	REQUIRE_FALSE(logic.IsRootType());
}

TEST_CASE("Negation test", "[conditon-logic]")
{
	REQUIRE_FALSE(
		advss::Logic::IsNegationType(advss::Logic::Type::ROOT_NONE));
	REQUIRE(advss::Logic::IsNegationType(advss::Logic::Type::ROOT_NOT));
	REQUIRE_FALSE(
		advss::Logic::IsNegationType(advss::Logic::Type::ROOT_LAST));
	REQUIRE_FALSE(advss::Logic::IsNegationType(advss::Logic::Type::NONE));
	REQUIRE_FALSE(advss::Logic::IsNegationType(advss::Logic::Type::AND));
	REQUIRE_FALSE(advss::Logic::IsNegationType(advss::Logic::Type::OR));
	REQUIRE(advss::Logic::IsNegationType(advss::Logic::Type::AND_NOT));
	REQUIRE(advss::Logic::IsNegationType(advss::Logic::Type::OR_NOT));
	REQUIRE_FALSE(advss::Logic::IsNegationType(advss::Logic::Type::LAST));
}

TEST_CASE("Validation", "[conditon-logic]")
{
	auto logic = advss::Logic(static_cast<advss::Logic::Type>(-1));
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE_FALSE(logic.IsValidSelection(false));

	logic = advss::Logic(static_cast<advss::Logic::Type>(
		static_cast<int>(advss::Logic::Type::LAST) + 1));
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE_FALSE(logic.IsValidSelection(false));

	logic.SetType(advss::Logic::Type::ROOT_NONE);
	REQUIRE(logic.IsValidSelection(true));
	REQUIRE_FALSE(logic.IsValidSelection(false));
	logic.SetType(advss::Logic::Type::ROOT_NOT);
	REQUIRE(logic.IsValidSelection(true));
	REQUIRE_FALSE(logic.IsValidSelection(false));

	logic.SetType(advss::Logic::Type::NONE);
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE(logic.IsValidSelection(false));
	logic.SetType(advss::Logic::Type::AND);
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE(logic.IsValidSelection(false));
	logic.SetType(advss::Logic::Type::OR);
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE(logic.IsValidSelection(false));
	logic.SetType(advss::Logic::Type::AND_NOT);
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE(logic.IsValidSelection(false));
	logic.SetType(advss::Logic::Type::OR_NOT);
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE(logic.IsValidSelection(false));

	logic.SetType(advss::Logic::Type::ROOT_LAST);
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE_FALSE(logic.IsValidSelection(false));
	logic.SetType(advss::Logic::Type::LAST);
	REQUIRE_FALSE(logic.IsValidSelection(true));
	REQUIRE_FALSE(logic.IsValidSelection(false));
}

TEST_CASE("Logic", "[conditon-logic]")
{
	// These logic types should have no effect on the initial provided value

	auto logic =
		advss::Logic(static_cast<advss::Logic::Type>(-1)).GetType();
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	logic = advss::Logic::Type::NONE;
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	logic = advss::Logic::Type::LAST;
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	// These logic types should have an effect on the initial provided value

	logic = advss::Logic::Type::ROOT_NONE;
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	logic = advss::Logic::Type::ROOT_NOT;
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE_FALSE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	logic = advss::Logic::Type::AND;
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	logic = advss::Logic::Type::OR;
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	logic = advss::Logic::Type::AND_NOT;
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE_FALSE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));

	logic = advss::Logic::Type::OR_NOT;
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, false, false, ""));
	REQUIRE_FALSE(
		advss::Logic::ApplyConditionLogic(logic, false, true, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, false, ""));
	REQUIRE(advss::Logic::ApplyConditionLogic(logic, true, true, ""));
}

TEST_CASE("Short circuit", "[conditon-logic]")
{
	bool functionWasRun = false;
	const auto testFunction = [&functionWasRun]() {
		functionWasRun = true;
		return true;
	};

	advss::Logic::ApplyConditionLogic(advss::Logic::Type::AND, false,
					  testFunction, "");
	REQUIRE_FALSE(functionWasRun);

	advss::Logic::ApplyConditionLogic(advss::Logic::Type::OR, false,
					  testFunction, "");
	REQUIRE(functionWasRun);
}

TEST_CASE("Replace root", "[conditon-logic]")
{
	using Type = advss::Logic::Type;

	struct TestCase {
		Type oldRoot;
		Type newRoot;
		Type expectedOldRoot;
		Type expectedNewRoot;
	};
	const auto testCase = GENERATE(TestCase{Type::ROOT_NONE, Type::AND,
						Type::AND, Type::ROOT_NONE},
				       TestCase{Type::ROOT_NONE, Type::OR,
						Type::OR, Type::ROOT_NONE},
				       TestCase{Type::ROOT_NONE, Type::AND_NOT,
						Type::AND, Type::ROOT_NOT},
				       TestCase{Type::ROOT_NONE, Type::OR_NOT,
						Type::OR, Type::ROOT_NOT},
				       TestCase{Type::ROOT_NOT, Type::AND,
						Type::AND_NOT, Type::ROOT_NONE},
				       TestCase{Type::ROOT_NOT, Type::OR,
						Type::OR_NOT, Type::ROOT_NONE},
				       TestCase{Type::ROOT_NOT, Type::AND_NOT,
						Type::AND_NOT, Type::ROOT_NOT},
				       TestCase{Type::ROOT_NOT, Type::OR_NOT,
						Type::OR_NOT, Type::ROOT_NOT});

	auto oldRoot = testCase.oldRoot;
	auto newRoot = testCase.newRoot;
	advss::Logic::ReplaceRoot(oldRoot, newRoot);
	REQUIRE(oldRoot == testCase.expectedOldRoot);
	REQUIRE(newRoot == testCase.expectedNewRoot);

	// Moving the condition back has to restore the original logic
	advss::Logic::ReplaceRoot(newRoot, oldRoot);
	REQUIRE(oldRoot == testCase.oldRoot);
	REQUIRE(newRoot == testCase.newRoot);
}

TEST_CASE("Replace root with skipped condition", "[conditon-logic]")
{
	auto oldRoot = advss::Logic::Type::ROOT_NONE;
	auto newRoot = advss::Logic::Type::NONE;
	advss::Logic::ReplaceRoot(oldRoot, newRoot);
	REQUIRE(oldRoot == advss::Logic::Type::AND);
	REQUIRE(newRoot == advss::Logic::Type::ROOT_NONE);
}
