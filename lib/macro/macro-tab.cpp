#include "advanced-scene-switcher.hpp"
#include "macro-action-edit.hpp"
#include "macro-condition-edit.hpp"
#include "macro-export-import-dialog.hpp"
#include "macro-helpers.hpp"
#include "macro-search.hpp"
#include "macro-settings.hpp"
#include "macro-signals.hpp"
#include "macro-tree.hpp"
#include "macro-undo-redo.hpp"
#include "macro.hpp"
#include "math-helpers.hpp"
#include "name-dialog.hpp"
#include "path-helpers.hpp"
#include "splitter-helpers.hpp"
#include "switcher-data.hpp"
#include "ui-helpers.hpp"
#include "utility.hpp"
#include "version.h"

#include <obs-frontend-api.h>

#include <QColor>
#include <QMenu>
#include <QShortcut>

#include <algorithm>
#include <regex>

namespace advss {

static QObject *addPulse = nullptr;
static QTimer onChangeHighlightTimer;
static std::chrono::high_resolution_clock::time_point
	lastOnChangeHighlightCheckTime{};

static void disableAddButtonHighlight()
{
	if (addPulse) {
		addPulse->deleteLater();
		addPulse = nullptr;
	}
}

static bool macroNameExists(const std::string &name)
{
	return !!GetMacroByName(name.c_str());
}

static bool newMacroNameIsValid(const std::string &name)
{
	if (!macroNameExists(name)) {
		return true;
	}

	auto macro = GetMacroByName(name.c_str());
	if (!macro) {
		return false;
	}

	QString fmt = obs_module_text(
		macro->IsGroup() ? "AdvSceneSwitcher.macroTab.groupNameExists"
				 : "AdvSceneSwitcher.macroTab.macroNameExists");

	DisplayMessage(fmt.arg(QString::fromStdString(name)));
	return false;
}

static bool askForMacroName(QWidget *parent, const QString &title,
			    const QString &prompt, std::string &name,
			    QString initialText,
			    const std::string &currentName = "")
{
	while (NameDialog::AskForName(parent, title, prompt, name,
				      initialText)) {
		if (name.empty()) {
			return false;
		}
		if (name == currentName || newMacroNameIsValid(name)) {
			return true;
		}
		initialText = QString::fromStdString(name);
	}
	return false;
}

static std::string getMacroCopyName(const std::string &name)
{
	// Digits are limited to avoid exceeding the range of int
	static const std::regex numberSuffix(" ([1-9][0-9]{0,8})$");

	std::string baseName = name;
	int i = 2;
	std::smatch match;
	if (std::regex_search(name, match, numberSuffix)) {
		baseName = match.prefix();
		i = std::stoi(match[1]) + 1;
	}

	std::string copyName = baseName + " " + std::to_string(i);
	while (macroNameExists(copyName)) {
		copyName = baseName + " " + std::to_string(++i);
	}
	return copyName;
}

bool AdvSceneSwitcher::AddNewMacro(std::shared_ptr<Macro> &res,
				   std::string &name)
{
	const QString fmt(
		obs_module_text("AdvSceneSwitcher.macroTab.defaultname"));
	int i = 1;

	QString placeHolderText = fmt.arg(i);
	while ((macroNameExists(placeHolderText.toUtf8().constData()))) {
		placeHolderText = fmt.arg(++i);
	}

	if (!askForMacroName(this,
			     obs_module_text("AdvSceneSwitcher.macroTab.add"),
			     obs_module_text("AdvSceneSwitcher.macroTab.name"),
			     name, placeHolderText)) {
		return false;
	}

	res = std::make_shared<Macro>(name, GetGlobalMacroSettings());
	return true;
}

static void
clearSearchIfMacrosAreHidden(QLineEdit *searchText, MacroTree *tree,
			     const std::vector<std::shared_ptr<Macro>> &macros)
{
	const bool allVisible = std::all_of(
		macros.begin(), macros.end(),
		[](const std::shared_ptr<Macro> &macro) {
			return MacroMatchesSearchFilter(macro.get());
		});
	if (allVisible) {
		return;
	}

	searchText->clear();
	tree->scrollTo(tree->currentIndex());
}

void AdvSceneSwitcher::on_macroAdd_clicked()
{
	std::string name;
	std::shared_ptr<Macro> newMacro;
	if (!AddNewMacro(newMacro, name)) {
		return;
	}

	disableAddButtonHighlight();

	auto selectedMacro = GetSelectedMacro();
	if (!selectedMacro) {
		ui->macros->Add(newMacro);
	} else if (selectedMacro->IsGroup()) {
		ui->macros->ExpandGroup(selectedMacro);
		Macro::PrepareMoveToGroup(selectedMacro, newMacro);
		ui->macros->AddToGroup(newMacro, selectedMacro);
	} else {
		Macro::PrepareMoveToGroup(selectedMacro->Parent(), newMacro);
		ui->macros->Add(newMacro, selectedMacro);
	}

	MacroSignalManager::Instance()->Add(QString::fromStdString(name));
	RegisterMacroAddUndoRedo(name);
	clearSearchIfMacrosAreHidden(ui->macroSearchText, ui->macros,
				     {newMacro});
}

void AdvSceneSwitcher::RemoveMacro(std::shared_ptr<Macro> &macro)
{
	if (!macro) {
		return;
	}

	auto name = QString::fromStdString(macro->Name());
	if (macro->IsGroup()) {
		RegisterGroupDeleteUndoRedo(macro.get());
	} else {
		RegisterMacroRemoveUndoRedo(macro.get());
	}

	for (const auto &m : GetMacrosWithGroupContents({macro})) {
		ui->macroEdit->ClearSegmentWidgetCacheFor(m.get());
	}

	// Don't cache widgets for about to be deleted macros
	MacroSegmentList::SetCachingEnabled(false);
	ui->macros->Remove(macro);
	MacroSegmentList::SetCachingEnabled(true);

	MacroSignalManager::Instance()->Remove(name);
}

static QString
getRemoveWarning(const std::vector<std::shared_ptr<Macro>> &macros)
{
	const bool removesGroupContents =
		std::any_of(macros.begin(), macros.end(),
			    [](const std::shared_ptr<Macro> &macro) {
				    return macro->IsGroup() &&
					   macro->GroupSize() > 0;
			    });

	if (macros.size() == 1) {
		const QString warning = obs_module_text(
			removesGroupContents
				? "AdvSceneSwitcher.macroTab.removeGroupPopup.text"
				: "AdvSceneSwitcher.macroTab.removeSingleMacroPopup.text");
		return warning.arg(
			QString::fromStdString(macros.front()->Name()));
	}

	const QString warning = obs_module_text(
		removesGroupContents
			? "AdvSceneSwitcher.macroTab.removeMultipleMacrosAndGroupContentsPopup.text"
			: "AdvSceneSwitcher.macroTab.removeMultipleMacrosPopup.text");
	return warning.arg(macros.size());
}

void AdvSceneSwitcher::RemoveSelectedMacros()
{
	auto macros = GetOutermostMacros(GetSelectedMacros());
	if (macros.empty()) {
		return;
	}

	if (!DisplayMessage(getRemoveWarning(macros), true)) {
		return;
	}

	for (auto &macro : macros) {
		RemoveMacro(macro);
	}
}

void AdvSceneSwitcher::RenameMacro(std::shared_ptr<Macro> &macro,
				   const QString &name)
{
	const std::string oldName = macro->Name();
	const std::string newName = name.toStdString();
	{
		auto lock = LockContext();
		macro->SetName(newName);
	}

	RegisterMacroRenameUndoRedo(oldName, newName);
	MacroSignalManager::Instance()->Rename(QString::fromStdString(oldName),
					       name);
}

void AdvSceneSwitcher::on_macroRemove_clicked()
{
	RemoveSelectedMacros();
}

void AdvSceneSwitcher::on_macroUp_clicked() const
{
	auto macro = GetSelectedMacro();
	if (!macro) {
		return;
	}
	ui->macros->Up(macro);
}

void AdvSceneSwitcher::on_macroDown_clicked() const
{
	auto macro = GetSelectedMacro();
	if (!macro) {
		return;
	}
	ui->macros->Down(macro);
}

void AdvSceneSwitcher::RenameSelectedMacro()
{
	auto macro = GetSelectedMacro();
	if (!macro) {
		return;
	}

	std::string oldName = macro->Name();
	std::string name;
	if (!askForMacroName(this,
			     obs_module_text("AdvSceneSwitcher.windowTitle"),
			     obs_module_text("AdvSceneSwitcher.item.newName"),
			     name, QString::fromStdString(oldName), oldName)) {
		return;
	}

	if (name == oldName) {
		return;
	}

	RenameMacro(macro, QString::fromStdString(name));

	const QSignalBlocker b(ui->macroName);
	ui->macroName->setText(QString::fromStdString(name));
}

void AdvSceneSwitcher::ExportMacros() const
{
	const auto macros = GetMacrosWithGroupContents(GetSelectedMacros());

	OBSDataAutoRelease data = obs_data_create();
	OBSDataArrayAutoRelease macroArray = obs_data_array_create();
	for (const auto &macro : macros) {
		OBSDataAutoRelease obj = obs_data_create();
		macro->Save(obj);
		obs_data_array_push_back(macroArray, obj);
	}
	obs_data_set_array(data, "macros", macroArray);
	obs_data_set_string(data, "version", g_GIT_TAG);

	MacroExportImportDialog::ExportMacros(data, macros);
}

bool AdvSceneSwitcher::ResolveMacroImportNameConflict(
	std::shared_ptr<Macro> &macro)
{
	QString errorMesg = obs_module_text(
		"AdvSceneSwitcher.macroTab.import.nameConflict");
	errorMesg = errorMesg.arg(QString::fromStdString(macro->Name()),
				  QString::fromStdString(macro->Name()));
	bool continueResolve = DisplayMessage(errorMesg, true);
	if (!continueResolve) {
		return false;
	}

	QString format = QString::fromStdString(macro->Name()) + " %1";
	int i = 2;

	QString placeHolderText = format.arg(i);
	while ((macroNameExists(placeHolderText.toUtf8().constData()))) {
		placeHolderText = format.arg(++i);
	}

	std::string newName;
	if (!askForMacroName(
		    this,
		    obs_module_text(
			    macro->IsGroup()
				    ? "AdvSceneSwitcher.macroTab.addGroup"
				    : "AdvSceneSwitcher.macroTab.add"),
		    obs_module_text("AdvSceneSwitcher.macroTab.name"), newName,
		    placeHolderText)) {
		return false;
	}

	macro->SetName(newName);
	return true;
}

void AdvSceneSwitcher::ImportMacros()
{
	QString json;
	if (!MacroExportImportDialog::ImportMacros(json)) {
		return;
	}
	OBSDataAutoRelease data =
		obs_data_create_from_json(json.toStdString().c_str());
	if (!data) {
		return;
	}

	auto version = obs_data_get_string(data, "version");
	if (strcmp(version, g_GIT_TAG) != 0) {
		blog(LOG_WARNING,
		     "importing macros from non matching plugin version \"%s\"",
		     version);
	}

	OBSDataArrayAutoRelease array = obs_data_get_array(data, "macros");

	std::unique_lock<std::mutex> lock(*GetMutex());
	const auto importedMacros = LoadImportedMacros(
		array, [this, &lock](const std::shared_ptr<Macro> &macro) {
			if (!macroNameExists(macro->Name())) {
				return true;
			}
			lock.unlock();
			auto renamedMacro = macro;
			const bool resolved =
				ResolveMacroImportNameConflict(renamedMacro);
			lock.lock();
			return resolved;
		});

	RegisterMacrosImportUndoRedo(importedMacros);
	lock.unlock();

	ui->macros->Reset(GetTopLevelMacros(),
			  GetGlobalMacroSettings()._highlightExecuted);
	disableAddButtonHighlight();
	clearSearchIfMacrosAreHidden(ui->macroSearchText, ui->macros,
				     importedMacros);
}

void AdvSceneSwitcher::on_macroName_editingFinished()
{
	auto macro = GetSelectedMacro();
	if (!macro) {
		return;
	}

	QString newName = ui->macroName->text();
	QString oldName = QString::fromStdString(macro->Name());

	if (newName.isEmpty() || newName == oldName ||
	    !newMacroNameIsValid(newName.toStdString())) {
		ui->macroName->setText(oldName);
		return;
	}
	RenameMacro(macro, newName);
}

void AdvSceneSwitcher::on_runMacroInParallel_stateChanged(int value) const
{
	auto macro = GetSelectedMacro();
	if (!macro) {
		return;
	}
	auto lock = LockContext();
	macro->SetRunInParallel(value);
}

void AdvSceneSwitcher::on_actionTriggerMode_currentIndexChanged(int index) const
{
	auto macro = GetSelectedMacro();
	if (!macro) {
		return;
	}

	auto lock = LockContext();
	const auto mode = static_cast<Macro::ActionTriggerMode>(
		ui->actionTriggerMode->itemData(index).toInt());
	macro->SetActionTriggerMode(mode);
}

void AdvSceneSwitcher::SetMacroEditAreaDisabled(bool disable) const
{
	ui->macroName->setDisabled(disable);
	ui->runMacro->setDisabled(disable);
	ui->runMacroInParallel->setDisabled(disable);
	ui->actionTriggerMode->setDisabled(disable);
	ui->macroEdit->SetControlsDisabled(disable);
}

std::shared_ptr<Macro> AdvSceneSwitcher::GetSelectedMacro() const
{
	return ui->macros->GetCurrentMacro();
}

std::vector<std::shared_ptr<Macro>> AdvSceneSwitcher::GetSelectedMacros() const
{
	return ui->macros->GetCurrentMacros();
}

void AdvSceneSwitcher::MacroSelectionChanged()
{
	if (loading) {
		return;
	}

	auto macro = GetSelectedMacro();
	if (!macro) {
		ui->macroName->clear();
		SetMacroEditAreaDisabled(true);
		ui->macroEdit->SetMacro(macro);
		return;
	}

	{
		const QSignalBlocker b1(ui->macroName);
		const QSignalBlocker b2(ui->runMacroInParallel);
		const QSignalBlocker b3(ui->actionTriggerMode);
		ui->macroName->setText(macro->Name().c_str());
		ui->runMacroInParallel->setChecked(macro->RunInParallel());
		ui->actionTriggerMode->setCurrentIndex(
			ui->actionTriggerMode->findData(static_cast<int>(
				macro->GetActionTriggerMode())));
	}

	macro->ResetUIHelpers();
	ui->macroEdit->SetMacro(macro);
	SetMacroEditAreaDisabled(false);

	if (macro->IsGroup()) {
		SetMacroEditAreaDisabled(true);
		ui->macroName->setEnabled(true);
		return;
	}

	if (GetGlobalMacroSettings()._saveSettingsOnMacroChange) {
		obs_frontend_save();
	}
}

void AdvSceneSwitcher::HighlightOnChange() const
{
	if (!GetGlobalMacroSettings()._highlightActions &&
	    !GetGlobalMacroSettings()._highlightExecuted) {
		return;
	}

	auto macro = GetSelectedMacro();
	if (!macro) {
		return;
	}

	if (macro->Paused()) {
		return;
	}

	if (macro->ActionTriggerModePreventedActionsSince(
		    lastOnChangeHighlightCheckTime)) {
		HighlightWidget(ui->actionTriggerMode, Qt::yellow,
				Qt::transparent, true);
	}

	lastOnChangeHighlightCheckTime =
		std::chrono::high_resolution_clock::now();
}

void AdvSceneSwitcher::on_macroSettings_clicked()
{
	GlobalMacroSettings prop = GetGlobalMacroSettings();
	bool accepted = MacroSettingsDialog::AskForSettings(
		this, prop, GetSelectedMacro().get());
	if (!accepted) {
		return;
	}

	GetGlobalMacroSettings() = prop;
	MacroSignalManager::Instance()->HighlightChanged(
		prop._highlightExecuted);

	// Reset highlights to avoid all macro segments being highlighted, which
	// would have been highlighted at least once since the moment the
	// highlighting was disabled
	if (prop._highlightConditions) {
		ui->macroEdit->ResetConditionHighlights();
	}
	if (prop._highlightActions) {
		ui->macroEdit->ResetActionHighlights();
	}

	SetCheckIntervalTooLowVisibility();
}

static bool shouldRestoreSplitter(const QList<int> &pos)
{
	if (pos.size() == 0) {
		return false;
	}

	for (int i = 0; i < pos.size(); ++i) {
		if (pos[i] == 0) {
			return false;
		}
	}
	return true;
}

static QToolBar *
setupToolBar(const std::initializer_list<std::initializer_list<QWidget *>>
		     &widgetGroups)
{
	auto toolbar = new QToolBar();
	toolbar->setIconSize({16, 16});

	QAction *lastSeparator = nullptr;

	for (const auto &widgetGroup : widgetGroups) {
		for (const auto &widget : widgetGroup) {
			if (!widget) {
				continue;
			}
			toolbar->addWidget(widget);
		}
		lastSeparator = toolbar->addSeparator();
	}

	if (lastSeparator) {
		toolbar->removeAction(lastSeparator);
	}

	// Prevent "extension" button from showing up
	toolbar->setSizePolicy(QSizePolicy::MinimumExpanding,
			       QSizePolicy::Preferred);
	return toolbar;
}

void AdvSceneSwitcher::SetupMacroTab()
{
	ui->macros->installEventFilter(this);

	auto &macros = GetTopLevelMacros();

	if (macros.size() == 0 && !switcher->disableHints) {
		addPulse = HighlightWidget(ui->macroAdd, QColor(Qt::green));
	}

	auto macroControls = setupToolBar({{ui->macroAdd, ui->macroRemove},
					   {ui->macroUp, ui->macroDown}});
	ui->macroControlLayout->addWidget(macroControls);

	ui->macros->Reset(macros, GetGlobalMacroSettings()._highlightExecuted);
	connect(ui->macros, SIGNAL(MacroSelectionChanged()), this,
		SLOT(MacroSelectionChanged()));
	ui->runMacro->SetMacroTree(ui->macros);

	ui->macros->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(ui->macros, &QWidget::customContextMenuRequested, this,
		&AdvSceneSwitcher::ShowMacroContextMenu);

	SetMacroEditAreaDisabled(true);
	ui->macroPriorityWarning->setVisible(
		switcher->functionNamesByPriority[0] != macro_func);

	lastOnChangeHighlightCheckTime =
		std::chrono::high_resolution_clock::now();
	onChangeHighlightTimer.setInterval(1500);
	connect(&onChangeHighlightTimer, SIGNAL(timeout()), this,
		SLOT(HighlightOnChange()));
	onChangeHighlightTimer.start();

	SetupMacroSearchWidgets(ui->macroSearchLayout, ui->macroSearchText,
				ui->macroSearchClear, ui->macroSearchType,
				ui->macroSearchRegex,
				ui->macroSearchShowSettings,
				[this]() { ui->macros->RefreshFilter(); });
	connect(ui->macros, &MacroTree::MacrosChanged, this,
		&ShowMacroSearchIfNeeded);
	auto searchShortcut = new QShortcut(QKeySequence("Ctrl+F"),
					    ui->macroListMacroEditSplitter);
	searchShortcut->setContext(Qt::WidgetWithChildrenShortcut);
	connect(searchShortcut, &QShortcut::activated, this, [this]() {
		if (!ui->macroSearchText->isVisible()) {
			return;
		}
		ui->macroSearchText->setFocus(Qt::ShortcutFocusReason);
		ui->macroSearchText->selectAll();
	});

	static const std::vector<
		std::pair<Macro::ActionTriggerMode, const char *>>
		actionTriggerModes = {
			{Macro::ActionTriggerMode::ALWAYS,
			 "AdvSceneSwitcher.macroTab.actionTriggerMode.always"},
			{Macro::ActionTriggerMode::MACRO_RESULT_CHANGED,
			 "AdvSceneSwitcher.macroTab.actionTriggerMode.onOverallChange"},
			{Macro::ActionTriggerMode::ANY_CONDITION_CHANGED,
			 "AdvSceneSwitcher.macroTab.actionTriggerMode.onAnyConditionChange"},
			{Macro::ActionTriggerMode::ANY_CONDITION_TRIGGERED,
			 "AdvSceneSwitcher.macroTab.actionTriggerMode.onAnyConditionTriggered"},
		};

	for (const auto &[mode, name] : actionTriggerModes) {
		ui->actionTriggerMode->addItem(obs_module_text(name),
					       static_cast<int>(mode));
	}

	ui->macroListBox->setSizePolicy(QSizePolicy::Ignored,
					QSizePolicy::Preferred);
	ui->macroListBox->setMinimumWidth(0);
	ui->macroEditGroup->setSizePolicy(QSizePolicy::Ignored,
					  QSizePolicy::Preferred);
	ui->macroEditGroup->setMinimumWidth(0);

	if (shouldRestoreSplitter(
		    switcher->macroListMacroEditSplitterPosition)) {
		ui->macroListMacroEditSplitter->setSizes(
			switcher->macroListMacroEditSplitterPosition);
	} else {
		QTimer::singleShot(0, this, [this]() {
			const auto totalWidth =
				ui->macroListMacroEditSplitter->width();
			ui->macroListMacroEditSplitter->setSizes(
				{totalWidth / 5, totalWidth * 4 / 5});
		});
	}
}

void AdvSceneSwitcher::ShowMacroContextMenu(const QPoint &pos)
{
	QPoint globalPos = ui->macros->mapToGlobal(pos);
	QMenu menu;

	auto add = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.contextMenuAdd"),
		this, &AdvSceneSwitcher::on_macroAdd_clicked);
	add->setShortcut(QKeySequence("Ctrl+N"));

