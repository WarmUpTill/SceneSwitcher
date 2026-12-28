#include "macro-condition-youtube.hpp"
#include "youtube-helpers.hpp"

#include <layout-helpers.hpp>
#include <macro-helpers.hpp>
#include <sync-helpers.hpp>

#include <cstdlib>
#include <QHBoxLayout>
#include <QVBoxLayout>

namespace advss {

const std::string MacroConditionYouTube::id = "youtube";

bool MacroConditionYouTube::_registered = MacroConditionFactory::Register(
	MacroConditionYouTube::id,
	{MacroConditionYouTube::Create, MacroConditionYouTubeEdit::Create,
	 "AdvSceneSwitcher.condition.youtube"});

const static std::map<MacroConditionYouTube::Condition, std::string>
	conditionTypes = {
		{MacroConditionYouTube::Condition::BROADCAST_STATUS,
		 "AdvSceneSwitcher.condition.youtube.type.broadcastStatus"},
		{MacroConditionYouTube::Condition::STREAM_HEALTH,
		 "AdvSceneSwitcher.condition.youtube.type.streamHealth"},
		{MacroConditionYouTube::Condition::VIEWER_COUNT,
		 "AdvSceneSwitcher.condition.youtube.type.viewerCount"},
		{MacroConditionYouTube::Condition::CHAT_MESSAGE,
		 "AdvSceneSwitcher.condition.youtube.type.chatMessage"},
};

const static std::map<MacroConditionYouTube::Compare, std::string>
	compareModes = {
		{MacroConditionYouTube::Compare::LESS,
		 "AdvSceneSwitcher.condition.youtube.compare.less"},
		{MacroConditionYouTube::Compare::EQUAL,
		 "AdvSceneSwitcher.condition.youtube.compare.equal"},
		{MacroConditionYouTube::Compare::MORE,
		 "AdvSceneSwitcher.condition.youtube.compare.more"},
};

// The values are the ones used by the YouTube Data API
const static std::vector<std::pair<std::string, std::string>>
	broadcastStatuses = {
		{"ready",
		 "AdvSceneSwitcher.condition.youtube.broadcastStatus.ready"},
		{"testing",
		 "AdvSceneSwitcher.condition.youtube.broadcastStatus.testing"},
		{"live",
		 "AdvSceneSwitcher.condition.youtube.broadcastStatus.live"},
		{"complete",
		 "AdvSceneSwitcher.condition.youtube.broadcastStatus.complete"},
};

const static std::vector<std::pair<std::string, std::string>> streamHealths = {
	{"good", "AdvSceneSwitcher.condition.youtube.streamHealth.good"},
	{"ok", "AdvSceneSwitcher.condition.youtube.streamHealth.ok"},
	{"bad", "AdvSceneSwitcher.condition.youtube.streamHealth.bad"},
	{"noData", "AdvSceneSwitcher.condition.youtube.streamHealth.noData"},
};

static std::string getStreamHealth(YouTubeConnection &connection,
				   const std::string &streamId)
{
	if (streamId.empty()) {
		return "";
	}

	const auto result = SendYouTubeRequest(
		connection, YouTubeRequestMethod::GET, "/liveStreams",
		{{"part", "status"}, {"id", streamId}}, "", true);
	OBSDataArrayAutoRelease items =
		obs_data_get_array(result.data, "items");
	OBSDataAutoRelease item = obs_data_array_item(items, 0);
	OBSDataAutoRelease status = obs_data_get_obj(item, "status");
	OBSDataAutoRelease healthStatus =
		obs_data_get_obj(status, "healthStatus");
	return obs_data_get_string(healthStatus, "status");
}

namespace {

struct VideoStatistics {
	std::string viewerCount;
	std::string likeCount;
	std::string viewCount;
	std::string actualStartTime;
};

} // namespace

static VideoStatistics getVideoStatistics(YouTubeConnection &connection,
					  const std::string &videoId)
{
	const auto result = SendYouTubeRequest(
		connection, YouTubeRequestMethod::GET, "/videos",
		{{"part", "liveStreamingDetails,statistics"}, {"id", videoId}},
		"", true);
	OBSDataArrayAutoRelease items =
		obs_data_get_array(result.data, "items");
	OBSDataAutoRelease item = obs_data_array_item(items, 0);
	OBSDataAutoRelease details =
		obs_data_get_obj(item, "liveStreamingDetails");
	OBSDataAutoRelease statistics = obs_data_get_obj(item, "statistics");

	// YouTube returns the counts as strings and omits them if they are
	// hidden or, for the viewer count, if the broadcast is not live
	return {obs_data_get_string(details, "concurrentViewers"),
		obs_data_get_string(statistics, "likeCount"),
		obs_data_get_string(statistics, "viewCount"),
		obs_data_get_string(details, "actualStartTime")};
}

static bool compareCount(MacroConditionYouTube::Compare compare,
			 const std::string &count, int value)
{
	if (count.empty()) {
		return false;
	}

	char *end = nullptr;
	const long long number = std::strtoll(count.c_str(), &end, 10);
	if (*end != '\0') {
		return false;
	}

	switch (compare) {
	case MacroConditionYouTube::Compare::LESS:
		return number < value;
	case MacroConditionYouTube::Compare::EQUAL:
		return number == value;
	case MacroConditionYouTube::Compare::MORE:
		return number > value;
	}
	return false;
}

bool MacroConditionYouTube::CheckCondition()
{
	auto connection = _connection.lock();
	if (!connection) {
		return false;
	}

	const auto condition = _condition;
	const auto broadcastSelection = _broadcast;
	std::optional<YouTubeBroadcastInfo> broadcast;
	{
		SuspendLock suspendLock(static_cast<MacroCondition &>(*this));
		broadcast = broadcastSelection.GetInfo(*connection, true);
	}

	if (!broadcast) {
		return false;
	}

	if (condition == Condition::CHAT_MESSAGE) {
		SetTempVarValue("id", broadcast->id);
		SetTempVarValue("title", broadcast->title);
		SetTempVarValue("broadcastStatus", broadcast->lifeCycleStatus);
		return CheckChatMessages(connection, broadcast->liveChatId);
	}

	std::string streamHealth;
	VideoStatistics statistics;
	{
		SuspendLock suspendLock(static_cast<MacroCondition &>(*this));
		if (condition == Condition::STREAM_HEALTH) {
			streamHealth = getStreamHealth(
				*connection, broadcast->boundStreamId);
		}
		if (condition == Condition::VIEWER_COUNT) {
			statistics =
				getVideoStatistics(*connection, broadcast->id);
		}
	}

	SetTempVarValue("id", broadcast->id);
	SetTempVarValue("title", broadcast->title);
	SetTempVarValue("broadcastStatus", broadcast->lifeCycleStatus);
	SetTempVarValue("streamHealth", streamHealth);
	SetTempVarValue("viewerCount", statistics.viewerCount);
	SetTempVarValue("likeCount", statistics.likeCount);
	SetTempVarValue("viewCount", statistics.viewCount);
	SetTempVarValue("actualStartTime", statistics.actualStartTime);

	switch (condition) {
	case Condition::BROADCAST_STATUS:
		return broadcast->lifeCycleStatus == _broadcastStatus;
	case Condition::STREAM_HEALTH:
		return streamHealth == _streamHealth;
	case Condition::VIEWER_COUNT:
		return compareCount(_compare, statistics.viewerCount,
				    _viewerCount);
	default:
		break;
	}
	return false;
}

static const char *boolToString(bool value)
{
	return value ? "true" : "false";
}

bool MacroConditionYouTube::CheckChatMessages(
	const std::shared_ptr<YouTubeConnection> &connection,
	const std::string &liveChatId)
{
	const bool macroWasPaused =
		MacroWasPausedSince(GetMacro(), _lastChatCheck);
	_lastChatCheck = std::chrono::high_resolution_clock::now();

	if (!_chatConnection ||
	    !_chatConnection->IsFor(*connection, liveChatId)) {
		auto oldChatConnection = std::move(_chatConnection);
		_chatBuffer.reset();
		{
			// Stopping the old stream can take a moment
			SuspendLock suspendLock(
				static_cast<MacroCondition &>(*this));
			oldChatConnection.reset();
		}
		_chatConnection = YouTubeChatConnection::GetChatConnection(
			connection, liveChatId);
		if (_chatConnection) {
			_chatBuffer = _chatConnection->RegisterForMessages();
		}
		return false;
	}

	_chatConnection->KeepAlive();
	if (macroWasPaused) {
		_chatBuffer->Clear();
	}

	while (const auto message = _chatBuffer->ConsumeMessage()) {
		if (message->type != "textMessageEvent") {
			continue;
		}

		const std::string pattern = _chatMessage;
		const bool matches =
			_chatMessageRegex.Enabled()
				? _chatMessageRegex.Matches(message->message,
							    pattern)
				: message->message == pattern;
		if (!matches) {
			continue;
		}

		SetTempVarValue("chatMessage", message->message);
		SetTempVarValue("chatMessageId", message->id);
		SetTempVarValue("authorName", message->authorName);
		SetTempVarValue("authorChannelId", message->authorChannelId);
		SetTempVarValue("authorIsOwner",
				boolToString(message->authorIsOwner));
		SetTempVarValue("authorIsModerator",
				boolToString(message->authorIsModerator));
		SetTempVarValue("authorIsMember",
				boolToString(message->authorIsMember));
		SetTempVarValue("authorIsVerified",
				boolToString(message->authorIsVerified));
		SetTempVarValue("publishedAt", message->publishedAt);
		return true;
	}
	return false;
}

bool MacroConditionYouTube::Save(obs_data_t *obj) const
{
	MacroCondition::Save(obj);
	obs_data_set_int(obj, "condition", static_cast<int>(_condition));
	obs_data_set_string(obj, "connection",
			    GetWeakYouTubeConnectionName(_connection).c_str());
	_broadcast.Save(obj);
	obs_data_set_string(obj, "broadcastStatus", _broadcastStatus.c_str());
	obs_data_set_string(obj, "streamHealth", _streamHealth.c_str());
	obs_data_set_int(obj, "compare", static_cast<int>(_compare));
	_viewerCount.Save(obj, "viewerCount");
	_chatMessage.Save(obj, "chatMessage");
	_chatMessageRegex.Save(obj, "chatMessageRegex");
	return true;
}

bool MacroConditionYouTube::Load(obs_data_t *obj)
{
	MacroCondition::Load(obj);
	SetCondition(
		static_cast<Condition>(obs_data_get_int(obj, "condition")));
	_connection = GetWeakYouTubeConnectionByName(
		obs_data_get_string(obj, "connection"));
	_broadcast.Load(obj);
	obs_data_set_default_string(obj, "broadcastStatus", "live");
	obs_data_set_default_string(obj, "streamHealth", "good");
	_broadcastStatus = obs_data_get_string(obj, "broadcastStatus");
	_streamHealth = obs_data_get_string(obj, "streamHealth");
	obs_data_set_default_int(obj, "compare",
				 static_cast<int>(Compare::MORE));
	_compare = static_cast<Compare>(obs_data_get_int(obj, "compare"));
	_viewerCount.Load(obj, "viewerCount");
	_chatMessage.Load(obj, "chatMessage");
	_chatMessageRegex.Load(obj, "chatMessageRegex");
	return true;
}

void MacroConditionYouTube::SetCondition(Condition condition)
{
	_condition = condition;
	if (_condition != Condition::CHAT_MESSAGE) {
		_chatBuffer.reset();
		_chatConnection.reset();
	}
	SetupTempVars();
}

std::string MacroConditionYouTube::GetShortDesc() const
{
	return GetWeakYouTubeConnectionName(_connection);
}

void MacroConditionYouTube::SetupTempVars()
{
	MacroCondition::SetupTempVars();
	AddTempvar("id",
		   obs_module_text("AdvSceneSwitcher.tempVar.youtube.id"));
	AddTempvar("title",
		   obs_module_text("AdvSceneSwitcher.tempVar.youtube.title"));
	AddTempvar("broadcastStatus",
		   obs_module_text(
			   "AdvSceneSwitcher.tempVar.youtube.broadcastStatus"));
	if (_condition == Condition::STREAM_HEALTH) {
		AddTempvar(
			"streamHealth",
			obs_module_text(
				"AdvSceneSwitcher.tempVar.youtube.streamHealth"));
	}
	if (_condition == Condition::CHAT_MESSAGE) {
		for (const auto id :
		     {"chatMessage", "chatMessageId", "authorName",
		      "authorChannelId", "authorIsOwner", "authorIsModerator",
		      "authorIsMember", "authorIsVerified", "publishedAt"}) {
			AddTempvar(
				id,
				obs_module_text(
					("AdvSceneSwitcher.tempVar.youtube." +
					 std::string(id))
						.c_str()));
		}
		return;
	}
	if (_condition != Condition::VIEWER_COUNT) {
		return;
	}
	const auto statisticsDescription = obs_module_text(
		"AdvSceneSwitcher.tempVar.youtube.statistics.description");
	AddTempvar(
		"viewerCount",
		obs_module_text("AdvSceneSwitcher.tempVar.youtube.viewerCount"),
		statisticsDescription);
	AddTempvar(
		"likeCount",
		obs_module_text("AdvSceneSwitcher.tempVar.youtube.likeCount"),
		statisticsDescription);
	AddTempvar(
		"viewCount",
		obs_module_text("AdvSceneSwitcher.tempVar.youtube.viewCount"),
		statisticsDescription);
	AddTempvar("actualStartTime",
		   obs_module_text(
			   "AdvSceneSwitcher.tempVar.youtube.actualStartTime"),
		   statisticsDescription);
}

static void populateConditionSelection(QComboBox *list)
{
	for (const auto &[condition, name] : conditionTypes) {
		list->addItem(obs_module_text(name.c_str()),
			      static_cast<int>(condition));
	}
}

static void populateCompareSelection(QComboBox *list)
{
	for (const auto &[compare, name] : compareModes) {
		list->addItem(obs_module_text(name.c_str()),
			      static_cast<int>(compare));
	}
}

static void populateValueSelection(
	QComboBox *list,
	const std::vector<std::pair<std::string, std::string>> &values)
{
	for (const auto &[value, name] : values) {
		list->addItem(obs_module_text(name.c_str()),
			      QString::fromStdString(value));
	}
}

MacroConditionYouTubeEdit::MacroConditionYouTubeEdit(
	QWidget *parent, std::shared_ptr<MacroConditionYouTube> entryData)
	: QWidget(parent),
	  _connections(new YouTubeConnectionSelection(this)),
	  _conditions(new QComboBox(this)),
	  _broadcastStatus(new QComboBox(this)),
	  _streamHealth(new QComboBox(this)),
	  _compare(new QComboBox(this)),
	  _viewerCount(new VariableSpinBox(this)),
	  _chatSettings(new QWidget(this)),
	  _chatMessage(new VariableTextEdit(this, 5, 1, 1)),
	  _chatMessageRegex(new RegexConfigWidget(this)),
	  _broadcast(new YouTubeBroadcastSelection(this)),
	  _connectionWarning(new QLabel(this))
{
	populateConditionSelection(_conditions);
	populateValueSelection(_broadcastStatus, broadcastStatuses);
	populateValueSelection(_streamHealth, streamHealths);
	populateCompareSelection(_compare);
	_viewerCount->setMinimum(0);
	_viewerCount->setMaximum(999999999);

	QWidget::connect(_connections,
			 SIGNAL(SelectionChanged(const QString &)), this,
			 SLOT(ConnectionChanged(const QString &)));
	QWidget::connect(_conditions, SIGNAL(currentIndexChanged(int)), this,
			 SLOT(ConditionChanged(int)));
	QWidget::connect(_broadcastStatus, SIGNAL(currentIndexChanged(int)),
			 this, SLOT(BroadcastStatusChanged(int)));
	QWidget::connect(_streamHealth, SIGNAL(currentIndexChanged(int)), this,
			 SLOT(StreamHealthChanged(int)));
	QWidget::connect(_compare, SIGNAL(currentIndexChanged(int)), this,
			 SLOT(CompareChanged(int)));
	QWidget::connect(
		_viewerCount,
		SIGNAL(NumberVariableChanged(const NumberVariable<int> &)),
		this, SLOT(ViewerCountChanged(const NumberVariable<int> &)));
	QWidget::connect(_chatMessage, SIGNAL(textChanged()), this,
			 SLOT(ChatMessageChanged()));
	QWidget::connect(_chatMessageRegex,
			 SIGNAL(RegexConfigChanged(const RegexConfig &)), this,
			 SLOT(ChatMessageRegexChanged(const RegexConfig &)));
	QWidget::connect(_broadcast,
			 SIGNAL(BroadcastChanged(const YouTubeBroadcast &)),
			 this,
			 SLOT(BroadcastChanged(const YouTubeBroadcast &)));
	QWidget::connect(&_connectionCheckTimer, SIGNAL(timeout()), this,
			 SLOT(CheckConnection()));

	auto entryLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text("AdvSceneSwitcher.condition.youtube.layout"),
		entryLayout,
		{{"{{connection}}", _connections},
		 {"{{conditions}}", _conditions},
		 {"{{broadcastStatus}}", _broadcastStatus},
		 {"{{streamHealth}}", _streamHealth},
		 {"{{compare}}", _compare},
		 {"{{viewerCount}}", _viewerCount}});

