#include "catch.hpp"

#include <macro-helpers.hpp>
#include <macro-settings.hpp>
#include <macro.hpp>

#include <memory>
#include <string>

namespace {

// ---------------------------------------------------------------------------
// Stubs
// ---------------------------------------------------------------------------

class StubCondition : public advss::MacroCondition {
public:
	StubCondition(advss::Macro *m, bool initialValue = false)
		: MacroCondition(m),
		  _value(initialValue)
	{
	}

	void SetValue(bool value) { _value = value; }
	bool CheckCondition() override { return _value; }
	bool Save(obs_data_t *) const override { return true; }
	bool Load(obs_data_t *) override { return true; }
	std::string GetId() const override { return "stub"; }

private:
	bool _value;
};

class StubAction : public advss::MacroAction {
public:
	StubAction(advss::Macro *m, bool result = true)
		: MacroAction(m),
		  _result(result)
	{
	}

	bool PerformAction() override
	{
		_performCount++;
		return _result;
	}

	std::shared_ptr<MacroAction> Copy() const override
	{
		return std::make_shared<StubAction>(*this);
	}

	bool Save(obs_data_t *) const override { return true; }
	bool Load(obs_data_t *) override { return true; }
	std::string GetId() const override { return "stub"; }

	int PerformCount() const { return _performCount; }

private:
	bool _result;
	int _performCount = 0;
};

// Helpers to wire up conditions and actions onto a macro
std::shared_ptr<StubCondition> AddCondition(advss::Macro &m,
					    bool initialValue = false)
{
	auto cond = std::make_shared<StubCondition>(&m, initialValue);
	cond->SetLogicType(advss::Logic::Type::ROOT_NONE);
	m.Conditions().push_back(cond);
	return cond;
}

std::shared_ptr<StubAction> AddAction(advss::Macro &m, bool result = true)
{
	auto action = std::make_shared<StubAction>(&m, result);
	m.Actions().push_back(action);
	return action;
}

std::shared_ptr<StubAction> AddElseAction(advss::Macro &m)
{
	auto action = std::make_shared<StubAction>(&m);
	m.ElseActions().push_back(action);
	return action;
}

struct RunFinishedRecord {
	int count = 0;
	std::string name;
	advss::Macro::RunResult result;
	bool match = false;
};

RunFinishedRecord &GetRunFinishedRecord()
{
	static RunFinishedRecord record;
	return record;
}

// Callbacks cannot be removed, so register a single recorder for all tests
void ResetRunFinishedRecord()
{
	static const bool registered = [] {
		advss::AddMacroRunFinishedCallback(
			[](const advss::Macro &macro,
			   const advss::Macro::RunResult &result, bool match) {
				auto &record = GetRunFinishedRecord();
				record.count++;
				record.name = macro.Name();
				record.result = result;
				record.match = match;
			});
		return true;
	}();
	(void)registered;
	GetRunFinishedRecord() = {};
}

} // namespace

// ---------------------------------------------------------------------------
// CheckConditions - basic matching
// ---------------------------------------------------------------------------

TEST_CASE("CheckConditions returns false with no conditions", "[macro]")
{
	advss::Macro m("test");
	REQUIRE_FALSE(m.CheckConditions());
}

TEST_CASE("CheckConditions returns true when condition is true", "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	REQUIRE(m.CheckConditions());
}

TEST_CASE("CheckConditions returns false when condition is false", "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, false);
	REQUIRE_FALSE(m.CheckConditions());
}

TEST_CASE("ConditionsMatched reflects last CheckConditions result", "[macro]")
{
	advss::Macro m("test");
	auto cond = AddCondition(m, false);

	m.CheckConditions();
	REQUIRE_FALSE(m.ConditionsMatched());

	cond->SetValue(true);
	m.CheckConditions();
	REQUIRE(m.ConditionsMatched());
}

TEST_CASE("CheckConditions returns false for group macros", "[macro]")
{
	std::vector<std::shared_ptr<advss::Macro>> children;
	auto group = advss::Macro::CreateGroup("group", children);
	REQUIRE_FALSE(group->CheckConditions());
}

// ---------------------------------------------------------------------------
// Pause
// ---------------------------------------------------------------------------

TEST_CASE("CheckConditions respects pause", "[macro]")
{
	advss::Macro m("test");
	auto cond = AddCondition(m, true);

	m.SetPaused(true);
	// When paused, conditions are not evaluated — _matched stays false
	REQUIRE_FALSE(m.CheckConditions());
}

