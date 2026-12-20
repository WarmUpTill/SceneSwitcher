#include "macro-undo-redo.hpp"

#include "advanced-scene-switcher.hpp"
#include "condition-logic.hpp"
#include "macro-action-factory.hpp"
#include "macro-condition-factory.hpp"
#include "macro-edit.hpp"
#include "macro-helpers.hpp"
#include "macro-segment-list.hpp"
#include "macro-settings.hpp"
#include "macro-signals.hpp"
#include "macro.hpp"
#include "obs-module-helper.hpp"
#include "plugin-state-helpers.hpp"
#include "sync-helpers.hpp"

#include <obs-frontend-api.h>
#include <obs.hpp>

#include <QCoreApplication>
#include <QString>

namespace advss {

using SegmentType = MacroEdit::SegmentType;

static bool undoRedoDisabled = false;

bool GetUndoRedoEnabled()
{
	return !undoRedoDisabled;
}

void SetUndoRedoEnabled(bool enabled)
{
	undoRedoDisabled = !enabled;
}

static bool UndoRedoEnabled()
{
	return !undoRedoDisabled;
}

[[maybe_unused]] static bool setupUndoRedoPersistence = []() {
	AddSaveStep([](obs_data_t *obj) {
		obs_data_set_bool(obj, "disableUndoRedo", undoRedoDisabled);
	});
	AddLoadStep([](obs_data_t *obj) {
		undoRedoDisabled = obs_data_get_bool(obj, "disableUndoRedo");
	});
	return true;
}();

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------

enum class SegmentOp { ADD, REMOVE };

static const char *segmentTypeName(SegmentType type)
{
	switch (type) {
	case SegmentType::ACTION:
		return obs_module_text("AdvSceneSwitcher.undo.segment.action");
	case SegmentType::ELSE_ACTION:
		return obs_module_text(
			"AdvSceneSwitcher.undo.segment.elseAction");
	case SegmentType::CONDITION:
		return obs_module_text(
			"AdvSceneSwitcher.undo.segment.condition");
	}
	return "";
}

static std::string fmtUndoName(const char *key, const std::string &arg1)
{
	return QString(obs_module_text(key))
		.arg(QString::fromStdString(arg1))
		.toStdString();
}

static std::string fmtUndoName(const char *key, const char *arg1,
			       const std::string &arg2)
{
	return QString(obs_module_text(key))
		.arg(arg1)
		.arg(QString::fromStdString(arg2))
		.toStdString();
}

static void updateMacroEditSegment(AdvSceneSwitcher *window,
				   const std::string &macroName, SegmentOp op,
				   SegmentType type, int idx)
{
	if (!SettingsWindowIsOpened()) {
		return;
	}
	auto *const macroEdit = window->ui->macroEdit;
	const auto current = macroEdit->GetMacro();
	if (!current || current->Name() != macroName) {
		const auto macro = GetWeakMacroByName(macroName.c_str()).lock();
		macroEdit->ClearSegmentWidgetCacheFor(macro.get());
		return;
	}

	// std::deque invalidates all element addresses on any insert or erase.
	// Re-point every existing widget before inserting/removing one, so none
	// hold stale pointers.
	macroEdit->SetActionData(*current);
	macroEdit->SetElseActionData(*current);
	macroEdit->SetConditionData(*current);

	if (op == SegmentOp::ADD) {
		macroEdit->InsertSegmentWidget(type, idx);
	} else {
		macroEdit->RemoveSegmentWidget(type, idx);
	}
}

// ---------------------------------------------------------------------------
// Macro-level undo/redo callbacks
// ---------------------------------------------------------------------------

// Callback data format for deletion: {"name": "MacroName"}
static void deleteMacroByName(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string name = obs_data_get_string(data, "name");
	const auto macro = GetWeakMacroByName(name.c_str()).lock();
	if (!macro) {
		return;
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macroEdit->ClearSegmentWidgetCacheFor(macro.get());
		MacroSegmentList::SetCachingEnabled(false);
		window->ui->macros->Remove(macro);
		MacroSegmentList::SetCachingEnabled(true);
		QCoreApplication::sendPostedEvents(nullptr,
						   QEvent::DeferredDelete);
	} else {
		auto lock = LockContext();
		RemoveMacroSubtree(macro);
	}

	MacroSignalManager::Instance()->Remove(QString::fromStdString(name));
}

// Callback data format for restoration:
// {"index": N, "parent_group": "GroupName", "macro": {...}}
static void restoreMacroFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const int index = (int)obs_data_get_int(data, "index");
	const std::string parentGroup =
		obs_data_get_string(data, "parent_group");
	OBSDataAutoRelease macroData = obs_data_get_obj(data, "macro");
	if (!macroData) {
		return;
	}

	auto macro = std::make_shared<Macro>();
	std::string macroName;
	{
		auto lock = LockContext();
		macro->Load(macroData);
		macro->PostLoad();
		RunAndClearPostLoadSteps();

		const auto parent =
			GetWeakMacroByName(parentGroup.c_str()).lock();
		InsertMacroSubtree(index, {macro}, parent);
		macroName = macro->Name();
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macros->Reset(
			GetTopLevelMacros(),
			GetGlobalMacroSettings()._highlightExecuted);
	}

	MacroSignalManager::Instance()->Add(QString::fromStdString(macroName));
}

