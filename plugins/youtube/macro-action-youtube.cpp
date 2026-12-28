#include "macro-action-youtube.hpp"
#include "youtube-helpers.hpp"

#include <layout-helpers.hpp>
#include <log-helper.hpp>
#include <macro-helpers.hpp>
#include <sync-helpers.hpp>

#include <nlohmann/json.hpp>
#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QHBoxLayout>
#include <QImage>
#include <QLocale>
#include <QMimeDatabase>
#include <QVBoxLayout>
#include <thread>

namespace advss {

const std::string MacroActionYouTube::id = "youtube";

bool MacroActionYouTube::_registered = MacroActionFactory::Register(
	MacroActionYouTube::id,
	{MacroActionYouTube::Create, MacroActionYouTubeEdit::Create,
	 "AdvSceneSwitcher.action.youtube"});

static const int transitionTimeoutSeconds = 30;

const static std::map<MacroActionYouTube::Action, std::string> actionTypes = {
	{MacroActionYouTube::Action::START_BROADCAST,
	 "AdvSceneSwitcher.action.youtube.type.startBroadcast"},
	{MacroActionYouTube::Action::END_BROADCAST,
	 "AdvSceneSwitcher.action.youtube.type.endBroadcast"},
	{MacroActionYouTube::Action::CREATE_BROADCAST,
	 "AdvSceneSwitcher.action.youtube.type.createBroadcast"},
	{MacroActionYouTube::Action::SET_TITLE,
	 "AdvSceneSwitcher.action.youtube.type.setTitle"},
	{MacroActionYouTube::Action::SET_DESCRIPTION,
	 "AdvSceneSwitcher.action.youtube.type.setDescription"},
	{MacroActionYouTube::Action::INSERT_AD_BREAK,
	 "AdvSceneSwitcher.action.youtube.type.insertAdBreak"},
	{MacroActionYouTube::Action::SET_THUMBNAIL,
	 "AdvSceneSwitcher.action.youtube.type.setThumbnail"},
	{MacroActionYouTube::Action::SEND_CHAT_MESSAGE,
	 "AdvSceneSwitcher.action.youtube.type.sendChatMessage"},
};

// The values are the ones used by the YouTube Data API
const static std::vector<std::pair<std::string, std::string>> privacyTypes = {
	{"private", "AdvSceneSwitcher.action.youtube.create.privacy.private"},
	{"unlisted", "AdvSceneSwitcher.action.youtube.create.privacy.unlisted"},
	{"public", "AdvSceneSwitcher.action.youtube.create.privacy.public"},
};

const static std::vector<std::pair<std::string, std::string>> latencyTypes = {
	{"normal", "AdvSceneSwitcher.action.youtube.create.latency.normal"},
	{"low", "AdvSceneSwitcher.action.youtube.create.latency.low"},
	{"ultraLow", "AdvSceneSwitcher.action.youtube.create.latency.ultraLow"},
};

// Limit enforced by YouTube for custom thumbnails
static const qint64 maxThumbnailSize = 2 * 1024 * 1024;
// Resolution recommended by YouTube for custom thumbnails
static const int maxThumbnailWidth = 1280;
static const int maxThumbnailHeight = 720;

const static std::vector<
	std::pair<MacroActionYouTube::ThumbnailSource, std::string>>
	thumbnailSources = {
		{MacroActionYouTube::ThumbnailSource::FILE,
		 "AdvSceneSwitcher.action.youtube.thumbnail.source.file"},
		{MacroActionYouTube::ThumbnailSource::VARIABLE,
		 "AdvSceneSwitcher.action.youtube.thumbnail.source.variable"},
};

static bool transitionBroadcast(YouTubeConnection &connection,
				const std::string &id,
				const std::string &status)
{
	const auto result = SendYouTubeRequest(
		connection, YouTubeRequestMethod::POST,
		"/liveBroadcasts/transition",
		{{"broadcastStatus", status}, {"id", id}, {"part", "status"}});
	return result.status == 200;
}

static std::string getLifeCycleStatus(YouTubeConnection &connection,
				      const std::string &id)
{
	const auto result = SendYouTubeRequest(
		connection, YouTubeRequestMethod::GET, "/liveBroadcasts",
		{{"part", "status"}, {"id", id}});
	OBSDataArrayAutoRelease items =
		obs_data_get_array(result.data, "items");
	OBSDataAutoRelease item = obs_data_array_item(items, 0);
	OBSDataAutoRelease status = obs_data_get_obj(item, "status");
	return obs_data_get_string(status, "lifeCycleStatus");
}

static bool waitForLifeCycleStatus(YouTubeConnection &connection,
				   const std::string &id,
				   const std::string &targetStatus,
				   const Macro *macro)
{
	const auto deadline = std::chrono::steady_clock::now() +
			      std::chrono::seconds(transitionTimeoutSeconds);
	while (!MacroWaitShouldAbort() && !MacroIsStopped(macro)) {
		if (getLifeCycleStatus(connection, id) == targetStatus) {
			return true;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			blog(LOG_WARNING,
			     "timed out waiting for YouTube broadcast %s to reach status \"%s\"",
			     id.c_str(), targetStatus.c_str());
			return false;
		}
		std::this_thread::sleep_for(std::chrono::seconds(2));
	}
	return false;
}

static void startBroadcast(YouTubeConnection &connection,
			   const YouTubeBroadcastInfo &broadcast,
			   const Macro *macro)
{
	auto status = broadcast.lifeCycleStatus;
	if (status == "live" || status == "liveStarting") {
		vblog(LOG_INFO, "YouTube broadcast %s is already live",
		      broadcast.id.c_str());
		return;
	}

	// Broadcasts with an enabled monitor stream have to be in the testing
	// state before they can be transitioned to live
	if (broadcast.monitorStreamEnabled && status == "ready") {
		if (!transitionBroadcast(connection, broadcast.id, "testing")) {
			return;
		}
		status = "testStarting";
	}
	if (status == "testStarting" &&
	    !waitForLifeCycleStatus(connection, broadcast.id, "testing",
				    macro)) {
		return;
	}

	transitionBroadcast(connection, broadcast.id, "live");
}

static void updateBroadcastSnippet(YouTubeConnection &connection,
				   const YouTubeBroadcastInfo &broadcast,
				   const std::string &title,
				   const std::string &description)
{
	// The snippet is replaced as a whole, so unchanged fields have to be
	// sent again
	nlohmann::json snippet = {
		{"title", title},
		{"description", description},
		{"scheduledStartTime", broadcast.scheduledStartTime},
	};
	if (!broadcast.scheduledEndTime.empty()) {
		snippet["scheduledEndTime"] = broadcast.scheduledEndTime;
	}
	const nlohmann::json body = {{"id", broadcast.id},
				     {"snippet", snippet}};
	SendYouTubeRequest(connection, YouTubeRequestMethod::PUT,
			   "/liveBroadcasts", {{"part", "snippet"}},
			   body.dump(-1, ' ', false,
				     nlohmann::json::error_handler_t::replace));
}

static void insertAdBreak(YouTubeConnection &connection,
			  const std::string &broadcastId, int durationSecs)
{
	const nlohmann::json body = {{"cueType", "cueTypeAd"},
				     {"durationSecs", durationSecs}};
	SendYouTubeRequest(connection, YouTubeRequestMethod::POST,
			   "/liveBroadcasts/cuepoint", {{"id", broadcastId}},
			   body.dump());
}

static void sendChatMessage(YouTubeConnection &connection,
			    const YouTubeBroadcastInfo &broadcast,
			    const std::string &message)
{
	if (broadcast.liveChatId.empty()) {
		blog(LOG_WARNING, "YouTube broadcast %s has no live chat",
		     broadcast.id.c_str());
		return;
	}

	const nlohmann::json body = {
		{"snippet",
		 {{"liveChatId", broadcast.liveChatId},
		  {"type", "textMessageEvent"},
		  {"textMessageDetails", {{"messageText", message}}}}},
	};
	SendYouTubeRequest(connection, YouTubeRequestMethod::POST,
			   "/liveChat/messages", {{"part", "snippet"}},
			   body.dump(-1, ' ', false,
				     nlohmann::json::error_handler_t::replace));
}

static std::string createBroadcast(YouTubeConnection &connection,
				   const nlohmann::json &body)
{
	const auto result = SendYouTubeRequest(
		connection, YouTubeRequestMethod::POST, "/liveBroadcasts",
		{{"part", "snippet,status,contentDetails"}},
		body.dump(-1, ' ', false,
			  nlohmann::json::error_handler_t::replace));
	if (result.status != 200) {
		return "";
	}
	return obs_data_get_string(result.data, "id");
}

static void bindBroadcastToObsStreamKey(YouTubeConnection &connection,
					const std::string &broadcastId)
{
	const auto streamId = GetObsStreamId(connection);
	if (streamId.empty()) {
		blog(LOG_WARNING,
		     "could not bind YouTube broadcast %s as the OBS stream key does not belong to channel \"%s\"",
		     broadcastId.c_str(), connection.Name().c_str());
		return;
	}

	SendYouTubeRequest(connection, YouTubeRequestMethod::POST,
			   "/liveBroadcasts/bind",
			   {{"id", broadcastId},
			    {"part", "id,contentDetails"},
			    {"streamId", streamId}});
}

static void setVideoCategory(YouTubeConnection &connection,
			     const std::string &videoId,
			     const std::string &title,
			     const std::string &description,
			     const std::string &categoryId)
{
	// The snippet is replaced as a whole, so title and description have to
	// be sent again
	const nlohmann::json body = {
		{"id", videoId},
		{"snippet",
		 {{"title", title},
		  {"description", description},
		  {"categoryId", categoryId}}},
	};
	SendYouTubeRequest(connection, YouTubeRequestMethod::PUT, "/videos",
			   {{"part", "snippet"}},
			   body.dump(-1, ' ', false,
				     nlohmann::json::error_handler_t::replace));
}

static std::optional<QByteArray> shrinkThumbnail(const QByteArray &data)
{
	if (data.size() <= maxThumbnailSize) {
		return data;
	}

	QImage image;
	if (!image.loadFromData(data)) {
		blog(LOG_WARNING, "YouTube thumbnail is not a valid image");
		return {};
	}
	if (image.width() > maxThumbnailWidth ||
	    image.height() > maxThumbnailHeight) {
		image = image.scaled(maxThumbnailWidth, maxThumbnailHeight,
				     Qt::KeepAspectRatio,
				     Qt::SmoothTransformation);
	}

	QByteArray jpeg;
	QBuffer buffer(&jpeg);
	buffer.open(QIODevice::WriteOnly);
	if (!image.convertToFormat(QImage::Format_RGB32)
		     .save(&buffer, "JPG", 90)) {
		blog(LOG_WARNING,
		     "failed to convert YouTube thumbnail to JPEG");
		return {};
	}
	if (jpeg.size() > maxThumbnailSize) {
		blog(LOG_WARNING, "YouTube thumbnail is larger than 2 MB");
		return {};
	}
	return jpeg;
}

static QByteArray decodeBase64Image(const std::string &value)
{
	auto encoded = QByteArray::fromStdString(value);
	// Strip the prefix of data URLs like "data:image/png;base64,..."
	const auto prefixEnd = encoded.indexOf("base64,");
	if (encoded.startsWith("data:") && prefixEnd != -1) {
		encoded = encoded.mid(prefixEnd + 7);
	}
	return QByteArray::fromBase64(encoded);
}

static void uploadThumbnail(YouTubeConnection &connection,
			    const std::string &videoId,
			    const QByteArray &imageData)
{
	const auto shrunkData = shrinkThumbnail(imageData);
	if (!shrunkData) {
		return;
	}
	const auto &data = *shrunkData;
	const auto mimeType = QMimeDatabase().mimeTypeForData(data).name();
	if (!mimeType.startsWith("image/")) {
		blog(LOG_WARNING, "YouTube thumbnail is not a valid image");
		return;
	}
	SendYouTubeUploadRequest(connection, "/thumbnails/set",
				 {{"videoId", videoId}},
				 std::string(data.constData(), data.size()),
				 mimeType.toStdString());
}

std::optional<QByteArray> MacroActionYouTube::GetThumbnailData() const
{
	if (_thumbnailSource == ThumbnailSource::VARIABLE) {
		const auto variable = _thumbnailVariable.lock();
		if (!variable) {
			return {};
		}
		const auto data = decodeBase64Image(variable->Value());
		if (data.isEmpty()) {
			blog(LOG_WARNING,
			     "variable \"%s\" does not contain a base64 encoded thumbnail",
			     variable->Name().c_str());
			return {};
		}
		return data;
	}

	const auto path = QString::fromStdString(_thumbnail);
	if (path.isEmpty()) {
		return {};
	}
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		blog(LOG_WARNING, "could not open YouTube thumbnail \"%s\"",
		     path.toUtf8().constData());
		return {};
	}
	return file.readAll();
}

