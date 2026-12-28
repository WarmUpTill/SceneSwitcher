#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <message-dispatcher.hpp>
#include <mutex>
#include <string>
#include <thread>

namespace httplib {
class Client;
}

namespace advss {

class YouTubeConnection;

struct YouTubeChatMessage {
	std::string id;
	std::string type;
	std::string message;
	std::string publishedAt;
	std::string authorChannelId;
	std::string authorName;
	bool authorIsOwner = false;
	bool authorIsModerator = false;
	bool authorIsMember = false;
	bool authorIsVerified = false;
};

using YouTubeChatMessageBuffer =
	std::shared_ptr<MessageBuffer<YouTubeChatMessage>>;

class YouTubeChatConnection {
public:
	~YouTubeChatConnection();

	static std::shared_ptr<YouTubeChatConnection>
	GetChatConnection(const std::shared_ptr<YouTubeConnection> &connection,
			  const std::string &liveChatId);
	[[nodiscard]] YouTubeChatMessageBuffer RegisterForMessages();
	void KeepAlive();
	bool IsFor(const YouTubeConnection &connection,
		   const std::string &liveChatId) const;

private:
	enum class StreamResult {
		RECONNECT,
		RETRY_LATER,
		STOP,
	};

	YouTubeChatConnection(const std::shared_ptr<YouTubeConnection> &,
			      const std::string &channelId,
			      const std::string &liveChatId);

	bool IsUnused() const;
	void Run();
	StreamResult Stream(YouTubeConnection &connection);
	StreamResult HandleError(YouTubeConnection &connection, int status,
				 const std::string &body);
	void HandleResponse(const std::string &json, bool skipHistory,
			    bool &chatIsOffline);
	void Wait(std::chrono::milliseconds duration);

	static std::mutex _chatConnectionsMutex;
	static std::map<std::string, std::weak_ptr<YouTubeChatConnection>>
		_chatConnections;

	std::weak_ptr<YouTubeConnection> _connection;
	const std::string _channelId;
	const std::string _liveChatId;
	std::string _pageToken;
	std::chrono::system_clock::time_point _startTime;
	std::atomic<std::chrono::steady_clock::time_point> _lastUsed;

	MessageDispatcher<YouTubeChatMessage> _dispatcher;

	std::thread _thread;
	std::mutex _mutex;
	std::condition_variable _cv;
	std::atomic_bool _stop{false};
	httplib::Client *_activeClient = nullptr;
};

} // namespace advss