TEST_CASE("CheckConditions runs when ignorePause is true while paused",
	  "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);

	m.SetPaused(true);
	REQUIRE(m.CheckConditions(/*ignorePause=*/true));
}

// ---------------------------------------------------------------------------
// ShouldRunActions - ActionTriggerMode::MACRO_RESULT_CHANGED (default)
// ---------------------------------------------------------------------------

TEST_CASE("ShouldRunActions is false before first CheckConditions", "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);
	// _actionModeMatch starts false, _matched starts false
	REQUIRE_FALSE(m.ShouldRunActions());
}

TEST_CASE("ShouldRunActions MACRO_RESULT_CHANGED: true on first match",
	  "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);

	// Default mode is MACRO_RESULT_CHANGED.
	// _lastMatched starts false, first check sets _matched=true -> changed
	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::MACRO_RESULT_CHANGED);
	m.CheckConditions();
	REQUIRE(m.ShouldRunActions());
}

TEST_CASE("ShouldRunActions MACRO_RESULT_CHANGED: false when result unchanged",
	  "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);

	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::MACRO_RESULT_CHANGED);
	m.CheckConditions(); // false -> true: changed
	m.CheckConditions(); // true -> true: unchanged
	REQUIRE_FALSE(m.ShouldRunActions());
}

TEST_CASE(
	"ShouldRunActions MACRO_RESULT_CHANGED: true again when result flips back",
	"[macro]")
{
	advss::Macro m("test");
	auto cond = AddCondition(m, true);
	AddAction(m);
	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::MACRO_RESULT_CHANGED);
	m.CheckConditions(); // false -> true
	REQUIRE(m.ShouldRunActions());
	m.CheckConditions(); // true -> true
	REQUIRE_FALSE(m.ShouldRunActions());
	cond->SetValue(false);
	m.CheckConditions(); // true -> false: changed
	cond->SetValue(true);
	m.CheckConditions(); // true -> false: changed
	REQUIRE(m.ShouldRunActions());
}

// ---------------------------------------------------------------------------
// ShouldRunActions - ActionTriggerMode::ALWAYS
// ---------------------------------------------------------------------------

TEST_CASE("ShouldRunActions ALWAYS: true every time conditions match",
	  "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);

	m.SetActionTriggerMode(advss::Macro::ActionTriggerMode::ALWAYS);
	m.CheckConditions();
	REQUIRE(m.ShouldRunActions());

	m.CheckConditions();
	REQUIRE(m.ShouldRunActions());
}

TEST_CASE("ShouldRunActions ALWAYS: false when conditions do not match",
	  "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, false);
	// No else actions, so nothing to run
	m.SetActionTriggerMode(advss::Macro::ActionTriggerMode::ALWAYS);
	m.CheckConditions();
	REQUIRE_FALSE(m.ShouldRunActions());
}

// ---------------------------------------------------------------------------
// ShouldRunActions - ActionTriggerMode::ANY_CONDITION_CHANGED
// ---------------------------------------------------------------------------

TEST_CASE("ShouldRunActions ANY_CONDITION_CHANGED: true when condition changes",
	  "[macro]")
{
	advss::Macro m("test");
	auto cond = AddCondition(m, false);
	AddAction(m);

	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::ANY_CONDITION_CHANGED);
	m.CheckConditions(); // baseline — no change yet

	cond->SetValue(true);
	m.CheckConditions(); // changed: false -> true
	REQUIRE(m.ShouldRunActions());
}

TEST_CASE("ShouldRunActions ANY_CONDITION_CHANGED: false when condition stable",
	  "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);

	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::ANY_CONDITION_CHANGED);
	m.CheckConditions(); // baseline
	m.CheckConditions(); // stable
	REQUIRE_FALSE(m.ShouldRunActions());
}

// ---------------------------------------------------------------------------
// ShouldRunActions - ActionTriggerMode::ANY_CONDITION_TRIGGERED
// ---------------------------------------------------------------------------

TEST_CASE("ShouldRunActions ANY_CONDITION_TRIGGERED: true on rising edge",
	  "[macro]")
{
	advss::Macro m("test");
	auto cond = AddCondition(m, false);
	AddAction(m);

	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::ANY_CONDITION_TRIGGERED);
	m.CheckConditions(); // baseline

	cond->SetValue(true);
	m.CheckConditions(); // rising edge
	REQUIRE(m.ShouldRunActions());
}