static std::string getScheduledStartTime(bool scheduleForLater,
					 const Duration &startIn)
{
	auto startTime = QDateTime::currentDateTimeUtc();
	if (scheduleForLater) {
		startTime = startTime.addMSecs(
			static_cast<qint64>(startIn.Milliseconds()));
	}
	return startTime.toString(Qt::ISODate).toStdString();
}

void MacroActionYouTube::CreateBroadcast(YouTubeConnection &connection)
{
	const std::string title = _title;
	const std::string description = _description;
	const nlohmann::json body = {
		{"snippet",
		 {{"title", title},
		  {"description", description},
		  {"scheduledStartTime",
		   getScheduledStartTime(_scheduleForLater,
					 _scheduledStartIn)}}},
		{"status",
		 {{"privacyStatus", _privacy},
		  {"selfDeclaredMadeForKids", _madeForKids}}},
		{"contentDetails",
		 {{"latencyPreference", _latency},
		  {"enableAutoStart", _autoStart},
		  {"enableAutoStop", _autoStop},
		  {"enableDvr", _dvr},
		  {"projection", _projection360 ? "360" : "rectangular"},
		  // Same as broadcasts created by OBS, which allows going live
		  // without the testing state first
		  {"monitorStream", {{"enableMonitorStream", false}}}}},
	};
	const auto categoryId = _categoryId;
	const auto thumbnail = GetThumbnailData();
	const bool bindToObsStreamKey = _bindToObsStreamKey;

	std::string id;
	{
		SuspendLock suspendLock(*this);
		id = createBroadcast(connection, body);
		if (!id.empty() && !categoryId.empty()) {
			setVideoCategory(connection, id, title, description,
					 categoryId);
		}
		if (!id.empty() && thumbnail) {
			uploadThumbnail(connection, id, *thumbnail);
		}
		if (!id.empty() && bindToObsStreamKey) {
			bindBroadcastToObsStreamKey(connection, id);
		}
	}

	SetTempVarValue("id", id);
	SetTempVarValue("title", title);
}

