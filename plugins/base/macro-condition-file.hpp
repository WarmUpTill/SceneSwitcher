#pragma once
#include "macro-condition-edit.hpp"
#include "file-selection.hpp"
#include "variable-text-edit.hpp"
#include "regex-config.hpp"
#include "variable-spinbox.hpp"

#include <QWidget>
#include <QComboBox>
#include <QDateTime>

namespace advss {

class MacroConditionFile : public MacroCondition {
public:
	MacroConditionFile(Macro *m) : MacroCondition(m, true) {}
	bool CheckCondition();
	bool Save(obs_data_t *obj) const;
	bool Load(obs_data_t *obj);
	std::string GetShortDesc() const;
	std::string GetId() const { return id; };
	static std::shared_ptr<MacroCondition> Create(Macro *m)
	{
		return std::make_shared<MacroConditionFile>(m);
	}

	enum class Condition {
		MATCH,
		CONTENT_CHANGE,
		DATE_CHANGE,
		EXISTS,
		IS_FILE,
		IS_FOLDER,
		SIZE,
	};
	enum class SizeComparison {
		ABOVE,
		EQUALS,
		BELOW,
	};
	enum class SizeUnit {
		B,
		KB,
		MB,
		GB,
	};
	void SetCondition(Condition condition);
	Condition GetCondition() const { return _condition; }

	StringVariable _file = obs_module_text("AdvSceneSwitcher.enterPath");
	StringVariable _text = obs_module_text("AdvSceneSwitcher.enterText");
	RegexConfig _regex;
	DoubleVariable _size = 0.0;
	SizeComparison _sizeComparison = SizeComparison::ABOVE;
	SizeUnit _sizeUnit = SizeUnit::MB;

private:
	bool MatchFileContent(QString &filedata);
	bool CheckFileContent();
	bool CheckChangeContent();
	bool CheckChangeDate();
	bool CheckFileSize();
	void SetupTempVars();

	Condition _condition = Condition::MATCH;
	QDateTime _lastMod;
	size_t _lastHash = 0;
	bool _firstContentCheck = true;
	std::string _lastFile;
	std::string _basename;
	std::string _basenameComplete;
	std::string _suffix;
	std::string _suffixComplete;
	std::string _filename;
	std::string _absoluteFilePath;
	std::string _absolutePath;
	bool _isAbsolutePath = false;
	static bool _registered;
	static const std::string id;
};

class MacroConditionFileEdit : public QWidget {
	Q_OBJECT

public:
	MacroConditionFileEdit(
		QWidget *parent,
		std::shared_ptr<MacroConditionFile> cond = nullptr);
	void UpdateEntryData();
	static QWidget *Create(QWidget *parent,
			       std::shared_ptr<MacroCondition> cond)
	{
		return new MacroConditionFileEdit(
			parent,
			std::dynamic_pointer_cast<MacroConditionFile>(cond));
	}

private slots:
	void ConditionChanged(int index);
	void PathChanged(const QString &text);
	void MatchTextChanged();
	void RegexChanged(const RegexConfig &);
	void SizeChanged(const NumberVariable<double> &);
	void SizeComparisonChanged(int index);
	void SizeUnitChanged(int index);
signals:
	void HeaderInfoChanged(const QString &);

private:
	void SetWidgetVisibility();

	QComboBox *_conditions;
	FileSelection *_filePath;
	VariableTextEdit *_matchText;
	RegexConfigWidget *_regex;
	QComboBox *_sizeComparison;
	VariableDoubleSpinBox *_size;
	QComboBox *_sizeUnit;
	QHBoxLayout *_layout;
	std::shared_ptr<MacroConditionFile> _entryData;

	bool _loading = true;
};

} // namespace advss