	auto copy = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.copy"), this,
		&AdvSceneSwitcher::CopyMacro);
	copy->setShortcut(QKeySequence("Ctrl+D"));
	copy->setEnabled(!ui->macros->SelectionEmpty() &&
			 !ui->macros->GroupsSelected());
	menu.addSeparator();

	auto rename = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.rename"), this,
		&AdvSceneSwitcher::RenameSelectedMacro);
	rename->setShortcut(QKeySequence("F2"));
	rename->setEnabled(ui->macros->SingleItemSelected());

	auto remove = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.remove"), this,
		&AdvSceneSwitcher::on_macroRemove_clicked);
	remove->setShortcut(QKeySequence("Del"));
	remove->setDisabled(ui->macros->SelectionEmpty());
	menu.addSeparator();

	auto pause = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.pause"), this,
		&AdvSceneSwitcher::PauseSelectedMacros);
	pause->setDisabled(ui->macros->SelectionEmpty());

	auto unpause = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.unpause"), this,
		&AdvSceneSwitcher::UnpauseSelectedMacros);
	unpause->setDisabled(ui->macros->SelectionEmpty());
	menu.addSeparator();

	auto group = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.group"), ui->macros,
		&MacroTree::GroupSelectedItems);
	group->setShortcut(QKeySequence("Ctrl+G"));
	group->setEnabled(ui->macros->CanGroupSelection());

	auto ungroup = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.ungroup"),
		ui->macros, &MacroTree::UngroupSelectedGroups);
	ungroup->setShortcut(QKeySequence("Ctrl+Shift+G"));
	ungroup->setEnabled(ui->macros->GroupsSelected());

	auto moveOutOfGroup = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.moveOutOfGroup"),
		ui->macros, &MacroTree::MoveSelectionOutOfGroup);
	moveOutOfGroup->setShortcut(QKeySequence("Alt+Left"));
	moveOutOfGroup->setEnabled(ui->macros->CanMoveSelectionOutOfGroup());

	auto expandAll = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.expandAllGroups"),
		ui->macros, &MacroTree::ExpandAll);
	expandAll->setEnabled(ui->macros->GroupsExist());

	auto collapseAll = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.collapseAllGroups"),
		ui->macros, &MacroTree::CollapseAll);
	collapseAll->setEnabled(ui->macros->GroupsExist());
	menu.addSeparator();

	auto exportAction = menu.addAction(
		obs_module_text("AdvSceneSwitcher.macroTab.export"), this,
		&AdvSceneSwitcher::ExportMacros);
	exportAction->setDisabled(ui->macros->SelectionEmpty());
	menu.addAction(obs_module_text("AdvSceneSwitcher.macroTab.import"),
		       this, &AdvSceneSwitcher::ImportMacros);

	menu.exec(globalPos);
}