bool MacroActionYouTube::PerformAction()
{
	auto connection = _connection.lock();
	if (!connection) {
		return true;
	}

	if (_action == Action::CREATE_BROADCAST) {
		CreateBroadcast(*connection);
		return true;
	}

	const auto action = _action;
	const auto broadcastSelection = _broadcast;
	const std::string title = _title;
	const std::string description = _description;
	const int adBreakDurationSecs =
		static_cast<int>(_adBreakDuration.Seconds());
	const auto thumbnail = action == Action::SET_THUMBNAIL
				       ? GetThumbnailData()
				       : std::nullopt;
	const std::string chatMessage = _chatMessage;
	SuspendLock suspendLock(*this);

	const auto broadcast = broadcastSelection.GetInfo(*connection);
	if (!broadcast) {
		blog(LOG_WARNING, "no matching YouTube broadcast found");
		return true;
	}

	switch (action) {
	case Action::START_BROADCAST:
		startBroadcast(*connection, *broadcast, GetMacro());
		break;
	case Action::END_BROADCAST:
		transitionBroadcast(*connection, broadcast->id, "complete");
		break;
	case Action::SET_TITLE:
		updateBroadcastSnippet(*connection, *broadcast, title,
				       broadcast->description);
		break;
	case Action::SET_DESCRIPTION:
		updateBroadcastSnippet(*connection, *broadcast,
				       broadcast->title, description);
		break;
	case Action::INSERT_AD_BREAK:
		insertAdBreak(*connection, broadcast->id, adBreakDurationSecs);
		break;
	case Action::SET_THUMBNAIL:
		if (thumbnail) {
			uploadThumbnail(*connection, broadcast->id, *thumbnail);
		}
		break;
	case Action::SEND_CHAT_MESSAGE:
		sendChatMessage(*connection, *broadcast, chatMessage);
		break;
	case Action::CREATE_BROADCAST:
		break;
	}
	return true;
}

