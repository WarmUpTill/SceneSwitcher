#include "macro-undo-redo.hpp"

namespace advss {

void RegisterGroupCreateUndoRedo(const std::string &) {}
void RegisterGroupRemoveUndoRedo(const std::string &) {}
std::string SaveMacroOrder()
{
	return {};
}
void RegisterMacroMoveUndoRedo(const std::string &, const std::string &) {}

} // namespace advss