// ---------------------------------------------------------------------------
// Group-delete undo/redo callbacks
// ---------------------------------------------------------------------------

// Callback data format:
// {"group_name": "...", "group_index": N, "parent_group": "...",
//  "group_data": {...}, "children": [{"data": {...}}, ...]}
// The children contain the contents of nested groups as well.
static void deleteGroupWithChildrenFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string groupName = obs_data_get_string(data, "group_name");
	const auto group = GetWeakMacroByName(groupName.c_str()).lock();
	if (!group || !group->IsGroup()) {
		return;
	}

	const auto children = GetGroupDescendants(group.get());

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macroEdit->ClearSegmentWidgetCacheFor(group.get());
		for (const auto &child : children) {
			window->ui->macroEdit->ClearSegmentWidgetCacheFor(
				child.get());
		}
		MacroSegmentList::SetCachingEnabled(false);
		window->ui->macros->Remove(group);
		MacroSegmentList::SetCachingEnabled(true);
		QCoreApplication::sendPostedEvents(nullptr,
						   QEvent::DeferredDelete);
	} else {
		auto lock = LockContext();
		RemoveMacroSubtree(group);
	}

	for (const auto &child : children) {
		MacroSignalManager::Instance()->Remove(
			QString::fromStdString(child->Name()));
	}
	MacroSignalManager::Instance()->Remove(
		QString::fromStdString(groupName));
}

static void restoreGroupWithChildrenFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const int groupIndex = (int)obs_data_get_int(data, "group_index");
	const std::string parentGroup =
		obs_data_get_string(data, "parent_group");
	OBSDataAutoRelease groupData = obs_data_get_obj(data, "group_data");
	OBSDataArrayAutoRelease childArray =
		obs_data_get_array(data, "children");
	if (!groupData) {
		return;
	}

	auto group = std::make_shared<Macro>();
	group->Load(groupData);

	std::vector<std::shared_ptr<Macro>> children;
	const size_t count = obs_data_array_count(childArray);
	for (size_t i = 0; i < count; i++) {
		OBSDataAutoRelease entry = obs_data_array_item(childArray, i);
		OBSDataAutoRelease childData = obs_data_get_obj(entry, "data");
		if (!childData) {
			continue;
		}
		auto child = std::make_shared<Macro>();
		{
			auto lock = LockContext();
			child->Load(childData);
			child->PostLoad();
			RunAndClearPostLoadSteps();
		}
		children.push_back(child);
	}

	const std::string restoredGroupName = group->Name();
	{
		auto lock = LockContext();
		std::deque<std::shared_ptr<Macro>> subtree = {group};
		subtree.insert(subtree.end(), children.begin(), children.end());
		Macro::RestoreGroupHierarchy(subtree);
		const auto parent =
			GetWeakMacroByName(parentGroup.c_str()).lock();
		InsertMacroSubtree(groupIndex, subtree, parent);
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macros->Reset(
			GetTopLevelMacros(),
			GetGlobalMacroSettings()._highlightExecuted);
	}

	MacroSignalManager::Instance()->Add(
		QString::fromStdString(restoredGroupName));
	for (const auto &child : children) {
		MacroSignalManager::Instance()->Add(
			QString::fromStdString(child->Name()));
	}
}

// Callback data format, in tree order:
// {"macros": [{"name": "...", "parent_group": "..."}, ...]}
static void restoreMacroOrderFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}
	OBSDataArrayAutoRelease order = obs_data_get_array(data, "macros");
	const size_t count = obs_data_array_count(order);

	{
		auto lock = LockContext();
		auto &macros = GetTopLevelMacros();
		if (count != macros.size()) {
			blog(LOG_WARNING, "cannot restore macro order: "
					  "macro count changed");
			return;
		}

		std::deque<std::shared_ptr<Macro>> reordered;
		std::vector<std::shared_ptr<Macro>> parents;
		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease entry =
				obs_data_array_item(order, i);
			const std::string name =
				obs_data_get_string(entry, "name");
			const std::string parentName =
				obs_data_get_string(entry, "parent_group");
			auto macro = GetWeakMacroByName(name.c_str()).lock();
			auto parent =
				GetWeakMacroByName(parentName.c_str()).lock();
			if (!macro || (!parentName.empty() && !parent)) {
				blog(LOG_WARNING,
				     "cannot restore macro order: "
				     "\"%s\" or its group not found",
				     name.c_str());
				return;
			}
			reordered.emplace_back(macro);
			parents.emplace_back(parent);
		}

		for (const auto &macro : reordered) {
			macro->SetParent(nullptr);
			macro->ResetGroupSize();
		}
		// Attach children before their groups, so each group already
		// has its final size when it is added to its own parent
		for (size_t i = count; i-- > 0;) {
			Macro::PrepareMoveToGroup(parents[i], reordered[i]);
		}
		macros = std::move(reordered);
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macros->Reset(
			GetTopLevelMacros(),
			GetGlobalMacroSettings()._highlightExecuted);
	}
}

// ---------------------------------------------------------------------------
// Group-level undo/redo callbacks
// ---------------------------------------------------------------------------