	auto chatLayout = new QHBoxLayout();
	chatLayout->setContentsMargins(0, 0, 0, 0);
	chatLayout->addWidget(_chatMessage);
	chatLayout->addWidget(_chatMessageRegex);
	_chatSettings->setLayout(chatLayout);

	auto layout = new QVBoxLayout();
	layout->addLayout(entryLayout);
	layout->addWidget(_broadcast);
	layout->addWidget(_chatSettings);
	layout->addWidget(_connectionWarning);
	setLayout(layout);

	_entryData = entryData;
	UpdateEntryData();
	_loading = false;
	_connectionCheckTimer.start(1000);
}

void MacroConditionYouTubeEdit::UpdateEntryData()
{
	if (!_entryData) {
		return;
	}

	_connections->SetConnection(_entryData->_connection);
	_conditions->setCurrentIndex(_conditions->findData(
		static_cast<int>(_entryData->GetCondition())));
	_broadcastStatus->setCurrentIndex(_broadcastStatus->findData(
		QString::fromStdString(_entryData->_broadcastStatus)));
	_streamHealth->setCurrentIndex(_streamHealth->findData(
		QString::fromStdString(_entryData->_streamHealth)));
	_compare->setCurrentIndex(
		_compare->findData(static_cast<int>(_entryData->_compare)));
	_viewerCount->SetValue(_entryData->_viewerCount);
	_chatMessage->setPlainText(_entryData->_chatMessage);
	_chatMessageRegex->SetRegexConfig(_entryData->_chatMessageRegex);
	_broadcast->SetConnection(_entryData->_connection);
	_broadcast->SetBroadcast(_entryData->_broadcast);
	SetWidgetVisibility();
	CheckConnection();
}