TEST_CASE("ShouldRunActions ANY_CONDITION_TRIGGERED: false on falling edge",
	  "[macro]")
{
	advss::Macro m("test");
	auto cond = AddCondition(m, true);
	AddElseAction(m); // need else actions so ShouldRunActions can be true

	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::ANY_CONDITION_TRIGGERED);
	m.CheckConditions(); // baseline (first eval, no rising edge)

	cond->SetValue(false);
	m.CheckConditions(); // falling edge — not a rising edge
	REQUIRE_FALSE(m.ShouldRunActions());
}

TEST_CASE("ShouldRunActions ANY_CONDITION_TRIGGERED: false when stable true",
	  "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);

	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::ANY_CONDITION_TRIGGERED);
	m.CheckConditions(); // baseline
	m.CheckConditions(); // stable true — no rising edge
	REQUIRE_FALSE(m.ShouldRunActions());
}

// ---------------------------------------------------------------------------
// RunCount
// ---------------------------------------------------------------------------

TEST_CASE("RunCount increments after PerformActions", "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);

	m.SetActionTriggerMode(advss::Macro::ActionTriggerMode::ALWAYS);
	m.CheckConditions();
	REQUIRE(m.RunCount() == 0);

	m.PerformActions(true);
	REQUIRE(m.RunCount() == 1);

	m.PerformActions(true);
	REQUIRE(m.RunCount() == 2);
}

TEST_CASE("ResetRunCount resets to zero", "[macro]")
{
	advss::Macro m("test");
	AddAction(m);

	m.PerformActions(true);
	m.PerformActions(true);
	REQUIRE(m.RunCount() == 2);

	m.ResetRunCount();
	REQUIRE(m.RunCount() == 0);
}

// ---------------------------------------------------------------------------
// Run status
// ---------------------------------------------------------------------------

TEST_CASE("PerformActionsWithStatus reports completed run", "[macro]")
{
	advss::Macro m("test");
	auto action = AddAction(m);

	REQUIRE(m.PerformActionsWithStatus(true).status ==
		advss::Macro::RunStatus::COMPLETED);
	REQUIRE(action->PerformCount() == 1);
}

TEST_CASE("PerformActionsWithStatus reports failed run", "[macro]")
{
	advss::Macro m("test");
	AddAction(m, false);
	auto skippedAction = AddAction(m);

	REQUIRE(m.PerformActionsWithStatus(true).status ==
		advss::Macro::RunStatus::FAILED);
	REQUIRE(skippedAction->PerformCount() == 0);
	REQUIRE_FALSE(m.PerformActions(true));
}

TEST_CASE("PerformActionsWithStatus reports paused macro", "[macro]")
{
	advss::Macro m("test");
	auto action = AddAction(m);
	m.SetPaused(true);

	REQUIRE(m.PerformActionsWithStatus(true).status ==
		advss::Macro::RunStatus::PAUSED);
	REQUIRE(action->PerformCount() == 0);
	REQUIRE(m.PerformActions(true));
}

TEST_CASE("PerformActionsWithStatus runs else actions", "[macro]")
{
	advss::Macro m("test");
	auto action = AddAction(m);
	auto elseAction = AddElseAction(m);

	REQUIRE(m.PerformActionsWithStatus(false).status ==
		advss::Macro::RunStatus::COMPLETED);
	REQUIRE(action->PerformCount() == 0);
	REQUIRE(elseAction->PerformCount() == 1);
}

TEST_CASE("PerformActionsWithStatus assigns increasing run ids", "[macro]")
{
	advss::Macro m("test");
	AddAction(m);

	const auto first = m.PerformActionsWithStatus(true).id;
	const auto second = m.PerformActionsWithStatus(true).id;
	REQUIRE(second > first);
}

// ---------------------------------------------------------------------------
// Run finished callback
// ---------------------------------------------------------------------------

TEST_CASE("Run finished callback receives run result", "[macro]")
{
	ResetRunFinishedRecord();
	advss::Macro m("test");
	AddElseAction(m);

	const auto result = m.PerformActionsWithStatus(false);

	const auto &record = GetRunFinishedRecord();
	REQUIRE(record.count == 1);
	REQUIRE(record.name == "test");
	REQUIRE(record.result.id == result.id);
	REQUIRE(record.result.status == advss::Macro::RunStatus::COMPLETED);
	REQUIRE_FALSE(record.match);
}

