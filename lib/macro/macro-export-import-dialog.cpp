#include "macro-export-import-dialog.hpp"
#include "json-helpers.hpp"
#include "macro-export-extensions.hpp"
#include "macro-import-prompts-dialog.hpp"
#include "obs-module-helper.hpp"
#include "path-helpers.hpp"
#include "section.hpp"
#include "ui-helpers.hpp"

#include <obs.hpp>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QScrollArea>
#include <QSplitter>
#include <algorithm>
#include <numeric>

namespace advss {

static bool usePlainText = false;

// ---------------------------------------------------------------------------
// Compress / decompress helpers
// ---------------------------------------------------------------------------

static QString compressMacroString(const QString &input)
{
	QByteArray inputData = input.toUtf8();
	auto compressedData = qCompress(inputData);
	QByteArray encodedData = compressedData.toBase64();
	return QString::fromUtf8(encodedData);
}

static QString decompressMacroString(const QString &input)
{
	QByteArray encodedData = input.toUtf8();
	QByteArray compressedData = QByteArray::fromBase64(encodedData);
	auto outputData = qUncompress(compressedData);
	return QString::fromUtf8(outputData);
}

static bool isValidData(const QString &json)
{
	OBSDataAutoRelease data =
		obs_data_create_from_json(json.toStdString().c_str());
	return !!data;
}

static QString getImportJson(const QString &input)
{
	const auto json = decompressMacroString(input);
	return isValidData(json) ? json : input;
}

static bool runImportPrompts(obs_data_t *data)
{
	auto prompts = LoadImportPrompts(data);
	if (prompts.empty()) {
		return true;
	}

	MacroImportPromptsDialog dialog(nullptr, prompts);
	if (dialog.exec() != QDialog::Accepted) {
		return false;
	}

	auto replacements = dialog.GetReplacements();
	if (replacements.empty()) {
		return true;
	}

	auto macrosJson =
		GetJsonField(obs_data_get_json(data), "macros").value_or("[]");
	for (auto &[placeholder, value] : replacements) {
		macrosJson =
			ReplaceJsonStringValue(macrosJson, placeholder, value);
	}

	std::string wrapped = "{\"macros\":" + macrosJson + "}";
	OBSDataAutoRelease wrapper = obs_data_create_from_json(wrapped.c_str());
	if (!wrapper) {
		return true;
	}
	OBSDataArrayAutoRelease macros = obs_data_get_array(wrapper, "macros");
	obs_data_set_array(data, "macros", macros);
	return true;
}

// ---------------------------------------------------------------------------
// Extension section
// ---------------------------------------------------------------------------

class ContentSizedScrollArea : public QScrollArea {
public:
	using QScrollArea::QScrollArea;