void MacroActionYouTube::LogAction() const
{
	auto it = actionTypes.find(_action);
	if (it != actionTypes.end()) {
		ablog(LOG_INFO,
		      "performed action \"%s\" with YouTube connection \"%s\"",
		      it->second.c_str(),
		      GetWeakYouTubeConnectionName(_connection).c_str());
	} else {
		blog(LOG_WARNING, "ignored unknown YouTube action %d",
		     static_cast<int>(_action));
	}
}

bool MacroActionYouTube::Save(obs_data_t *obj) const
{
	MacroAction::Save(obj);
	obs_data_set_int(obj, "action", static_cast<int>(_action));
	obs_data_set_string(obj, "connection",
			    GetWeakYouTubeConnectionName(_connection).c_str());
	_broadcast.Save(obj);
	_title.Save(obj, "title");
	_description.Save(obj, "description");
	obs_data_set_string(obj, "privacy", _privacy.c_str());
	obs_data_set_bool(obj, "autoStart", _autoStart);
	obs_data_set_bool(obj, "autoStop", _autoStop);
	obs_data_set_bool(obj, "madeForKids", _madeForKids);
	obs_data_set_bool(obj, "bindToObsStreamKey", _bindToObsStreamKey);
	obs_data_set_string(obj, "categoryId", _categoryId.c_str());
	obs_data_set_string(obj, "categoryTitle", _categoryTitle.c_str());
	obs_data_set_int(obj, "thumbnailSource",
			 static_cast<int>(_thumbnailSource));
	_thumbnail.Save(obj, "thumbnail");
	_thumbnailVariable.Save(obj, "thumbnailVariable");
	obs_data_set_string(obj, "latency", _latency.c_str());
	obs_data_set_bool(obj, "dvr", _dvr);
	obs_data_set_bool(obj, "projection360", _projection360);
	obs_data_set_bool(obj, "scheduleForLater", _scheduleForLater);
	_scheduledStartIn.Save(obj, "scheduledStartIn");
	_adBreakDuration.Save(obj, "adBreakDuration");
	_chatMessage.Save(obj, "chatMessage");
	return true;
}

bool MacroActionYouTube::Load(obs_data_t *obj)
{
	MacroAction::Load(obj);
	SetAction(static_cast<Action>(obs_data_get_int(obj, "action")));
	_connection = GetWeakYouTubeConnectionByName(
		obs_data_get_string(obj, "connection"));
	_broadcast.Load(obj);
	_title.Load(obj, "title");
	_description.Load(obj, "description");
	obs_data_set_default_string(obj, "privacy", "private");
	obs_data_set_default_bool(obj, "autoStart", true);
	obs_data_set_default_bool(obj, "autoStop", true);
	obs_data_set_default_bool(obj, "bindToObsStreamKey", true);
	_privacy = obs_data_get_string(obj, "privacy");
	_autoStart = obs_data_get_bool(obj, "autoStart");
	_autoStop = obs_data_get_bool(obj, "autoStop");
	_madeForKids = obs_data_get_bool(obj, "madeForKids");
	_bindToObsStreamKey = obs_data_get_bool(obj, "bindToObsStreamKey");
	_categoryId = obs_data_get_string(obj, "categoryId");
	_categoryTitle = obs_data_get_string(obj, "categoryTitle");
	_thumbnailSource = static_cast<ThumbnailSource>(
		obs_data_get_int(obj, "thumbnailSource"));
	_thumbnail.Load(obj, "thumbnail");
	_thumbnailVariable.Load(obj, "thumbnailVariable");
	obs_data_set_default_string(obj, "latency", "normal");
	obs_data_set_default_bool(obj, "dvr", true);
	_latency = obs_data_get_string(obj, "latency");
	_dvr = obs_data_get_bool(obj, "dvr");
	_projection360 = obs_data_get_bool(obj, "projection360");
	_scheduleForLater = obs_data_get_bool(obj, "scheduleForLater");
	_scheduledStartIn.Load(obj, "scheduledStartIn");
	_adBreakDuration.Load(obj, "adBreakDuration");
	_chatMessage.Load(obj, "chatMessage");
	return true;
}