// Callback data format for both group and ungroup:
// {"group_name": "...", "group_index": N, "parent_group": "...",
//  "children": [{"name": "..."}, ...]}
static void removeGroupFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string groupName = obs_data_get_string(data, "group_name");
	const auto group = GetWeakMacroByName(groupName.c_str()).lock();
	if (!group || !group->IsGroup()) {
		return;
	}

	{
		auto lock = LockContext();
		Macro::RemoveGroup(group);
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macros->Reset(
			GetTopLevelMacros(),
			GetGlobalMacroSettings()._highlightExecuted);
		window->ui->macroEdit->ClearSegmentWidgetCacheFor(group.get());
	}

	MacroSignalManager::Instance()->Remove(
		QString::fromStdString(groupName));
}

static void restoreGroupFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string groupName = obs_data_get_string(data, "group_name");
	const int groupIndex = (int)obs_data_get_int(data, "group_index");
	const std::string parentGroup =
		obs_data_get_string(data, "parent_group");
	OBSDataArrayAutoRelease childArray =
		obs_data_get_array(data, "children");

	std::vector<std::shared_ptr<Macro>> children;
	const size_t count = obs_data_array_count(childArray);
	for (size_t i = 0; i < count; i++) {
		OBSDataAutoRelease item = obs_data_array_item(childArray, i);
		const std::string name = obs_data_get_string(item, "name");
		const auto macro = GetWeakMacroByName(name.c_str()).lock();
		if (macro) {
			children.push_back(macro);
		}
	}

	{
		auto lock = LockContext();
		const auto parent =
			GetWeakMacroByName(parentGroup.c_str()).lock();
		InsertGroup(groupName, groupIndex, children, parent);
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macros->Reset(
			GetTopLevelMacros(),
			GetGlobalMacroSettings()._highlightExecuted);
	}

	MacroSignalManager::Instance()->Add(QString::fromStdString(groupName));
}

// ---------------------------------------------------------------------------
// Segment-level undo/redo callbacks
// ---------------------------------------------------------------------------

// Callback data format for segment removal:
// {"macro": "Name", "type": N, "index": N}
static void removeSegmentFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string macroName = obs_data_get_string(data, "macro");
	const int type = (int)obs_data_get_int(data, "type");
	const int index = (int)obs_data_get_int(data, "index");

	const auto macro = GetWeakMacroByName(macroName.c_str()).lock();
	if (!macro) {
		return;
	}

	{
		auto lock = LockContext();
		switch ((SegmentType)type) {
		case SegmentType::ACTION:
			if (index >= 0 &&
			    index < (int)macro->Actions().size()) {
				macro->Actions().erase(
					macro->Actions().begin() + index);
				SetMacroAbortWait(true);
				GetMacroWaitCV().notify_all();
				macro->UpdateActionIndices();
			}
			break;
		case SegmentType::ELSE_ACTION:
			if (index >= 0 &&
			    index < (int)macro->ElseActions().size()) {
				macro->ElseActions().erase(
					macro->ElseActions().begin() + index);
				SetMacroAbortWait(true);
				GetMacroWaitCV().notify_all();
				macro->UpdateElseActionIndices();
			}
			break;
		case SegmentType::CONDITION:
			if (index >= 0 &&
			    index < (int)macro->Conditions().size()) {
				macro->Conditions().erase(
					macro->Conditions().begin() + index);
				macro->UpdateConditionIndices();
				if (index == 0 &&
				    !macro->Conditions().empty()) {
					macro->Conditions().at(0)->SetLogicType(
						Logic::Type::ROOT_NONE);
				}
			}
			break;
		}
	}

	if (auto *window = AdvSceneSwitcher::window) {
		updateMacroEditSegment(window, macroName, SegmentOp::REMOVE,
				       (SegmentType)type, index);
	}
}

// Callback data format for segment addition:
// {"macro": "Name", "type": N, "index": N, "id": "...", "logic": N,
//  "nextLogic": N (optional), "segment": {...}}
static void addSegmentFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string macroName = obs_data_get_string(data, "macro");
	const int type = (int)obs_data_get_int(data, "type");
	const int index = (int)obs_data_get_int(data, "index");
	const std::string id = obs_data_get_string(data, "id");
	const int logic = (int)obs_data_get_int(data, "logic");
	OBSDataAutoRelease segData = obs_data_get_obj(data, "segment");

	const auto macro = GetWeakMacroByName(macroName.c_str()).lock();
	if (!macro) {
		return;
	}

	{
		auto lock = LockContext();
		switch ((SegmentType)type) {
		case SegmentType::ACTION: {
			if (index < 0 || index > (int)macro->Actions().size()) {
				break;
			}
			macro->Actions().emplace(
				macro->Actions().begin() + index,
				MacroActionFactory::Create(id, macro.get()));
			if (segData) {
				macro->Actions().at(index)->Load(segData);
			}
			macro->Actions().at(index)->PostLoad();
			RunAndClearPostLoadSteps();
			macro->UpdateActionIndices();
			break;
		}
		case SegmentType::ELSE_ACTION: {
			if (index < 0 ||
			    index > (int)macro->ElseActions().size()) {
				break;
			}
			macro->ElseActions().emplace(
				macro->ElseActions().begin() + index,
				MacroActionFactory::Create(id, macro.get()));
			if (segData) {
				macro->ElseActions().at(index)->Load(segData);
			}
			macro->ElseActions().at(index)->PostLoad();
			RunAndClearPostLoadSteps();
			macro->UpdateElseActionIndices();
			break;
		}
		case SegmentType::CONDITION: {
			if (index < 0 ||
			    index > (int)macro->Conditions().size()) {
				break;
			}
			macro->Conditions().emplace(
				macro->Conditions().begin() + index,
				MacroConditionFactory::Create(id, macro.get()));
			if (segData) {
				macro->Conditions().at(index)->Load(segData);
			}
			macro->Conditions().at(index)->PostLoad();
			RunAndClearPostLoadSteps();
			macro->Conditions().at(index)->SetLogicType(
				(Logic::Type)logic);
			if (obs_data_has_user_value(data, "nextLogic") &&
			    index + 1 < (int)macro->Conditions().size()) {
				macro->Conditions().at(index + 1)->SetLogicType(
					(Logic::Type)obs_data_get_int(
						data, "nextLogic"));
			}
			macro->UpdateConditionIndices();
			break;
		}
		}
	}

	if (auto *window = AdvSceneSwitcher::window) {
		updateMacroEditSegment(window, macroName, SegmentOp::ADD,
				       (SegmentType)type, index);
	}
}

