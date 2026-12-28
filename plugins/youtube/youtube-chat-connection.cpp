#include "youtube-chat-connection.hpp"
#include "json-object-splitter.hpp"
#include "youtube-connection.hpp"
#include "youtube-helpers.hpp"

#include <log-helper.hpp>

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <QDateTime>

#undef DispatchMessage

namespace advss {

static const char *chatHost = "https://youtube.googleapis.com";
static const char *chatStreamPath = "/youtube/v3/liveChat/messages/stream";
// Each stream costs quota, so never reconnect faster than this
static const auto minStreamInterval = std::chrono::seconds(10);
static const auto retryDelay = std::chrono::seconds(30);
// YouTube ends each stream after at most 30 seconds
static const auto readTimeout = std::chrono::seconds(40);
static const auto unusedTimeout = std::chrono::seconds(60);
static const auto unusedCheckInterval = std::chrono::seconds(1);

std::mutex YouTubeChatConnection::_chatConnectionsMutex;
std::map<std::string, std::weak_ptr<YouTubeChatConnection>>
	YouTubeChatConnection::_chatConnections;

YouTubeChatConnection::YouTubeChatConnection(
	const std::shared_ptr<YouTubeConnection> &connection,
	const std::string &channelId, const std::string &liveChatId)
	: _connection(connection),
	  _channelId(channelId),
	  _liveChatId(liveChatId),
	  _startTime(std::chrono::system_clock::now()),
	  _lastUsed(std::chrono::steady_clock::now())
{
	_thread = std::thread(&YouTubeChatConnection::Run, this);
}

YouTubeChatConnection::~YouTubeChatConnection()
{
	{
		std::lock_guard<std::mutex> lock(_mutex);
		_stop = true;
		if (_activeClient) {
			_activeClient->stop();
		}
	}
	_cv.notify_all();
	if (_thread.joinable()) {
		_thread.join();
	}
}

std::shared_ptr<YouTubeChatConnection> YouTubeChatConnection::GetChatConnection(
	const std::shared_ptr<YouTubeConnection> &connection,
	const std::string &liveChatId)
{
	if (!connection || liveChatId.empty()) {
		return {};
	}

	const auto channelId = connection->GetChannelID();
	const auto key = channelId + "/" + liveChatId;
	std::lock_guard<std::mutex> lock(_chatConnectionsMutex);
	for (auto it = _chatConnections.begin();
	     it != _chatConnections.end();) {
		if (it->second.expired()) {
			it = _chatConnections.erase(it);
		} else {
			++it;
		}
	}

	auto chatConnection = _chatConnections[key].lock();
	if (chatConnection) {
		return chatConnection;
	}

	chatConnection = std::shared_ptr<YouTubeChatConnection>(
		new YouTubeChatConnection(connection, channelId, liveChatId));
	_chatConnections[key] = chatConnection;
	return chatConnection;
}

YouTubeChatMessageBuffer YouTubeChatConnection::RegisterForMessages()
{
	return _dispatcher.RegisterClient();
}

void YouTubeChatConnection::KeepAlive()
{
	_lastUsed = std::chrono::steady_clock::now();
}

bool YouTubeChatConnection::IsFor(const YouTubeConnection &connection,
				  const std::string &liveChatId) const
{
	return _channelId == connection.GetChannelID() &&
	       _liveChatId == liveChatId;
}

bool YouTubeChatConnection::IsUnused() const
{
	return std::chrono::steady_clock::now() - _lastUsed.load() >
	       unusedTimeout;
}

void YouTubeChatConnection::Run()
{
	while (!_stop) {
		if (IsUnused()) {
			// Skip messages sent while unused
			_pageToken.clear();
			_startTime = std::chrono::system_clock::now();
			Wait(unusedCheckInterval);
			continue;
		}

		auto connection = _connection.lock();
		if (!connection) {
			return;
		}

		if (connection->RequestsArePaused()) {
			connection.reset();
			Wait(retryDelay);
			continue;
		}

		const auto start = std::chrono::steady_clock::now();
		const auto result = Stream(*connection);
		connection.reset();

		switch (result) {
		case StreamResult::RECONNECT: {
			const auto elapsed =
				std::chrono::steady_clock::now() - start;
			if (elapsed < minStreamInterval) {
				Wait(std::chrono::duration_cast<
					std::chrono::milliseconds>(
					minStreamInterval - elapsed));
			}
			break;
		}
		case StreamResult::RETRY_LATER:
			Wait(retryDelay);
			break;
		case StreamResult::STOP:
			return;
		}
	}
}

YouTubeChatConnection::StreamResult
YouTubeChatConnection::Stream(YouTubeConnection &connection)
{
	const auto accessToken = connection.GetAccessToken();
	if (!accessToken) {
		return StreamResult::RETRY_LATER;
	}

	httplib::Client client(chatHost);
	client.set_read_timeout(readTimeout);
	{
		std::lock_guard<std::mutex> lock(_mutex);
		if (_stop) {
			return StreamResult::STOP;
		}
		_activeClient = &client;
	}

	httplib::Params params{{"liveChatId", _liveChatId},
			       {"part", "id"},
			       {"part", "snippet"},
			       {"part", "authorDetails"}};
	if (!_pageToken.empty()) {
		params.emplace("pageToken", _pageToken);
	}
	const auto path = httplib::append_query_params(chatStreamPath, params);
	const httplib::Headers headers{
		{"Authorization", "Bearer " + *accessToken}};

	// The first stream starts with old messages
	const bool skipHistory = _pageToken.empty();
	bool chatIsOffline = false;
	int status = 0;
	std::string errorBody;
	JsonObjectSplitter splitter;

	vblog(LOG_INFO, "opening YouTube chat stream for %s",
	      _liveChatId.c_str());
	const auto response = client.Get(
		path, headers,
		[&status](const httplib::Response &response) {
			status = response.status;
			return true;
		},
		[&](const char *data, size_t size) {
			if (status != 200) {
				errorBody.append(data, size);
				return !_stop;
			}
			splitter.Feed(data, size, [&](const std::string &json) {
				HandleResponse(json, skipHistory,
					       chatIsOffline);
			});
			return !_stop.load();
		});

	{
		std::lock_guard<std::mutex> lock(_mutex);
		_activeClient = nullptr;
	}

	if (_stop) {
		return StreamResult::STOP;
	}

	if (status == 200) {
		if (chatIsOffline) {
			blog(LOG_INFO, "YouTube live chat %s is offline",
			     _liveChatId.c_str());
			return StreamResult::STOP;
		}
		return StreamResult::RECONNECT;
	}

	if (status == 0) {
		blog(LOG_WARNING, "YouTube chat stream failed: %s",
		     httplib::to_string(response.error()).c_str());
		return StreamResult::RETRY_LATER;
	}

	return HandleError(connection, status, errorBody);
}

static std::string getErrorReason(const std::string &body)
{
	const auto json = nlohmann::json::parse(body, nullptr, false);
	if (json.is_discarded()) {
		return "";
	}

	const auto error = json.find("error");
	if (error == json.end() || !error->is_object()) {
		return "";
	}
	const auto errors = error->find("errors");
	if (errors == error->end() || !errors->is_array() || errors->empty()) {
		return "";
	}
	return errors->at(0).value("reason", "");
}

YouTubeChatConnection::StreamResult
YouTubeChatConnection::HandleError(YouTubeConnection &connection, int status,
				   const std::string &body)
{
	const auto reason = getErrorReason(body);
	blog(LOG_WARNING, "YouTube chat stream failed: %d %s", status,
	     reason.c_str());
	vblog(LOG_INFO, "YouTube API error response: %s", body.c_str());

	if (status == 401) {
		connection.GetAccessToken(true);
		return StreamResult::RETRY_LATER;
	}

	if (reason == "pageTokenInvalid") {
		_pageToken.clear();
		return StreamResult::RETRY_LATER;
	}

	if (reason == "liveChatEnded" || reason == "liveChatDisabled" ||
	    reason == "liveChatNotFound" || reason == "forbidden") {
		return StreamResult::STOP;
	}

	PauseRequestsIfQuotaExceeded(connection, reason);
	return StreamResult::RETRY_LATER;
}

static bool
wasPublishedBefore(const std::string &publishedAt,
		   const std::chrono::system_clock::time_point &time)
{
	const auto published = QDateTime::fromString(
		QString::fromStdString(publishedAt), Qt::ISODateWithMs);
	if (!published.isValid()) {
		return false;
	}
	const auto msSinceEpoch =
		std::chrono::duration_cast<std::chrono::milliseconds>(
			time.time_since_epoch())
			.count();
	return published.toMSecsSinceEpoch() < msSinceEpoch;
}

static std::string getString(const nlohmann::json &json, const char *key)
{
	const auto it = json.find(key);
	if (it == json.end() || !it->is_string()) {
		return "";
	}
	return it->get<std::string>();
}

static bool getBool(const nlohmann::json &json, const char *key)
{
	const auto it = json.find(key);
	return it != json.end() && it->is_boolean() && it->get<bool>();
}

static YouTubeChatMessage parseChatMessage(const nlohmann::json &item)
{
	static const nlohmann::json empty = nlohmann::json::object();
	const auto snippetIt = item.find("snippet");
	const auto &snippet = snippetIt != item.end() && snippetIt->is_object()
				      ? *snippetIt
				      : empty;
	const auto authorIt = item.find("authorDetails");
	const auto &author = authorIt != item.end() && authorIt->is_object()
				     ? *authorIt
				     : empty;

	YouTubeChatMessage message;
	message.id = getString(item, "id");
	message.type = getString(snippet, "type");
	message.message = getString(snippet, "displayMessage");
	const auto details = snippet.find("textMessageDetails");
	if (details != snippet.end() && details->is_object()) {
		message.message = getString(*details, "messageText");
	}
	message.publishedAt = getString(snippet, "publishedAt");
	message.authorChannelId = getString(author, "channelId");
	message.authorName = getString(author, "displayName");
	message.authorIsOwner = getBool(author, "isChatOwner");
	message.authorIsModerator = getBool(author, "isChatModerator");
	message.authorIsMember = getBool(author, "isChatSponsor");
	message.authorIsVerified = getBool(author, "isVerified");
	return message;
}

void YouTubeChatConnection::HandleResponse(const std::string &json,
					   bool skipHistory,
					   bool &chatIsOffline)
{
	const auto response = nlohmann::json::parse(json, nullptr, false);
	if (response.is_discarded() || !response.is_object()) {
		vblog(LOG_INFO, "ignoring invalid YouTube chat response: %s",
		      json.c_str());
		return;
	}

	const auto pageToken = getString(response, "nextPageToken");
	if (!pageToken.empty()) {
		_pageToken = pageToken;
	}
	if (!getString(response, "offlineAt").empty()) {
		chatIsOffline = true;
	}

	const auto items = response.find("items");
	if (items == response.end() || !items->is_array()) {
		return;
	}

	for (const auto &item : *items) {
		if (!item.is_object()) {
			continue;
		}
		const auto message = parseChatMessage(item);
		if (skipHistory &&
		    wasPublishedBefore(message.publishedAt, _startTime)) {
			continue;
		}
		_dispatcher.DispatchMessage(message);
	}
}

void YouTubeChatConnection::Wait(std::chrono::milliseconds duration)
{
	std::unique_lock<std::mutex> lock(_mutex);
	_cv.wait_for(lock, duration, [this]() { return _stop.load(); });
}

} // namespace advss