void MacroActionYouTube::SetAction(Action action)
{
	_action = action;
	SetupTempVars();
}

void MacroActionYouTube::SetupTempVars()
{
	MacroAction::SetupTempVars();
	if (_action != Action::CREATE_BROADCAST) {
		return;
	}
	AddTempvar("id",
		   obs_module_text("AdvSceneSwitcher.tempVar.youtube.id"));
	AddTempvar("title",
		   obs_module_text("AdvSceneSwitcher.tempVar.youtube.title"));
}

std::shared_ptr<MacroAction> MacroActionYouTube::Create(Macro *m)
{
	return std::make_shared<MacroActionYouTube>(m);
}

std::shared_ptr<MacroAction> MacroActionYouTube::Copy() const
{
	return std::make_shared<MacroActionYouTube>(*this);
}

std::string MacroActionYouTube::GetShortDesc() const
{
	return GetWeakYouTubeConnectionName(_connection);
}

void MacroActionYouTube::ResolveVariablesToFixedValues()
{
	_broadcast.ResolveVariables();
	_title.ResolveVariables();
	_description.ResolveVariables();
	_thumbnail.ResolveVariables();
	_scheduledStartIn.ResolveVariables();
	_adBreakDuration.ResolveVariables();
	_chatMessage.ResolveVariables();
}

static YouTubeRequestResult
requestVideoCategories(YouTubeConnection &connection,
		       const std::string &language)
{
	// Other regions lack categories which are still available to channels
	// in those regions, so only the language is localized like OBS does
	return SendYouTubeRequest(
		connection, YouTubeRequestMethod::GET, "/videoCategories",
		{{"part", "snippet"}, {"regionCode", "US"}, {"hl", language}},
		"", true);
}

static std::vector<YouTubeVideoCategory>
getVideoCategories(YouTubeConnection &connection)
{
	auto result = requestVideoCategories(connection,
					     QLocale().name().toStdString());
	if (result.errorReason == "unsupportedLanguageCode" ||
	    result.errorReason == "invalidLanguage") {
		result = requestVideoCategories(connection, "en_US");
	}
	if (result.status != 200) {
		return {};
	}

	std::vector<YouTubeVideoCategory> categories;
	OBSDataArrayAutoRelease items =
		obs_data_get_array(result.data, "items");
	const size_t count = obs_data_array_count(items);
	for (size_t i = 0; i < count; i++) {
		OBSDataAutoRelease item = obs_data_array_item(items, i);
		OBSDataAutoRelease snippet = obs_data_get_obj(item, "snippet");
		if (!obs_data_get_bool(snippet, "assignable")) {
			continue;
		}
		categories.push_back({obs_data_get_string(item, "id"),
				      obs_data_get_string(snippet, "title")});
	}
	return categories;
}

