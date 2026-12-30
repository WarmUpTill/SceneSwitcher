#include "gnome-helpers.h"

#include <chrono>
#include <mutex>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtDBus/QDBusConnection>
#include <QtDBus/QDBusMessage>
#include <QtDBus/QDBusPendingCall>
#include <QtDBus/QDBusPendingReply>

namespace advss {

static constexpr int dbusTimeoutMs = 500;

// Multiple conditions query the windows in quick succession, so avoid
// repeatedly calling into GNOME Shell for each of them
static constexpr std::chrono::milliseconds cacheDuration(100);
static constexpr std::chrono::milliseconds retryDelay(1000);

static QDBusPendingCall callWindowCalls(const QString &method,
					const QVariantList &args = {})
{
	auto message = QDBusMessage::createMethodCall(
		"org.gnome.Shell", "/org/gnome/Shell/Extensions/Windows",
		"org.gnome.Shell.Extensions.Windows", method);
	message.setArguments(args);
	message.setAutoStartService(false);
	return QDBusConnection::sessionBus().asyncCall(message, dbusTimeoutMs);
}

static std::optional<QJsonDocument> getJsonReply(const QDBusPendingCall &call)
{
	QDBusPendingReply<QString> reply = call;
	reply.waitForFinished();
	if (reply.isError()) {
		return {};
	}
	const auto json = QJsonDocument::fromJson(reply.value().toUtf8());
	if (json.isNull()) {
		return {};
	}
	return json;
}

static std::optional<std::vector<GnomeWindow>> queryWindows()
{
	const auto json = getJsonReply(callWindowCalls("List"));
	if (!json || !json->isArray()) {
		return {};
	}

	std::vector<GnomeWindow> windows;
	for (const auto &value : json->array()) {
		const auto obj = value.toObject();
		GnomeWindow window;
		window.id = obj["id"].toVariant().toUInt();
		window.pid = obj["pid"].toInt(-1);
		window.title = obj["title"].toString().toStdString();
		window.focused = obj["focus"].toBool();
		window.fullscreen = obj["fullscreen"].toBool();
		windows.emplace_back(std::move(window));
	}
	return windows;
}

static void queryDetails(std::vector<GnomeWindow> &windows)
{
	std::vector<QDBusPendingCall> calls;
	calls.reserve(windows.size());
	for (const auto &window : windows) {
		calls.emplace_back(callWindowCalls("Details", {window.id}));
	}

	for (size_t i = 0; i < windows.size(); i++) {
		const auto json = getJsonReply(calls[i]);
		if (!json) {
			continue;
		}
		const auto obj = json->object();
		auto &window = windows[i];
		window.maximized = obj["maximized_horizontally"].toBool() &&
				   obj["maximized_vertically"].toBool();
		window.x = obj["x"].toInt();
		window.y = obj["y"].toInt();
		window.width = obj["width"].toInt();
		window.height = obj["height"].toInt();
	}
}

bool isGnomeWaylandSession()
{
	const bool onGnome = qEnvironmentVariable("XDG_CURRENT_DESKTOP")
				     .contains("GNOME", Qt::CaseInsensitive);
	const bool onWayland = qEnvironmentVariable("XDG_SESSION_TYPE") ==
				       "wayland" ||
			       qEnvironmentVariableIsSet("WAYLAND_DISPLAY");
	return onGnome && onWayland;
}

std::optional<std::vector<GnomeWindow>> getGnomeWindows(bool details)
{
	using clock = std::chrono::steady_clock;
	static std::mutex mutex;
	static std::optional<std::vector<GnomeWindow>> windows;
	static bool hasDetails = false;
	static clock::time_point validUntil;

	std::lock_guard<std::mutex> lock(mutex);

	if (clock::now() >= validUntil) {
		windows = queryWindows();
		hasDetails = false;
		validUntil =
			clock::now() + (windows ? cacheDuration : retryDelay);
	}

	if (windows && details && !hasDetails) {
		queryDetails(*windows);
		hasDetails = true;
	}

	return windows;
}

} // namespace advss
