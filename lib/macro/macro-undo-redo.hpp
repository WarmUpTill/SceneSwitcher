#pragma once
#include "macro-edit.hpp"

#include <obs-data.h>
#include <memory>
#include <string>
#include <vector>

namespace advss {

class Macro;

bool GetUndoRedoEnabled();
void SetUndoRedoEnabled(bool enabled);

void RegisterMacroAddUndoRedo(const std::string &macroName);
bool RegisterMacroRemoveUndoRedo(Macro *macro);
void RegisterSegmentAddUndoRedo(Macro *macro, MacroEdit::SegmentType type,
				int index);
void RegisterSegmentTypeChangeUndoRedo(Macro *macro,
				       MacroEdit::SegmentType type, int index,
				       const std::string &oldId,
				       obs_data_t *oldData, int oldLogic,
				       const std::string &newId,
				       obs_data_t *newData, int newLogic);
void RegisterSegmentRemoveUndoRedo(Macro *macro, MacroEdit::SegmentType type,
				   int index, const std::string &segmentId,
				   obs_data_t *segmentData, int logic);
void RegisterSegmentMoveUndoRedo(Macro *macro, MacroEdit::SegmentType type,
				 int from, int to);
void RegisterMacroRenameUndoRedo(const std::string &oldName,
				 const std::string &newName);
void RegisterGroupCreateUndoRedo(const std::string &groupName);
void RegisterGroupRemoveUndoRedo(const std::string &groupName);
void RegisterGroupDeleteUndoRedo(Macro *macro);
void RegisterMacroModifyUndoRedo(Macro *parentMacro, obs_data_t *beforeData);
void RegisterMacrosImportUndoRedo(
	const std::vector<std::shared_ptr<Macro>> &importedMacros);
std::string SaveMacroOrder();
void RegisterMacroMoveUndoRedo(const std::string &macroName,
			       const std::string &orderBefore);

} // namespace advss