void AdvSceneSwitcher::CopyMacro()
{
	// Unlike the selection itself the result is sorted by tree position
	const auto macros = GetOutermostMacros(GetSelectedMacros());
	if (macros.empty()) {
		return;
	}

	std::vector<std::shared_ptr<Macro>> copies;
	{
		// Avoid setting up the macro edit area for every single copy
		const QSignalBlocker blocker(ui->macros);
		for (const auto &macro : macros) {
			const auto name = getMacroCopyName(macro->Name());
			auto newMacro = std::make_shared<Macro>(
				name, GetGlobalMacroSettings());

			OBSDataAutoRelease data = obs_data_create();
			macro->Save(data, true);
			newMacro->Load(data);
			newMacro->PostLoad();
			newMacro->SetName(name);
			RunAndClearPostLoadSteps();
			Macro::PrepareMoveToGroup(macro->Parent(), newMacro);

			ui->macros->Add(newMacro, macro);
			MacroSignalManager::Instance()->Add(
				QString::fromStdString(name));
			RegisterMacroAddUndoRedo(name);
			copies.emplace_back(newMacro);
		}
	}

	ShowMacroSearchIfNeeded();
	disableAddButtonHighlight();
	ui->macros->Select(copies);
	clearSearchIfMacrosAreHidden(ui->macroSearchText, ui->macros, copies);
}