void MacroConditionYouTubeEdit::ConnectionChanged(const QString &name)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_connection =
		GetWeakYouTubeConnectionByName(name.toStdString());
	_broadcast->SetConnection(_entryData->_connection);
	CheckConnection();
	emit HeaderInfoChanged(name);
}

void MacroConditionYouTubeEdit::ConditionChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->SetCondition(static_cast<MacroConditionYouTube::Condition>(
		_conditions->itemData(index).toInt()));
	SetWidgetVisibility();
}

void MacroConditionYouTubeEdit::BroadcastStatusChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_broadcastStatus =
		_broadcastStatus->itemData(index).toString().toStdString();
}

void MacroConditionYouTubeEdit::StreamHealthChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_streamHealth =
		_streamHealth->itemData(index).toString().toStdString();
}

void MacroConditionYouTubeEdit::CompareChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_compare = static_cast<MacroConditionYouTube::Compare>(
		_compare->itemData(index).toInt());
}

void MacroConditionYouTubeEdit::ViewerCountChanged(
	const NumberVariable<int> &value)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_viewerCount = value;
}

void MacroConditionYouTubeEdit::ChatMessageChanged()
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_chatMessage = _chatMessage->toPlainText().toStdString();
	adjustSize();
	updateGeometry();
}