TEST_CASE("Run finished callback reports failed run", "[macro]")
{
	ResetRunFinishedRecord();
	advss::Macro m("test");
	AddAction(m, false);

	m.PerformActions(true);

	const auto &record = GetRunFinishedRecord();
	REQUIRE(record.count == 1);
	REQUIRE(record.result.status == advss::Macro::RunStatus::FAILED);
	REQUIRE(record.match);
}

TEST_CASE("PerformActionsWithStatus uses provided run id", "[macro]")
{
	ResetRunFinishedRecord();
	advss::Macro m("test");
	AddAction(m);

	const auto runId = advss::NewMacroRunId();
	const auto result =
		m.PerformActionsWithStatus(true, false, false, runId);

	REQUIRE(result.id == runId);
	REQUIRE(GetRunFinishedRecord().result.id == runId);
}

// ---------------------------------------------------------------------------
// Pause state
// ---------------------------------------------------------------------------

TEST_CASE("Paused is false by default", "[macro]")
{
	advss::Macro m("test");
	REQUIRE_FALSE(m.Paused());
}

TEST_CASE("SetPaused toggles pause state", "[macro]")
{
	advss::Macro m("test");
	m.SetPaused(true);
	REQUIRE(m.Paused());
	m.SetPaused(false);
	REQUIRE_FALSE(m.Paused());
}

TEST_CASE("Paused macros don't run actions", "[macro]")
{
	advss::Macro m("test");
	m.SetPaused(true);
	REQUIRE(m.Paused());
	auto action = AddAction(m);
	m.PerformActions(true);
	REQUIRE(action->PerformCount() == 0);
}

TEST_CASE("ShouldRunActions is false while paused", "[macro]")
{
	advss::Macro m("test");
	AddCondition(m, true);
	AddAction(m);

	m.SetActionTriggerMode(advss::Macro::ActionTriggerMode::ALWAYS);
	m.CheckConditions(/*ignorePause=*/true);
	m.SetPaused(true);
	REQUIRE_FALSE(m.ShouldRunActions());
}

// ---------------------------------------------------------------------------
// ActionTriggerMode getter/setter
// ---------------------------------------------------------------------------

TEST_CASE("GetActionTriggerMode returns the set mode", "[macro]")
{
	advss::Macro m("test");
	m.SetActionTriggerMode(advss::Macro::ActionTriggerMode::ALWAYS);
	REQUIRE(m.GetActionTriggerMode() ==
		advss::Macro::ActionTriggerMode::ALWAYS);

	m.SetActionTriggerMode(
		advss::Macro::ActionTriggerMode::ANY_CONDITION_TRIGGERED);
	REQUIRE(m.GetActionTriggerMode() ==
		advss::Macro::ActionTriggerMode::ANY_CONDITION_TRIGGERED);
}

// ---------------------------------------------------------------------------
// Hotkey ID persistence
// ---------------------------------------------------------------------------

static std::string savedHotkeyId(const advss::Macro &macro,
				 bool saveForCopy = false)
{
	OBSDataAutoRelease data = obs_data_create();
	macro.Save(data, saveForCopy);
	return obs_data_get_string(data, "hotkeyId");
}

TEST_CASE("New macros with hotkeys enabled get a hotkey ID", "[macro]")
{
	advss::GlobalMacroSettings settings;
	advss::Macro first("first", settings);
	advss::Macro second("second", settings);

	REQUIRE_FALSE(savedHotkeyId(first).empty());
	REQUIRE(savedHotkeyId(first) != savedHotkeyId(second));
}

TEST_CASE("New macros with hotkeys disabled have no hotkey ID", "[macro]")
{
	advss::GlobalMacroSettings settings;
	settings._newMacroRegisterHotkeys = false;
	advss::Macro macro("macro", settings);

	REQUIRE(savedHotkeyId(macro).empty());
}

TEST_CASE("Hotkey ID is kept across save and load", "[macro]")
{
	advss::GlobalMacroSettings settings;
	advss::Macro original("macro", settings);

	OBSDataAutoRelease data = obs_data_create();
	original.Save(data);

	advss::Macro loaded;
	loaded.Load(data);
	loaded.PostLoad();

	REQUIRE(savedHotkeyId(loaded) == savedHotkeyId(original));
}

TEST_CASE("Hotkey ID is kept when hotkeys are toggled", "[macro]")
{
	advss::GlobalMacroSettings settings;
	advss::Macro macro("macro", settings);
	const auto id = savedHotkeyId(macro);

	macro.EnablePauseHotkeys(false);
	macro.EnablePauseHotkeys(true);

	REQUIRE(savedHotkeyId(macro) == id);
}