// Callback data format: {"macro": "Name", "type": N, "from": N, "to": N}
static void moveSegmentFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string macroName = obs_data_get_string(data, "macro");
	const auto type = (SegmentType)obs_data_get_int(data, "type");
	const int from = (int)obs_data_get_int(data, "from");
	const int to = (int)obs_data_get_int(data, "to");

	const auto macro = GetWeakMacroByName(macroName.c_str()).lock();
	if (!macro) {
		return;
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		auto *const macroEdit = window->ui->macroEdit;
		if (macroEdit->GetMacro() == macro) {
			macroEdit->MoveSegment(type, from, to);
			return;
		}
		macroEdit->ClearSegmentWidgetCacheFor(macro.get());
	}

	auto lock = LockContext();
	switch (type) {
	case SegmentType::ACTION:
		macro->MoveAction(from, to);
		break;
	case SegmentType::ELSE_ACTION:
		macro->MoveElseAction(from, to);
		break;
	case SegmentType::CONDITION:
		macro->MoveCondition(from, to);
		break;
	}
}

// ---------------------------------------------------------------------------
// Segment type-change undo/redo callback
// ---------------------------------------------------------------------------

// Same data format as addSegmentFromData:
// {"macro": "Name", "type": N, "index": N, "id": "...", "logic": N,
//  "segment": {...}}
static void replaceSegmentFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string macroName = obs_data_get_string(data, "macro");
	const int type = (int)obs_data_get_int(data, "type");
	const int index = (int)obs_data_get_int(data, "index");
	const std::string id = obs_data_get_string(data, "id");
	const int logic = (int)obs_data_get_int(data, "logic");
	OBSDataAutoRelease segData = obs_data_get_obj(data, "segment");

	const auto macro = GetWeakMacroByName(macroName.c_str()).lock();
	if (!macro) {
		return;
	}

	{
		auto lock = LockContext();
		switch ((SegmentType)type) {
		case SegmentType::ACTION: {
			if (index < 0 ||
			    index >= (int)macro->Actions().size()) {
				break;
			}
			macro->Actions().erase(macro->Actions().begin() +
					       index);
			macro->Actions().emplace(
				macro->Actions().begin() + index,
				MacroActionFactory::Create(id, macro.get()));
			if (segData) {
				macro->Actions().at(index)->Load(segData);
			}
			macro->Actions().at(index)->PostLoad();
			RunAndClearPostLoadSteps();
			macro->UpdateActionIndices();
			break;
		}
		case SegmentType::ELSE_ACTION: {
			if (index < 0 ||
			    index >= (int)macro->ElseActions().size()) {
				break;
			}
			macro->ElseActions().erase(
				macro->ElseActions().begin() + index);
			macro->ElseActions().emplace(
				macro->ElseActions().begin() + index,
				MacroActionFactory::Create(id, macro.get()));
			if (segData) {
				macro->ElseActions().at(index)->Load(segData);
			}
			macro->ElseActions().at(index)->PostLoad();
			RunAndClearPostLoadSteps();
			macro->UpdateElseActionIndices();
			break;
		}
		case SegmentType::CONDITION: {
			if (index < 0 ||
			    index >= (int)macro->Conditions().size()) {
				break;
			}
			macro->Conditions().erase(macro->Conditions().begin() +
						  index);
			macro->Conditions().emplace(
				macro->Conditions().begin() + index,
				MacroConditionFactory::Create(id, macro.get()));
			if (segData) {
				macro->Conditions().at(index)->Load(segData);
			}
			macro->Conditions().at(index)->PostLoad();
			RunAndClearPostLoadSteps();
			macro->Conditions().at(index)->SetLogicType(
				(Logic::Type)logic);
			macro->UpdateConditionIndices();
			break;
		}
		}
	}

	if (auto *window = AdvSceneSwitcher::window) {
		updateMacroEditSegment(window, macroName, SegmentOp::REMOVE,
				       (SegmentType)type, index);
		updateMacroEditSegment(window, macroName, SegmentOp::ADD,
				       (SegmentType)type, index);
	}
}

// ---------------------------------------------------------------------------
// Macro state restore callback
// ---------------------------------------------------------------------------