void MacroConditionYouTubeEdit::ChatMessageRegexChanged(const RegexConfig &regex)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_chatMessageRegex = regex;
	adjustSize();
	updateGeometry();
}

void MacroConditionYouTubeEdit::BroadcastChanged(
	const YouTubeBroadcast &broadcast)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_broadcast = broadcast;
}

void MacroConditionYouTubeEdit::CheckConnection()
{
	if (!_entryData) {
		return;
	}

	const auto connection = _entryData->_connection.lock();
	const char *warning = nullptr;
	if (!connection) {
		warning = "AdvSceneSwitcher.youtubeConnection.noSelection";
	} else if (!connection->IsValid()) {
		warning = "AdvSceneSwitcher.youtubeConnection.notValid";
	}

	const bool wasHidden = _connectionWarning->isHidden();
	if (warning) {
		_connectionWarning->setText(obs_module_text(warning));
	}
	_connectionWarning->setHidden(!warning);
	if (wasHidden != _connectionWarning->isHidden()) {
		adjustSize();
		updateGeometry();
	}
}

void MacroConditionYouTubeEdit::SetWidgetVisibility()
{
	if (!_entryData) {
		return;
	}

	const auto condition = _entryData->GetCondition();
	_broadcastStatus->setVisible(
		condition ==
		MacroConditionYouTube::Condition::BROADCAST_STATUS);
	_streamHealth->setVisible(
		condition == MacroConditionYouTube::Condition::STREAM_HEALTH);
	const bool isViewerCount =
		condition == MacroConditionYouTube::Condition::VIEWER_COUNT;
	_compare->setVisible(isViewerCount);
	_viewerCount->setVisible(isViewerCount);
	_chatSettings->setVisible(
		condition == MacroConditionYouTube::Condition::CHAT_MESSAGE);
	adjustSize();
	updateGeometry();
}

} // namespace advss