static void populateActionSelection(QComboBox *list)
{
	for (const auto &[action, name] : actionTypes) {
		list->addItem(obs_module_text(name.c_str()),
			      static_cast<int>(action));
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

MacroActionYouTubeEdit::MacroActionYouTubeEdit(
	QWidget *parent, std::shared_ptr<MacroActionYouTube> entryData)
	: QWidget(parent),
	  _connections(new YouTubeConnectionSelection(this)),
	  _actions(new QComboBox(this)),
	  _broadcast(new YouTubeBroadcastSelection(this)),
	  _help(new HelpIcon("", this)),
	  _titleSettings(new QWidget(this)),
	  _descriptionSettings(new QWidget(this)),
	  _thumbnailSettings(new QWidget(this)),
	  _createSettings(new QWidget(this)),
	  _title(new VariableLineEdit(this)),
	  _description(new VariableTextEdit(this, 5, 1, 1)),
	  _privacy(new QComboBox(this)),
	  _category(new LazyFilterComboBox(this)),
	  _thumbnailSource(new QComboBox(this)),
	  _thumbnail(new FileSelection(FileSelection::Type::READ, this)),
	  _thumbnailVariable(new VariableSelection(this)),
	  _latency(new QComboBox(this)),
	  _scheduleForLater(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.action.youtube.create.scheduleForLater"))),
	  _scheduledStartIn(new DurationSelection(this)),
	  _autoStart(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.action.youtube.create.autoStart"))),
	  _autoStop(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.action.youtube.create.autoStop"))),
	  _dvr(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.action.youtube.create.dvr"))),
	  _projection360(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.action.youtube.create.projection360"))),
	  _madeForKids(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.action.youtube.create.madeForKids"))),
	  _bindToObsStreamKey(new QCheckBox(obs_module_text(
		  "AdvSceneSwitcher.action.youtube.create.bindToObsStreamKey"))),
	  _adBreakSettings(new QWidget(this)),
	  _adBreakDuration(new DurationSelection(this)),
	  _chatMessage(new VariableTextEdit(this)),
	  _connectionWarning(new QLabel(this))
{
	populateActionSelection(_actions);
	populateValueSelection(_privacy, privacyTypes);
	populateValueSelection(_latency, latencyTypes);
	for (const auto &[source, name] : thumbnailSources) {
		_thumbnailSource->addItem(obs_module_text(name.c_str()),
					  static_cast<int>(source));
	}
	_thumbnail->setToolTip(obs_module_text(
		"AdvSceneSwitcher.action.youtube.create.thumbnail.tooltip"));
	_thumbnailVariable->setToolTip(obs_module_text(
		"AdvSceneSwitcher.action.youtube.thumbnail.variable.tooltip"));

	QWidget::connect(_connections,
			 SIGNAL(SelectionChanged(const QString &)), this,
			 SLOT(ConnectionChanged(const QString &)));
	QWidget::connect(_actions, SIGNAL(currentIndexChanged(int)), this,
			 SLOT(ActionChanged(int)));
	QWidget::connect(_broadcast,
			 SIGNAL(BroadcastChanged(const YouTubeBroadcast &)),
			 this,
			 SLOT(BroadcastChanged(const YouTubeBroadcast &)));
	QWidget::connect(_title, SIGNAL(editingFinished()), this,
			 SLOT(TitleChanged()));
	QWidget::connect(_description, SIGNAL(textChanged()), this,
			 SLOT(DescriptionChanged()));
	QWidget::connect(_privacy, SIGNAL(currentIndexChanged(int)), this,
			 SLOT(PrivacyChanged(int)));
	QWidget::connect(_category, SIGNAL(currentIndexChanged(int)), this,
			 SLOT(CategoryChanged(int)));
	QWidget::connect(_category, SIGNAL(ItemsNeeded()), this,
			 SLOT(UpdateCategoryList()));
	QWidget::connect(_thumbnailSource, SIGNAL(currentIndexChanged(int)),
			 this, SLOT(ThumbnailSourceChanged(int)));
	QWidget::connect(_thumbnail, SIGNAL(PathChanged(const QString &)), this,
			 SLOT(ThumbnailChanged(const QString &)));
	QWidget::connect(_thumbnailVariable,
			 SIGNAL(SelectionChanged(const QString &)), this,
			 SLOT(ThumbnailVariableChanged(const QString &)));
	QWidget::connect(_latency, SIGNAL(currentIndexChanged(int)), this,
			 SLOT(LatencyChanged(int)));
	QWidget::connect(_scheduledStartIn,
			 SIGNAL(DurationChanged(const Duration &)), this,
			 SLOT(ScheduledStartInChanged(const Duration &)));
	QWidget::connect(_adBreakDuration,
			 SIGNAL(DurationChanged(const Duration &)), this,
			 SLOT(AdBreakDurationChanged(const Duration &)));
	QWidget::connect(_chatMessage, SIGNAL(textChanged()), this,
			 SLOT(ChatMessageChanged()));
	for (const auto checkBox :
	     {_scheduleForLater, _autoStart, _autoStop, _dvr, _projection360,
	      _madeForKids, _bindToObsStreamKey}) {
		QWidget::connect(checkBox, SIGNAL(stateChanged(int)), this,
				 SLOT(CreateOptionsChanged()));
	}
	QWidget::connect(&_connectionCheckTimer, SIGNAL(timeout()), this,
			 SLOT(CheckConnection()));

	auto entryLayout = new QHBoxLayout();
	PlaceWidgets(obs_module_text("AdvSceneSwitcher.action.youtube.layout"),
		     entryLayout,
		     {{"{{connection}}", _connections},
		      {"{{actions}}", _actions},
		      {"{{help}}", _help}});

	auto titleLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.layout.title"),
		titleLayout, {{"{{title}}", _title}}, false);
	titleLayout->setContentsMargins(0, 0, 0, 0);
	_titleSettings->setLayout(titleLayout);
	auto descriptionLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.layout.description"),
		descriptionLayout, {{"{{description}}", _description}}, false);
	descriptionLayout->setContentsMargins(0, 0, 0, 0);
	_descriptionSettings->setLayout(descriptionLayout);
	auto privacyLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.layout.privacy"),
		privacyLayout, {{"{{privacy}}", _privacy}});
	auto categoryLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.layout.category"),
		categoryLayout, {{"{{category}}", _category}});
	auto thumbnailLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.layout.thumbnail"),
		thumbnailLayout,
		{{"{{thumbnailSource}}", _thumbnailSource},
		 {"{{thumbnail}}", _thumbnail},
		 {"{{thumbnailVariable}}", _thumbnailVariable}},
		false);
	thumbnailLayout->setContentsMargins(0, 0, 0, 0);
	_thumbnailSettings->setLayout(thumbnailLayout);
	auto latencyLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.layout.latency"),
		latencyLayout, {{"{{latency}}", _latency}});
	auto scheduleLayout = new QHBoxLayout();
	PlaceWidgets(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.layout.schedule"),
		scheduleLayout,
		{{"{{scheduleForLater}}", _scheduleForLater},
		 {"{{scheduledStartIn}}", _scheduledStartIn}});

	auto createLayout = new QVBoxLayout();
	createLayout->setContentsMargins(0, 0, 0, 0);
	createLayout->addLayout(privacyLayout);
	createLayout->addLayout(categoryLayout);
	createLayout->addLayout(latencyLayout);
	createLayout->addLayout(scheduleLayout);
	createLayout->addWidget(_autoStart);
	createLayout->addWidget(_autoStop);
	createLayout->addWidget(_dvr);
	createLayout->addWidget(_projection360);
	createLayout->addWidget(_madeForKids);
	createLayout->addWidget(_bindToObsStreamKey);
	_createSettings->setLayout(createLayout);

	auto adBreakLayout = new QHBoxLayout();
	adBreakLayout->setContentsMargins(0, 0, 0, 0);
	PlaceWidgets(obs_module_text(
			     "AdvSceneSwitcher.action.youtube.adBreak.layout"),
		     adBreakLayout, {{"{{duration}}", _adBreakDuration}});
	_adBreakSettings->setLayout(adBreakLayout);

	auto layout = new QVBoxLayout();
	layout->addLayout(entryLayout);
	layout->addWidget(_broadcast);
	layout->addWidget(_titleSettings);
	layout->addWidget(_descriptionSettings);
	layout->addWidget(_thumbnailSettings);
	layout->addWidget(_createSettings);
	layout->addWidget(_adBreakSettings);
	layout->addWidget(_chatMessage);
	layout->addWidget(_connectionWarning);
	setLayout(layout);

	_entryData = entryData;
	UpdateEntryData();
	_loading = false;
	_connectionCheckTimer.start(1000);
}

void MacroActionYouTubeEdit::UpdateEntryData()
{
	if (!_entryData) {
		return;
	}

	_connections->SetConnection(_entryData->_connection);
	_actions->setCurrentIndex(
		_actions->findData(static_cast<int>(_entryData->GetAction())));
	_broadcast->SetConnection(_entryData->_connection);
	_broadcast->SetBroadcast(_entryData->_broadcast);
	_title->setText(_entryData->_title);
	_description->setPlainText(_entryData->_description);
	_privacy->setCurrentIndex(_privacy->findData(
		QString::fromStdString(_entryData->_privacy)));
	PopulateCategories({});
	_thumbnailSource->setCurrentIndex(_thumbnailSource->findData(
		static_cast<int>(_entryData->_thumbnailSource)));
	_thumbnail->SetPath(_entryData->_thumbnail);
	_thumbnailVariable->SetVariable(_entryData->_thumbnailVariable);
	_latency->setCurrentIndex(_latency->findData(
		QString::fromStdString(_entryData->_latency)));
	_scheduleForLater->setChecked(_entryData->_scheduleForLater);
	_scheduledStartIn->SetDuration(_entryData->_scheduledStartIn);
	_autoStart->setChecked(_entryData->_autoStart);
	_autoStop->setChecked(_entryData->_autoStop);
	_dvr->setChecked(_entryData->_dvr);
	_projection360->setChecked(_entryData->_projection360);
	_madeForKids->setChecked(_entryData->_madeForKids);
	_bindToObsStreamKey->setChecked(_entryData->_bindToObsStreamKey);
	_adBreakDuration->SetDuration(_entryData->_adBreakDuration);
	_chatMessage->setPlainText(_entryData->_chatMessage);
	SetWidgetVisibility();
	CheckConnection();
}

void MacroActionYouTubeEdit::ConnectionChanged(const QString &name)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_connection =
		GetWeakYouTubeConnectionByName(name.toStdString());
	_broadcast->SetConnection(_entryData->_connection);
	CheckConnection();
	emit HeaderInfoChanged(name);
}

void MacroActionYouTubeEdit::ActionChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->SetAction(static_cast<MacroActionYouTube::Action>(
		_actions->itemData(index).toInt()));
	SetWidgetVisibility();
}