// Callback data format: {"name": "MacroName", "macro": {...}}
static void restoreMacroStateFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string macroName = obs_data_get_string(data, "name");
	OBSDataAutoRelease macroData = obs_data_get_obj(data, "macro");
	if (!macroData) {
		return;
	}

	const auto macro = GetWeakMacroByName(macroName.c_str()).lock();
	if (!macro) {
		return;
	}

	auto *const window = AdvSceneSwitcher::window;
	const bool uiVisible = SettingsWindowIsOpened() && window;
	auto *const macroEdit = uiVisible ? window->ui->macroEdit : nullptr;
	const bool isCurrent = macroEdit && macroEdit->GetMacro() &&
			       macroEdit->GetMacro()->Name() == macroName;

	// Clear widgets while data is still valid; also saves splitter positions.
	if (isCurrent) {
		MacroSegmentList::SetCachingEnabled(false);
		macroEdit->SetMacro({});
	} else if (macroEdit) {
		macroEdit->ClearSegmentWidgetCacheFor(macro.get());
	}

	const QList<int> savedCondSplitter =
		macro->GetActionConditionSplitterPosition();
	const QList<int> savedElseSplitter =
		macro->GetElseActionSplitterPosition();

	// Flush deferred-delete widgets before the deques are cleared.
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

	if (isCurrent) {
		MacroSegmentList::SetCachingEnabled(true);
	}

	{
		auto lock = LockContext();
		macro->Conditions().clear();
		macro->Actions().clear();
		macro->ElseActions().clear();
		macro->Load(macroData);
		macro->PostLoad();
		RunAndClearPostLoadSteps();
	}

	if (isCurrent) {
		if (!savedCondSplitter.isEmpty()) {
			macro->SetActionConditionSplitterPosition(
				savedCondSplitter);
		}
		if (!savedElseSplitter.isEmpty()) {
			macro->SetElseActionSplitterPosition(savedElseSplitter);
		}
		macroEdit->SetMacro(macro);
	}
}

// ---------------------------------------------------------------------------
// Rename undo/redo callback
// ---------------------------------------------------------------------------

// Callback data format: {"old_name": "...", "new_name": "..."}
// Used for both undo (new->old) and redo (old->new) by swapping order in
// obs_frontend_add_undo_redo_action.
static void renameMacroFromData(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}

	const std::string oldName = obs_data_get_string(data, "old_name");
	const std::string newName = obs_data_get_string(data, "new_name");

	const auto macro = GetWeakMacroByName(oldName.c_str()).lock();
	if (!macro) {
		return;
	}

	{
		auto lock = LockContext();
		macro->SetName(newName);
	}

	MacroSignalManager::Instance()->Rename(QString::fromStdString(oldName),
					       QString::fromStdString(newName));

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macros->Reset(
			GetTopLevelMacros(),
			GetGlobalMacroSettings()._highlightExecuted);
	}
}

// ---------------------------------------------------------------------------
// Batch macro undo/redo callbacks (for import)
// ---------------------------------------------------------------------------

// Callback data format: {"names": [{"name": "..."}, ...]}
static void deleteMacrosBatch(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}
	OBSDataArrayAutoRelease names = obs_data_get_array(data, "names");
	const int count = (int)obs_data_array_count(names);

	auto *const window = AdvSceneSwitcher::window;
	const bool uiVisible = SettingsWindowIsOpened() && window;

	for (int i = count - 1; i >= 0; i--) {
		OBSDataAutoRelease item = obs_data_array_item(names, i);
		const std::string name = obs_data_get_string(item, "name");
		const auto macro = GetWeakMacroByName(name.c_str()).lock();
		if (!macro) {
			continue;
		}

		if (uiVisible) {
			window->ui->macroEdit->ClearSegmentWidgetCacheFor(
				macro.get());
			MacroSegmentList::SetCachingEnabled(false);
			window->ui->macros->Remove(macro);
			MacroSegmentList::SetCachingEnabled(true);
			QCoreApplication::sendPostedEvents(
				nullptr, QEvent::DeferredDelete);
		} else {
			auto lock = LockContext();
			RemoveMacroSubtree(macro);
		}

		MacroSignalManager::Instance()->Remove(
			QString::fromStdString(name));
	}
}

// Callback data format:
// {"macros": [{"index": N, "parent_group": "...", "macro": {...}}, ...]}
static void restoreMacrosBatch(const char *jsonData)
{
	OBSDataAutoRelease data = obs_data_create_from_json(jsonData);
	if (!data) {
		return;
	}
	OBSDataArrayAutoRelease macrosArray =
		obs_data_get_array(data, "macros");
	const size_t count = obs_data_array_count(macrosArray);

	std::vector<std::string> addedNames;
	for (size_t i = 0; i < count; i++) {
		OBSDataAutoRelease entry = obs_data_array_item(macrosArray, i);
		const int index = (int)obs_data_get_int(entry, "index");
		const std::string parentGroup =
			obs_data_get_string(entry, "parent_group");
		OBSDataAutoRelease macroData = obs_data_get_obj(entry, "macro");
		if (!macroData) {
			continue;
		}

		auto macro = std::make_shared<Macro>();
		{
			auto lock = LockContext();
			macro->Load(macroData);
			macro->PostLoad();
			RunAndClearPostLoadSteps();

			// The group contents are restored by the following
			// entries, which will update the group size
			macro->ResetGroupSize();

			const auto parent =
				GetWeakMacroByName(parentGroup.c_str()).lock();
			InsertMacroSubtree(index, {macro}, parent);
		}

		addedNames.push_back(macro->Name());
	}

	auto *const window = AdvSceneSwitcher::window;
	if (SettingsWindowIsOpened() && window) {
		window->ui->macros->Reset(
			GetTopLevelMacros(),
			GetGlobalMacroSettings()._highlightExecuted);
	}

	for (const auto &name : addedNames) {
		MacroSignalManager::Instance()->Add(
			QString::fromStdString(name));
	}
}