	// Skip scrollbars and so on to avoid gap in layout
	QSize minimumSizeHint() const override
	{
		auto hint = QScrollArea::minimumSizeHint();
		if (widget()) {
			hint.setHeight(std::min(hint.height(),
						widget()->sizeHint().height()));
		}
		return hint;
	}
};

static QList<QPair<QString, QString>>
getSortedExportItems(const MacroExportExtension &ext)
{
	auto items = ext.getExportItems();
	std::sort(items.begin(), items.end(),
		  [](const QPair<QString, QString> &a,
		     const QPair<QString, QString> &b) {
			  return QString::localeAwareCompare(a.second,
							     b.second) < 0;
		  });
	return items;
}

static QString getItemLabel(const QString &displayName, bool isDefault)
{
	if (!isDefault) {
		return displayName;
	}

	return displayName + " " +
	       obs_module_text("AdvSceneSwitcher.macroTab.export.used");
}

static void
syncMainCheckState(QCheckBox *mainCheck,
		   const QList<QPair<QString, QCheckBox *>> &itemChecks)
{
	const auto checkedCount =
		std::count_if(itemChecks.begin(), itemChecks.end(),
			      [](const QPair<QString, QCheckBox *> &item) {
				      return item.second->isChecked();
			      });

	const QSignalBlocker blocker(mainCheck);
	if (checkedCount == 0) {
		mainCheck->setCheckState(Qt::Unchecked);
	} else if (checkedCount == itemChecks.size()) {
		mainCheck->setCheckState(Qt::Checked);
	} else {
		mainCheck->setCheckState(Qt::PartiallyChecked);
	}
	mainCheck->setTristate(false);
}

void MacroExportImportDialog::AddExtensionCheckBox(
	const MacroExportExtension &ext, int extIdx, QWidget *parent,
	QLayout *layout)
{
	ExtensionUI ui;
	ui.mainCheck =
		new QCheckBox(obs_module_text(ext.displayNameKey), parent);
	connect(ui.mainCheck, &QCheckBox::stateChanged, this,
		&MacroExportImportDialog::UpdateExportString);
	layout->addWidget(ui.mainCheck);

	_extensionUIs.append(std::move(ui));
	_extensionOrder.push_back(extIdx);
}

void MacroExportImportDialog::AddExtensionSection(
	const MacroExportExtension &ext, int extIdx, QWidget *parent,
	QLayout *layout)
{
	const auto items = getSortedExportItems(ext);
	if (items.isEmpty()) {
		return;
	}

	ExtensionUI ui;
	ui.mainCheck = new QCheckBox(obs_module_text(ext.displayNameKey));

	auto itemsWidget = new QWidget();
	auto itemsLayout = new QVBoxLayout(itemsWidget);
	itemsLayout->setContentsMargins(4, 2, 4, 2);
	itemsLayout->setSpacing(2);

	const int uiIdx = _extensionUIs.size();
	const auto defaultIds = ext.getDefaultSelectedIds
					? ext.getDefaultSelectedIds(_macros)
					: QStringList();
	for (const auto &[id, displayName] : items) {
		const bool isDefault = defaultIds.contains(id);
		auto checkBox = new QCheckBox(
			getItemLabel(displayName, isDefault), itemsWidget);
		checkBox->setChecked(isDefault);
		connect(checkBox, &QCheckBox::stateChanged, this,
			[this, uiIdx]() { ExtensionItemChanged(uiIdx); });
		itemsLayout->addWidget(checkBox);
		ui.itemChecks.append({id, checkBox});
	}
	syncMainCheckState(ui.mainCheck, ui.itemChecks);

	connect(ui.mainCheck, &QCheckBox::stateChanged, this,
		[this, uiIdx](int state) {
			SetExtensionItemsChecked(uiIdx, state);
		});

	auto section = new Section(200, parent);
	section->AddHeaderWidget(ui.mainCheck);
	section->SetContent(itemsWidget, true);
	connect(section, &Section::AnimationFinished, this,
		&MacroExportImportDialog::FitExtensionSection);
	layout->addWidget(section);

	_extensionUIs.append(std::move(ui));
	_extensionOrder.push_back(extIdx);
}

void MacroExportImportDialog::SetExtensionItemsChecked(int uiIdx, int state)
{
	if (state == Qt::PartiallyChecked || uiIdx >= _extensionUIs.size()) {
		return;
	}

	const bool checked = state == Qt::Checked;
	for (auto &[id, checkBox] : _extensionUIs[uiIdx].itemChecks) {
		QSignalBlocker blocker(checkBox);
		checkBox->setChecked(checked);
	}
	UpdateExportString();
}

void MacroExportImportDialog::ExtensionItemChanged(int uiIdx)
{
	if (uiIdx >= _extensionUIs.size()) {
		return;
	}

	const auto &ui = _extensionUIs[uiIdx];
	syncMainCheckState(ui.mainCheck, ui.itemChecks);
	UpdateExportString();
}

QWidget *MacroExportImportDialog::BuildExtensionWidget()
{
	auto wrapper = new QWidget(this);
	auto wrapperLayout = new QVBoxLayout(wrapper);
	wrapperLayout->setContentsMargins(0, 0, 0, 0);
	wrapperLayout->setSpacing(4);

	wrapperLayout->addWidget(new QLabel(obs_module_text(
		"AdvSceneSwitcher.macroTab.export.additionalContent")));

	auto outerContent = new QWidget();
	auto outerLayout = new QVBoxLayout(outerContent);
	outerLayout->setContentsMargins(4, 4, 4, 4);
	outerLayout->setSpacing(4);

	const auto &extensions = GetMacroExportExtensions();

	std::vector<int> order(extensions.size());
	std::iota(order.begin(), order.end(), 0);
	std::sort(order.begin(), order.end(), [&](int a, int b) {
		return QString::localeAwareCompare(
			       obs_module_text(extensions[a].displayNameKey),
			       obs_module_text(extensions[b].displayNameKey)) <
		       0;
	});

	for (int extIdx : order) {
		const auto &ext = extensions[extIdx];
		if (ext.getExportItems) {
			AddExtensionSection(ext, extIdx, outerContent,
					    outerLayout);
		} else {
			AddExtensionCheckBox(ext, extIdx, outerContent,
					     outerLayout);
		}
	}

	outerLayout->addStretch();

	auto scrollArea = new ContentSizedScrollArea(wrapper);
	_extensionScrollArea = scrollArea;
	scrollArea->setWidget(outerContent);
	scrollArea->setWidgetResizable(true);
	scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scrollArea->setFrameShape(QFrame::NoFrame);
	wrapperLayout->addWidget(scrollArea);

	auto promptsLayout = new QHBoxLayout();
	promptsLayout->addWidget(_editImportPrompts);
	promptsLayout->addStretch();
	wrapperLayout->addLayout(promptsLayout);

	return wrapper;
}

// ---------------------------------------------------------------------------
// Constructor
// ---------------------------------------------------------------------------

static QPushButton *createCopyButton(QPlainTextEdit *textEdit)
{
	const QString toolTip = obs_module_text(
		"AdvSceneSwitcher.macroTab.export.copyToClipboard");
	const auto iconPath = GetDataFilePath("res/images/" +
					      GetThemeTypeName() + "Copy.svg");

	auto button = new QPushButton();
	button->setMaximumWidth(22);
	button->setToolTip(toolTip);
	button->setAccessibleName(toolTip);
	SetButtonIcon(button, iconPath.c_str());
	QWidget::connect(button, &QPushButton::clicked, textEdit, [textEdit]() {
		textEdit->selectAll();
		QGuiApplication::clipboard()->setText(textEdit->toPlainText());
	});
	return button;
}

MacroExportImportDialog::MacroExportImportDialog(
	Type type, const QString &baseJson,
	const std::vector<std::shared_ptr<Macro>> &macros)
	: QDialog(nullptr),
	  _baseJson(baseJson),
	  _macros(macros),
	  _importExportString(new QPlainTextEdit(this)),
	  _importError(new QLabel(
		  obs_module_text("AdvSceneSwitcher.macroTab.import.invalid"),
		  this)),
	  _usePlainText(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.macroTab.export.usePlainText"))),
	  _editImportPrompts(new QPushButton(obs_module_text(
		  "AdvSceneSwitcher.macroTab.export.importPrompts.edit")))
{
	if (type == Type::EXPORT_MACRO) {
		OBSDataAutoRelease data = obs_data_create_from_json(
			_baseJson.toStdString().c_str());
		if (data) {
			_promptsState.Load(data);
		}
	}

	_importExportString->setReadOnly(type == Type::EXPORT_MACRO);
	connect(_importExportString, &QPlainTextEdit::textChanged, _importError,
		&QWidget::hide);

	_importError->setProperty("class", "text-danger");
	_importError->hide();

	auto label = new QLabel(obs_module_text(
		type == Type::EXPORT_MACRO
			? "AdvSceneSwitcher.macroTab.export.info"
			: "AdvSceneSwitcher.macroTab.import.info"));
	label->setWordWrap(true);

	QDialogButtonBox *buttons = nullptr;
	if (type == Type::EXPORT_MACRO) {
		buttons = new QDialogButtonBox(QDialogButtonBox::Ok);
	} else {
		buttons = new QDialogButtonBox(QDialogButtonBox::Ok |
					       QDialogButtonBox::Cancel);
	}
	if (type == Type::IMPORT_MACRO) {
		connect(buttons, &QDialogButtonBox::accepted, this,
			&MacroExportImportDialog::AcceptImport);
	} else {
		connect(buttons, &QDialogButtonBox::accepted, this,
			&QDialog::accept);
	}
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	buttons->setCenterButtons(true);

	_usePlainText->setChecked(usePlainText);
	_usePlainText->setVisible(type == Type::EXPORT_MACRO);
	connect(_usePlainText, &QCheckBox::stateChanged, this,
		&MacroExportImportDialog::UsePlainTextChanged);

	_editImportPrompts->setVisible(type == Type::EXPORT_MACRO);
	connect(_editImportPrompts, &QPushButton::clicked, this,
		&MacroExportImportDialog::EditImportPrompts);

	auto textOptionsLayout = new QHBoxLayout();
	textOptionsLayout->addWidget(_usePlainText);
	textOptionsLayout->addStretch();
	if (type == Type::EXPORT_MACRO) {
		textOptionsLayout->addWidget(
			createCopyButton(_importExportString));
	}

	auto layout = new QVBoxLayout(this);

	if (type == Type::EXPORT_MACRO && !GetMacroExportExtensions().empty()) {
		auto splitter = new QSplitter(Qt::Vertical, this);
		splitter->setChildrenCollapsible(false);
		_splitter = splitter;

		auto textWidget = new QWidget(splitter);
		auto textLayout = new QVBoxLayout(textWidget);
		textLayout->setContentsMargins(0, 0, 0, 0);
		textLayout->addWidget(label);
		textLayout->addWidget(_importExportString);
		textLayout->addLayout(textOptionsLayout);
		splitter->addWidget(textWidget);
		splitter->addWidget(BuildExtensionWidget());
		splitter->setStretchFactor(0, 1);
		splitter->setStretchFactor(1, 0);

		layout->addWidget(splitter);
	} else {
		layout->addWidget(label);
		layout->addWidget(_importExportString);
		layout->addWidget(_importError);
		layout->addLayout(textOptionsLayout);
		layout->addWidget(_editImportPrompts);
	}

	layout->addWidget(buttons);
	setLayout(layout);

	setWindowTitle(obs_module_text("AdvSceneSwitcher.windowTitle"));

	if (type == Type::EXPORT_MACRO) {
		RefreshExportText();
	}
}

// ---------------------------------------------------------------------------
// Export string helpers
// ---------------------------------------------------------------------------

QString MacroExportImportDialog::BuildExportJson() const
{
	OBSDataAutoRelease data =
		obs_data_create_from_json(_baseJson.toStdString().c_str());
	if (!data) {
		return _baseJson;
	}

	_promptsState.Apply(data);

	const auto &extensions = GetMacroExportExtensions();
	for (int i = 0; i < (int)_extensionUIs.size(); ++i) {
		const auto &ui = _extensionUIs[i];

		QStringList selectedIds;
		if (ui.itemChecks.isEmpty()) {
			if (!ui.mainCheck->isChecked()) {
				continue;
			}
		} else {
			for (const auto &[id, cb] : ui.itemChecks) {
				if (cb->isChecked()) {
					selectedIds << id;
				}
			}
			if (selectedIds.isEmpty()) {
				continue;
			}
		}

		extensions[_extensionOrder[i]].save(data, selectedIds);
	}

	const char *json = obs_data_get_json(data);
	return json ? QString::fromUtf8(json) : QString{};
}

void MacroExportImportDialog::RefreshExportText()
{
	const QString json = BuildExportJson();
	if (usePlainText) {
		_importExportString->setPlainText(json);
	} else {
		_importExportString->setPlainText(compressMacroString(json));
	}
}

void MacroExportImportDialog::UpdateExportString()
{
	RefreshExportText();
}

void MacroExportImportDialog::FitExtensionSection()
{
	if (!_splitter || !_extensionScrollArea ||
	    !_extensionScrollArea->widget()) {
		return;
	}

	const int delta = _extensionScrollArea->widget()->sizeHint().height() -
			  _extensionScrollArea->viewport()->height();
	if (delta == 0) {
		return;
	}

	auto sizes = _splitter->sizes();
	const int minTextHeight =
		_splitter->widget(0)->minimumSizeHint().height();
	const int change = std::min(delta, sizes[0] - minTextHeight);
	sizes[0] -= change;
	sizes[1] += change;
	_splitter->setSizes(sizes);
}

void MacroExportImportDialog::AcceptImport()
{
	if (!isValidData(getImportJson(_importExportString->toPlainText()))) {
		_importError->show();
		return;
	}
	accept();
}

void MacroExportImportDialog::EditImportPrompts()
{
	if (!MacroExportPromptsDialog::Edit(this, _promptsState)) {
		return;
	}
	RefreshExportText();
}

void MacroExportImportDialog::UsePlainTextChanged(int value)
{
	if (usePlainText == (!!value)) {
		return;
	}
	const auto current = _importExportString->toPlainText();
	if (usePlainText) {
		_importExportString->setPlainText(compressMacroString(current));
	} else {
		_importExportString->setPlainText(
			decompressMacroString(current));
	}
	usePlainText = value;
}

// ---------------------------------------------------------------------------
// Static entry points
// ---------------------------------------------------------------------------

void MacroExportImportDialog::ExportMacros(
	obs_data_t *macroData,
	const std::vector<std::shared_ptr<Macro>> &macros)
{
	const char *rawJson = obs_data_get_json(macroData);
	const QString baseJson = rawJson ? QString::fromUtf8(rawJson)
					 : QString{};

	MacroExportImportDialog dialog(Type::EXPORT_MACRO, baseJson, macros);
	dialog.adjustSize();
	dialog.updateGeometry();
	dialog.exec();
}

bool MacroExportImportDialog::ImportMacros(QString &json)
{
	MacroExportImportDialog dialog(Type::IMPORT_MACRO);
	if (dialog.exec() != QDialog::Accepted) {
		return false;
	}

	json = getImportJson(dialog._importExportString->toPlainText());
	OBSDataAutoRelease data =
		obs_data_create_from_json(json.toStdString().c_str());
	if (!data) {
		return false;
	}

	if (!runImportPrompts(data)) {
		return false;
	}
	json = QString::fromUtf8(obs_data_get_json(data));

	for (const auto &ext : GetMacroExportExtensions()) {
		ext.load(data, {});
	}

	return true;
}

} // namespace advss