void MacroActionYouTubeEdit::TitleChanged()
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_title = _title->text().toStdString();
}

void MacroActionYouTubeEdit::DescriptionChanged()
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_description = _description->toPlainText().toStdString();
	adjustSize();
	updateGeometry();
}

void MacroActionYouTubeEdit::PrivacyChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_privacy =
		_privacy->itemData(index).toString().toStdString();
}

void MacroActionYouTubeEdit::PopulateCategories(
	const std::vector<YouTubeVideoCategory> &categories)
{
	if (!_entryData) {
		return;
	}

	const QSignalBlocker blocker(_category);
	_category->clear();
	_category->addItem(
		obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.category.default"),
		QString());

	const auto &selectedId = _entryData->_categoryId;
	bool selectedCategoryListed = false;
	for (const auto &category : categories) {
		_category->addItem(QString::fromStdString(category.title),
				   QString::fromStdString(category.id));
		selectedCategoryListed |= category.id == selectedId;
	}

	// Keep showing the selection if the list was not fetched yet
	if (!selectedId.empty() && !selectedCategoryListed) {
		_category->addItem(
			QString::fromStdString(_entryData->_categoryTitle),
			QString::fromStdString(selectedId));
	}

	_category->setCurrentIndex(
		_category->findData(QString::fromStdString(selectedId)));
}