// ---------------------------------------------------------------------------
// Public registration functions
// ---------------------------------------------------------------------------

void RegisterMacroAddUndoRedo(const std::string &macroName)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	const auto macro = GetWeakMacroByName(macroName.c_str()).lock();
	if (!macro || macro->IsGroup()) {
		return;
	}

	const auto &macros = GetTopLevelMacros();
	int index = -1;
	for (int i = 0; i < (int)macros.size(); i++) {
		if (macros[i]->Name() == macroName) {
			index = i;
			break;
		}
	}
	if (index < 0) {
		return;
	}

	std::string parentGroup;
	if (macro->Parent()) {
		parentGroup = macro->Parent()->Name();
	}

	OBSDataAutoRelease macroData = obs_data_create();
	macro->Save(macroData);

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "name", macroName.c_str());

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_int(redoData, "index", index);
	obs_data_set_string(redoData, "parent_group", parentGroup.c_str());
	obs_data_set_obj(redoData, "macro", macroData);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.addMacro", macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &deleteMacroByName,
					  &restoreMacroFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

bool RegisterMacroRemoveUndoRedo(Macro *macro)
{
	if (!UndoRedoEnabled()) {
		return false;
	}
	if (!macro || macro->IsGroup()) {
		return false;
	}

	const std::string macroName = macro->Name();

	const auto &macros = GetTopLevelMacros();
	int index = -1;
	for (int i = 0; i < (int)macros.size(); i++) {
		if (macros[i].get() == macro) {
			index = i;
			break;
		}
	}
	if (index < 0) {
		return false;
	}

	std::string parentGroup;
	if (macro->Parent()) {
		parentGroup = macro->Parent()->Name();
	}

	OBSDataAutoRelease macroData = obs_data_create();
	macro->Save(macroData);

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_int(undoData, "index", index);
	obs_data_set_string(undoData, "parent_group", parentGroup.c_str());
	obs_data_set_obj(undoData, "macro", macroData);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "name", macroName.c_str());

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.removeMacro", macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &restoreMacroFromData,
					  &deleteMacroByName,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
	return true;
}

void RegisterSegmentAddUndoRedo(Macro *macro, SegmentType type, int index)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	if (!macro) {
		return;
	}

	const std::string macroName = macro->Name();
	std::string id;
	int logic = (int)Logic::Type::ROOT_NONE;
	OBSDataAutoRelease segData = obs_data_create();

	{
		auto lock = LockContext();
		switch (type) {
		case SegmentType::ACTION:
			if (index < (int)macro->Actions().size()) {
				macro->Actions().at(index)->Save(segData);
				id = macro->Actions().at(index)->GetId();
			}
			break;
		case SegmentType::ELSE_ACTION:
			if (index < (int)macro->ElseActions().size()) {
				macro->ElseActions().at(index)->Save(segData);
				id = macro->ElseActions().at(index)->GetId();
			}
			break;
		case SegmentType::CONDITION:
			if (index < (int)macro->Conditions().size()) {
				macro->Conditions().at(index)->Save(segData);
				id = macro->Conditions().at(index)->GetId();
				logic = (int)macro->Conditions()
						.at(index)
						->GetLogicType();
			}
			break;
		}
	}

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "macro", macroName.c_str());
	obs_data_set_int(undoData, "type", (int)type);
	obs_data_set_int(undoData, "index", index);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "macro", macroName.c_str());
	obs_data_set_int(redoData, "type", (int)type);
	obs_data_set_int(redoData, "index", index);
	obs_data_set_string(redoData, "id", id.c_str());
	obs_data_set_int(redoData, "logic", logic);
	obs_data_set_obj(redoData, "segment", segData);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.addSegment",
			    segmentTypeName(type), macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &removeSegmentFromData,
					  &addSegmentFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterSegmentRemoveUndoRedo(Macro *macro, SegmentType type, int index,
				   const std::string &segmentId,
				   obs_data_t *segmentData, int logic)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	if (!macro) {
		return;
	}

	const std::string macroName = macro->Name();

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "macro", macroName.c_str());
	obs_data_set_int(undoData, "type", (int)type);
	obs_data_set_int(undoData, "index", index);
	obs_data_set_string(undoData, "id", segmentId.c_str());
	obs_data_set_int(undoData, "logic", logic);
	obs_data_set_obj(undoData, "segment", segmentData);
	if (type == SegmentType::CONDITION && index == 0 &&
	    macro->Conditions().size() > 1) {
		obs_data_set_int(
			undoData, "nextLogic",
			(int)macro->Conditions().at(1)->GetLogicType());
	}

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "macro", macroName.c_str());
	obs_data_set_int(redoData, "type", (int)type);
	obs_data_set_int(redoData, "index", index);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.removeSegment",
			    segmentTypeName(type), macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &addSegmentFromData,
					  &removeSegmentFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