void AdvSceneSwitcher::PauseSelectedMacros()
{
	auto selectedMacros = GetSelectedMacros();
	if (selectedMacros.empty()) {
		return;
	}

	auto lock = LockContext();
	for (const auto &macro : selectedMacros) {
		if (macro->IsGroup()) {
			for (const auto &subitem :
			     GetGroupMacroEntries(macro.get())) {
				subitem->SetPaused(true);
			}
		} else {
			macro->SetPaused(true);
		}
	}
	ui->macros->UpdateRunningStates();
}

void AdvSceneSwitcher::TogglePauseOfSelectedMacros()
{
	const auto macros = GetMacrosWithGroupContents(GetSelectedMacros());
	const bool anyRunning =
		std::any_of(macros.begin(), macros.end(),
			    [](const std::shared_ptr<Macro> &macro) {
				    return !macro->IsGroup() &&
					   !macro->Paused();
			    });
	if (anyRunning) {
		PauseSelectedMacros();
	} else {
		UnpauseSelectedMacros();
	}
}

void AdvSceneSwitcher::UnpauseSelectedMacros()
{
	auto selectedMacros = GetSelectedMacros();
	if (selectedMacros.empty()) {
		return;
	}

	auto lock = LockContext();
	for (const auto &macro : selectedMacros) {
		if (macro->IsGroup()) {
			for (const auto &subitem :
			     GetGroupMacroEntries(macro.get())) {
				subitem->SetPaused(false);
			}
		} else {
			macro->SetPaused(false);
		}
	}
	ui->macros->UpdateRunningStates();
}

} // namespace advss