void MacroActionYouTubeEdit::UpdateCategoryList()
{
	if (!_entryData) {
		return;
	}

	auto connection = _entryData->_connection.lock();
	PopulateCategories(connection ? getVideoCategories(*connection)
				      : std::vector<YouTubeVideoCategory>());
}

void MacroActionYouTubeEdit::CategoryChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_categoryId =
		_category->itemData(index).toString().toStdString();
	_entryData->_categoryTitle =
		_entryData->_categoryId.empty()
			? ""
			: _category->itemText(index).toStdString();
}

void MacroActionYouTubeEdit::ThumbnailSourceChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_thumbnailSource =
		static_cast<MacroActionYouTube::ThumbnailSource>(
			_thumbnailSource->itemData(index).toInt());
	SetWidgetVisibility();
}

void MacroActionYouTubeEdit::ThumbnailVariableChanged(const QString &name)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_thumbnailVariable = GetWeakVariableByQString(name);
}

void MacroActionYouTubeEdit::ThumbnailChanged(const QString &path)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_thumbnail = path.toStdString();
}

void MacroActionYouTubeEdit::LatencyChanged(int index)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_latency =
		_latency->itemData(index).toString().toStdString();
}

void MacroActionYouTubeEdit::ScheduledStartInChanged(const Duration &duration)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_scheduledStartIn = duration;
}

void MacroActionYouTubeEdit::AdBreakDurationChanged(const Duration &duration)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_adBreakDuration = duration;
}

void MacroActionYouTubeEdit::ChatMessageChanged()
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_chatMessage = _chatMessage->toPlainText().toStdString();
	adjustSize();
	updateGeometry();
}

void MacroActionYouTubeEdit::CreateOptionsChanged()
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_scheduleForLater = _scheduleForLater->isChecked();
	_entryData->_autoStart = _autoStart->isChecked();
	_entryData->_autoStop = _autoStop->isChecked();
	_entryData->_dvr = _dvr->isChecked();
	_entryData->_projection360 = _projection360->isChecked();
	_entryData->_madeForKids = _madeForKids->isChecked();
	_entryData->_bindToObsStreamKey = _bindToObsStreamKey->isChecked();
	_scheduledStartIn->setEnabled(_entryData->_scheduleForLater);
}

void MacroActionYouTubeEdit::SetWidgetVisibility()
{
	if (!_entryData) {
		return;
	}

	const auto action = _entryData->GetAction();
	const bool isCreate = action ==
			      MacroActionYouTube::Action::CREATE_BROADCAST;
	const bool isStart = action ==
			     MacroActionYouTube::Action::START_BROADCAST;
	const bool isAdBreak = action ==
			       MacroActionYouTube::Action::INSERT_AD_BREAK;
	_broadcast->setVisible(!isCreate);
	_titleSettings->setVisible(
		isCreate || action == MacroActionYouTube::Action::SET_TITLE);
	_descriptionSettings->setVisible(
		isCreate ||
		action == MacroActionYouTube::Action::SET_DESCRIPTION);
	_thumbnailSettings->setVisible(
		isCreate ||
		action == MacroActionYouTube::Action::SET_THUMBNAIL);
	const bool isThumbnailFromVariable =
		_entryData->_thumbnailSource ==
		MacroActionYouTube::ThumbnailSource::VARIABLE;
	_thumbnail->setVisible(!isThumbnailFromVariable);
	_thumbnailVariable->setVisible(isThumbnailFromVariable);
	auto thumbnailLayout =
		static_cast<QBoxLayout *>(_thumbnailSettings->layout());
	if (isThumbnailFromVariable) {
		AddStretchIfNecessary(thumbnailLayout);
	} else {
		RemoveStretchIfPresent(thumbnailLayout);
	}
	_createSettings->setVisible(isCreate);
	_adBreakSettings->setVisible(isAdBreak);
	_chatMessage->setVisible(action ==
				 MacroActionYouTube::Action::SEND_CHAT_MESSAGE);
	_scheduledStartIn->setEnabled(_entryData->_scheduleForLater);
	_help->setVisible(isCreate || isStart || isAdBreak);
	if (isCreate) {
		_help->setToolTip(obs_module_text(
			"AdvSceneSwitcher.action.youtube.create.help"));
	} else if (isStart) {
		_help->setToolTip(obs_module_text(
			"AdvSceneSwitcher.action.youtube.start.help"));
	} else if (isAdBreak) {
		_help->setToolTip(obs_module_text(
			"AdvSceneSwitcher.action.youtube.adBreak.help"));
	}
	adjustSize();
	updateGeometry();
}

void MacroActionYouTubeEdit::BroadcastChanged(const YouTubeBroadcast &broadcast)
{
	GUARD_LOADING_AND_LOCK();
	_entryData->_broadcast = broadcast;
}

void MacroActionYouTubeEdit::CheckConnection()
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

} // namespace advss