static OBSDataArrayAutoRelease
buildChildArray(const std::vector<std::shared_ptr<Macro>> &children)
{
	OBSDataArrayAutoRelease arr = obs_data_array_create();
	for (const auto &child : children) {
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "name", child->Name().c_str());
		obs_data_array_push_back(arr, item);
	}
	return arr;
}

void RegisterGroupCreateUndoRedo(const std::string &groupName)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	const auto group = GetWeakMacroByName(groupName.c_str()).lock();
	if (!group || !group->IsGroup()) {
		return;
	}

	const auto &macros = GetTopLevelMacros();
	int groupIndex = -1;
	for (int i = 0; i < (int)macros.size(); i++) {
		if (macros[i].get() == group.get()) {
			groupIndex = i;
			break;
		}
	}
	if (groupIndex < 0) {
		return;
	}

	const auto parent = group->Parent();
	const std::string parentGroup = parent ? parent->Name() : "";

	const auto children = GetGroupChildren(group.get());
	OBSDataArrayAutoRelease childArray = buildChildArray(children);

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "group_name", groupName.c_str());
	obs_data_set_int(undoData, "group_index", groupIndex);
	obs_data_set_string(undoData, "parent_group", parentGroup.c_str());
	obs_data_set_array(undoData, "children", childArray);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "group_name", groupName.c_str());
	obs_data_set_int(redoData, "group_index", groupIndex);
	obs_data_set_string(redoData, "parent_group", parentGroup.c_str());
	obs_data_set_array(redoData, "children", childArray);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.groupMacros", groupName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &removeGroupFromData,
					  &restoreGroupFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterGroupRemoveUndoRedo(const std::string &groupName)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	const auto group = GetWeakMacroByName(groupName.c_str()).lock();
	if (!group || !group->IsGroup()) {
		return;
	}

	const auto &macros = GetTopLevelMacros();
	int groupIndex = -1;
	for (int i = 0; i < (int)macros.size(); i++) {
		if (macros[i].get() == group.get()) {
			groupIndex = i;
			break;
		}
	}
	if (groupIndex < 0) {
		return;
	}

	const auto parent = group->Parent();
	const std::string parentGroup = parent ? parent->Name() : "";

	const auto children = GetGroupChildren(group.get());
	OBSDataArrayAutoRelease childArray = buildChildArray(children);

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "group_name", groupName.c_str());
	obs_data_set_int(undoData, "group_index", groupIndex);
	obs_data_set_string(undoData, "parent_group", parentGroup.c_str());
	obs_data_set_array(undoData, "children", childArray);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "group_name", groupName.c_str());
	obs_data_set_int(redoData, "group_index", groupIndex);
	obs_data_set_string(redoData, "parent_group", parentGroup.c_str());
	obs_data_set_array(redoData, "children", childArray);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.ungroupMacros", groupName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &restoreGroupFromData,
					  &removeGroupFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterGroupDeleteUndoRedo(Macro *macro)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	if (!macro || !macro->IsGroup()) {
		return;
	}

	const std::string groupName = macro->Name();

	const auto &macros = GetTopLevelMacros();
	int groupIndex = -1;
	for (int i = 0; i < (int)macros.size(); i++) {
		if (macros[i].get() == macro) {
			groupIndex = i;
			break;
		}
	}
	if (groupIndex < 0) {
		return;
	}

	const auto parent = macro->Parent();
	const std::string parentGroup = parent ? parent->Name() : "";

	OBSDataAutoRelease groupData = obs_data_create();
	macro->Save(groupData);

	const auto children = GetGroupDescendants(macro);
	OBSDataArrayAutoRelease childArray = obs_data_array_create();
	for (const auto &child : children) {
		OBSDataAutoRelease childData = obs_data_create();
		child->Save(childData);
		OBSDataAutoRelease entry = obs_data_create();
		obs_data_set_obj(entry, "data", childData);
		obs_data_array_push_back(childArray, entry);
	}

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "group_name", groupName.c_str());
	obs_data_set_int(undoData, "group_index", groupIndex);
	obs_data_set_string(undoData, "parent_group", parentGroup.c_str());
	obs_data_set_obj(undoData, "group_data", groupData);
	obs_data_set_array(undoData, "children", childArray);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "group_name", groupName.c_str());
	obs_data_set_int(redoData, "group_index", groupIndex);
	obs_data_set_string(redoData, "parent_group", parentGroup.c_str());
	obs_data_set_obj(redoData, "group_data", groupData);
	obs_data_set_array(redoData, "children", childArray);

	const std::string actionName = fmtUndoName(
		"AdvSceneSwitcher.undo.removeMacroGroup", groupName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &restoreGroupWithChildrenFromData,
					  &deleteGroupWithChildrenFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterMacroRenameUndoRedo(const std::string &oldName,
				 const std::string &newName)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "old_name", newName.c_str());
	obs_data_set_string(undoData, "new_name", oldName.c_str());

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "old_name", oldName.c_str());
	obs_data_set_string(redoData, "new_name", newName.c_str());

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.renameMacro", oldName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &renameMacroFromData,
					  &renameMacroFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterSegmentMoveUndoRedo(Macro *macro, SegmentType type, int from,
				 int to)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	if (!macro) {
		return;
	}

	const std::string macroName = macro->Name();

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "macro", macroName.c_str());
	obs_data_set_int(undoData, "type", (int)type);
	obs_data_set_int(undoData, "from", to);
	obs_data_set_int(undoData, "to", from);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "macro", macroName.c_str());
	obs_data_set_int(redoData, "type", (int)type);
	obs_data_set_int(redoData, "from", from);
	obs_data_set_int(redoData, "to", to);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.moveSegment",
			    segmentTypeName(type), macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &moveSegmentFromData,
					  &moveSegmentFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterSegmentTypeChangeUndoRedo(Macro *macro, SegmentType type,
				       int index, const std::string &oldId,
				       obs_data_t *oldData, int oldLogic,
				       const std::string &newId,
				       obs_data_t *newData, int newLogic)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	if (!macro) {
		return;
	}

	const std::string macroName = macro->Name();

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "macro", macroName.c_str());
	obs_data_set_int(undoData, "type", (int)type);
	obs_data_set_int(undoData, "index", index);
	obs_data_set_string(undoData, "id", oldId.c_str());
	obs_data_set_int(undoData, "logic", oldLogic);
	obs_data_set_obj(undoData, "segment", oldData);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "macro", macroName.c_str());
	obs_data_set_int(redoData, "type", (int)type);
	obs_data_set_int(redoData, "index", index);
	obs_data_set_string(redoData, "id", newId.c_str());
	obs_data_set_int(redoData, "logic", newLogic);
	obs_data_set_obj(redoData, "segment", newData);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.changeSegmentType",
			    segmentTypeName(type), macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &replaceSegmentFromData,
					  &replaceSegmentFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterMacroModifyUndoRedo(Macro *parentMacro, obs_data_t *beforeData)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	if (!parentMacro || !beforeData) {
		return;
	}

	const std::string macroName = parentMacro->Name();

	OBSDataAutoRelease afterMacroData = obs_data_create();
	parentMacro->Save(afterMacroData);

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_string(undoData, "name", macroName.c_str());
	obs_data_set_obj(undoData, "macro", beforeData);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_string(redoData, "name", macroName.c_str());
	obs_data_set_obj(redoData, "macro", afterMacroData);

	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.modifyMacro", macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &restoreMacroStateFromData,
					  &restoreMacroStateFromData,
					  obs_data_get_json(undoData),
					  obs_data_get_json(redoData), false);
}