TEST_CASE("Macros saved without a hotkey ID get one on load", "[macro]")
{
	OBSDataAutoRelease data = obs_data_create();
	obs_data_set_string(data, "name", "macro");

	advss::Macro macro;
	macro.Load(data);
	macro.PostLoad();

	REQUIRE_FALSE(savedHotkeyId(macro).empty());
}

TEST_CASE("Copied macros get a new hotkey ID", "[macro]")
{
	advss::GlobalMacroSettings settings;
	advss::Macro original("macro", settings);
	REQUIRE(savedHotkeyId(original, true).empty());

	OBSDataAutoRelease data = obs_data_create();
	original.Save(data, true);

	advss::Macro copy("copy", settings);
	copy.Load(data);
	copy.PostLoad();

	REQUIRE_FALSE(savedHotkeyId(copy).empty());
	REQUIRE(savedHotkeyId(copy) != savedHotkeyId(original));
}

TEST_CASE("Imported macros get a new hotkey ID", "[macro]")
{
	advss::GlobalMacroSettings settings;
	advss::Macro original("macro", settings);

	OBSDataAutoRelease data = obs_data_create();
	original.Save(data);
	OBSDataArrayAutoRelease array = obs_data_array_create();
	obs_data_array_push_back(array, data);

	const auto imported = advss::LoadImportedMacros(
		array,
		[](const std::shared_ptr<advss::Macro> &) { return true; });

	REQUIRE(imported.size() == 1);
	REQUIRE_FALSE(savedHotkeyId(*imported[0]).empty());
	REQUIRE(savedHotkeyId(*imported[0]) != savedHotkeyId(original));

	advss::GetTopLevelMacros().clear();
}

TEST_CASE("Move actions", "[macro]")
{
	advss::Macro macro("test");
	const bool isElse = GENERATE(false, true);
	auto &actions = isElse ? macro.ElseActions() : macro.Actions();
	const auto move = [&macro, isElse](int from, int to) {
		return isElse ? macro.MoveElseAction(from, to)
			      : macro.MoveAction(from, to);
	};
	for (int i = 0; i < 4; i++) {
		actions.emplace_back(std::make_shared<StubAction>(&macro));
	}
	const auto original = actions;

	REQUIRE_FALSE(move(1, 1));
	REQUIRE_FALSE(move(-1, 0));
	REQUIRE_FALSE(move(0, -1));
	REQUIRE_FALSE(move(4, 0));
	REQUIRE_FALSE(move(0, 4));
	REQUIRE(actions == original);

	REQUIRE(move(0, 2));
	REQUIRE(actions[0] == original[1]);
	REQUIRE(actions[1] == original[2]);
	REQUIRE(actions[2] == original[0]);
	REQUIRE(actions[3] == original[3]);
	for (int i = 0; i < 4; i++) {
		REQUIRE(actions[i]->GetIndex() == i);
	}

	REQUIRE(move(2, 0));
	REQUIRE(actions == original);
}

TEST_CASE("Moving conditions back restores order and logic", "[macro]")
{
	using Type = advss::Logic::Type;

	advss::Macro macro("test");
	auto &conditions = macro.Conditions();
	const std::vector<Type> logic = {Type::ROOT_NOT, Type::OR,
					 Type::AND_NOT, Type::OR_NOT};
	for (const auto type : logic) {
		conditions.emplace_back(
			std::make_shared<StubCondition>(&macro));
		conditions.back()->SetLogicType(type);
	}
	const auto original = conditions;

	for (int from = 0; from < 4; from++) {
		for (int to = 0; to < 4; to++) {
			if (from == to) {
				continue;
			}
			REQUIRE(macro.MoveCondition(from, to));
			REQUIRE(conditions[to] == original[from]);
			for (int i = 0; i < 4; i++) {
				REQUIRE(conditions[i]->GetIndex() == i);
				const auto type = conditions[i]->GetLogicType();
				REQUIRE(advss::Logic(type).IsValidSelection(i ==
									    0));
			}

			REQUIRE(macro.MoveCondition(to, from));
			REQUIRE(conditions == original);
			for (int i = 0; i < 4; i++) {
				REQUIRE(conditions[i]->GetLogicType() ==
					logic[i]);
			}
		}
	}
}
