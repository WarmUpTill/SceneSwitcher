#include "math-helpers.hpp"
#include "obs-module-helper.hpp"

#include <climits>
#include <cmath>
#include <limits>
#ifdef EXPRTK_SUPPORT
#include <exprtk.hpp>
#include <random>
#endif

namespace advss {

std::variant<double, std::string> EvalMathExpression(const std::string &expr)
{
#ifdef EXPRTK_SUPPORT
	static auto randomFunc = []() {
		thread_local std::mt19937 gen(std::random_device{}());
		thread_local std::uniform_real_distribution<double> dis(0.0,
									1.0);
		return dis(gen);
	};

	exprtk::symbol_table<double> symbolTable;
	symbolTable.add_function("random", randomFunc);

	exprtk::expression<double> expression;
	expression.register_symbol_table(symbolTable);
	exprtk::parser<double> parser;

	if (parser.compile(expr, expression)) {
		return expression.value();
	}
#endif
	return std::string(obs_module_text(
		       "AdvSceneSwitcher.math.expressionFail")) +
	       " \"" + expr + "\"";
}

bool IsValidNumber(const std::string &str)
{
	const auto value = GetDouble(str);
	return value.has_value() && !std::isnan(*value);
}

std::optional<double> GetDouble(const std::string &str)
{
	if (str == "inf") {
		return std::numeric_limits<double>::infinity();
	}
	if (str == "-inf") {
		return -std::numeric_limits<double>::infinity();
	}

	char *end = nullptr;
	double value = std::strtod(str.c_str(), &end);

	if (end != str.c_str() && *end == '\0' && value != HUGE_VAL &&
	    value != -HUGE_VAL) {
		return value;
	}

	return {};
}

std::optional<int> GetInt(const std::string &str)
{
	char *end = nullptr;
	const long long value = std::strtoll(str.c_str(), &end, 10);

	if (end != str.c_str() && *end == '\0' && value >= INT_MIN &&
	    value <= INT_MAX) {
		return static_cast<int>(value);
	}

	return {};
}

bool DoubleEquals(double left, double right, double epsilon)
{
	return (fabs(left - right) < epsilon);
}

} // namespace advss