void RegisterMacrosImportUndoRedo(
	const std::vector<std::shared_ptr<Macro>> &importedMacros)
{
	if (!UndoRedoEnabled()) {
		return;
	}
	if (importedMacros.empty()) {
		return;
	}

	OBSDataArrayAutoRelease namesArray = obs_data_array_create();
	OBSDataArrayAutoRelease macrosArray = obs_data_array_create();

	const auto &allMacros = GetTopLevelMacros();
	for (const auto &macro : importedMacros) {
		const std::string macroName = macro->Name();

		OBSDataAutoRelease nameItem = obs_data_create();
		obs_data_set_string(nameItem, "name", macroName.c_str());
		obs_data_array_push_back(namesArray, nameItem);

		int index = -1;
		for (int i = 0; i < (int)allMacros.size(); i++) {
			if (allMacros[i].get() == macro.get()) {
				index = i;
				break;
			}
		}
		if (index < 0) {
			continue;
		}

		std::string parentGroup;
		if (macro->Parent()) {
			parentGroup = macro->Parent()->Name();
		}

		OBSDataAutoRelease macroData = obs_data_create();
		macro->Save(macroData);

		OBSDataAutoRelease entry = obs_data_create();
		obs_data_set_int(entry, "index", index);
		obs_data_set_string(entry, "parent_group", parentGroup.c_str());
		obs_data_set_obj(entry, "macro", macroData);
		obs_data_array_push_back(macrosArray, entry);
	}

	OBSDataAutoRelease undoData = obs_data_create();
	obs_data_set_array(undoData, "names", namesArray);

	OBSDataAutoRelease redoData = obs_data_create();
	obs_data_set_array(redoData, "macros", macrosArray);

	obs_frontend_add_undo_redo_action(
		obs_module_text("AdvSceneSwitcher.undo.importMacros"),
		&deleteMacrosBatch, &restoreMacrosBatch,
		obs_data_get_json(undoData), obs_data_get_json(redoData),
		false);
}

std::string SaveMacroOrder()
{
	OBSDataArrayAutoRelease order = obs_data_array_create();
	for (const auto &macro : GetTopLevelMacros()) {
		const auto parent = macro->Parent();
		OBSDataAutoRelease entry = obs_data_create();
		obs_data_set_string(entry, "name", macro->Name().c_str());
		obs_data_set_string(entry, "parent_group",
				    parent ? parent->Name().c_str() : "");
		obs_data_array_push_back(order, entry);
	}
	OBSDataAutoRelease data = obs_data_create();
	obs_data_set_array(data, "macros", order);
	return obs_data_get_json(data);
}

void RegisterMacroMoveUndoRedo(const std::string &macroName,
			       const std::string &orderBefore)
{
	if (!UndoRedoEnabled()) {
		return;
	}

	const auto orderAfter = SaveMacroOrder();
	const std::string actionName =
		fmtUndoName("AdvSceneSwitcher.undo.moveMacro", macroName);
	obs_frontend_add_undo_redo_action(actionName.c_str(),
					  &restoreMacroOrderFromData,
					  &restoreMacroOrderFromData,
					  orderBefore.c_str(),
					  orderAfter.c_str(), false);
}

} // namespace advss
