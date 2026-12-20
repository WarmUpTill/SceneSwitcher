#include "variable-usage.hpp"
#include "macro-helpers.hpp"
#include "macro.hpp"
#include "obs-module-helper.hpp"
#include "sync-helpers.hpp"
#include "variable-ref.hpp"

#include <obs.hpp>

#include <set>

namespace advss {

static std::unordered_map<std::string, int> collectReferences(Macro *macro)
{
	VariableRefCollector collector;
	OBSDataAutoRelease data = obs_data_create();
	macro->Save(data);
	return collector.Counts();
}

std::unordered_map<std::string, VariableUsage> GetVariableUsage()
{
	std::unordered_map<std::string, VariableUsage> result;
	auto lock = LockContext();
	// Nested macros are saved as part of their parent macro
	for (const auto &macro : GetTopLevelMacros()) {
		for (const auto &[name, count] :
		     collectReferences(macro.get())) {
			auto &usage = result[name];
			usage.referenceCount += count;
			usage.macroNames.emplace_back(macro->Name());
		}
	}
	return result;
}

std::unordered_map<std::string, int> GetVariablesUsedByMacro(Macro *macro)
{
	if (!macro) {
		return {};
	}

	return collectReferences(macro);
}

std::unordered_map<std::string, int>
GetVariablesUsedByMacros(const std::vector<std::shared_ptr<Macro>> &macros)
{
	std::unordered_map<std::string, int> result;
	auto lock = LockContext();
	for (const auto &macro : macros) {
		for (const auto &[name, count] :
		     collectReferences(macro.get())) {
			result[name] += count;
		}
	}
	return result;
}

QString GetVariableUsageWarning(const QStringList &variableNames)
{
	const auto usage = GetVariableUsage();
	std::set<std::string> macroNames;
	for (const auto &name : variableNames) {
		const auto it = usage.find(name.toStdString());
		if (it != usage.end()) {
			macroNames.insert(it->second.macroNames.begin(),
					  it->second.macroNames.end());
		}
	}

	if (macroNames.empty()) {
		return "";
	}

	if (macroNames.size() == 1) {
		return QString("\n\n") +
		       obs_module_text(
			       "AdvSceneSwitcher.variable.remove.usage.single");
	}

	return "\n\n" +
	       QString(obs_module_text(
			       "AdvSceneSwitcher.variable.remove.usage.multiple"))
		       .arg(macroNames.size());
}

} // namespace advss
