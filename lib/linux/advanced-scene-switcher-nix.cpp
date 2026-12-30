#include "platform-funcs.hpp"

#include "log-helper.hpp"
#include "obs-module-helper.hpp"
#include "plugin-state-helpers.hpp"
#include "ui-helpers.hpp"

#include <obs-frontend-api.h>
#include <QCheckBox>
#include <QFontDatabase>
#include <QGridLayout>
#include <QLineEdit>
#include <QMessageBox>

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/scrnsaver.h>
#undef Bool
#undef CursorShape
#undef Expose
#undef KeyPress
#undef KeyRelease
#undef FocusIn
#undef FocusOut
#undef FontChange
#undef None
#undef Status
#undef Unsorted
#include <util/platform.h>
#include <vector>
#include <thread>
#include <unordered_map>
#include <QStringList>
#include <QRegularExpression>
#include <QLibrary>
#include <fstream>
#include <sstream>
#include <climits>
#include <dirent.h>
#include <unistd.h>
#include "gnome-helpers.h"
#include "kwin-helpers.h"

namespace advss {

static Display *xdisplay = 0;

static QLibrary *libXssHandle = nullptr;
typedef XScreenSaverInfo *(*XScreenSaverAllocInfoFunc)();
typedef int (*XScreenSaverQueryInfoFunc)(Display *, Window, XScreenSaverInfo *);
static XScreenSaverAllocInfoFunc allocSSFunc = nullptr;
static XScreenSaverQueryInfoFunc querySSFunc = nullptr;
bool canGetIdleTime = false;

static bool KWin = false;
static FocusNotifier notifier;
static QString KWinScriptObjectPath;

static bool GnomeWayland = false;

Display *disp()
{
	if (!xdisplay) {
		xdisplay = XOpenDisplay(NULL);
	}

	return xdisplay;
}

void cleanupDisplay()
{
	if (!xdisplay) {
		return;
	}

	XCloseDisplay(xdisplay);
	xdisplay = 0;
}

static bool ewmhIsSupported()
{
	Display *display = disp();
	if (!display) {
		return false;
	}
	auto window = DefaultRootWindow(display);
	if (!window) {
		return false;
	}

	Atom netSupportingWmCheck =
		XInternAtom(display, "_NET_SUPPORTING_WM_CHECK", true);
	Atom actualType;
	int format = 0;
	unsigned long num = 0, bytes = 0;
	unsigned char *data = NULL;
	Window ewmhWindow = 0;

	int status = XGetWindowProperty(display, window, netSupportingWmCheck,
					0L, 1L, false, XA_WINDOW, &actualType,
					&format, &num, &bytes, &data);

	if (status == Success) {
		if (num > 0) {
			ewmhWindow = ((Window *)data)[0];
		}
		if (data) {
			XFree(data);
			data = NULL;
		}
	}

	if (ewmhWindow) {
		status = XGetWindowProperty(display, ewmhWindow,
					    netSupportingWmCheck, 0L, 1L, false,
					    XA_WINDOW, &actualType, &format,
					    &num, &bytes, &data);
		if (status != Success || num == 0 ||
		    ewmhWindow != ((Window *)data)[0]) {
			ewmhWindow = 0;
		}
		if (status == Success && data) {
			XFree(data);
		}
	}
	return ewmhWindow != 0;
}

static QStringList getStates(Window window)
{
	QStringList states;
	if (!window || !ewmhIsSupported()) {
		return states;
	}

	Atom wmState = XInternAtom(disp(), "_NET_WM_STATE", true), type;
	int format;
	unsigned long num, bytes;
	unsigned char *data;

	int status = XGetWindowProperty(disp(), window, wmState, 0, ~0L, false,
					AnyPropertyType, &type, &format, &num,
					&bytes, &data);

	if (status == Success) {
		for (unsigned long i = 0; i < num; i++) {
			states.append(QString(
				XGetAtomName(disp(), ((Atom *)data)[i])));
		}
		XFree(data);
	}

	return states;
}

static std::vector<Window> getTopLevelWindows()
{
	std::vector<Window> res;
	if (!ewmhIsSupported()) {
		return res;
	}

	Atom netClList = XInternAtom(disp(), "_NET_CLIENT_LIST", true);
	Atom actualType;
	int format;
	unsigned long num, bytes;
	Window *data = 0;

	for (int i = 0; i < ScreenCount(disp()); ++i) {
		Window rootWindow = RootWindow(disp(), i);
		if (!rootWindow) {
			continue;
		}

		int status = XGetWindowProperty(disp(), rootWindow, netClList,
						0L, ~0L, false, AnyPropertyType,
						&actualType, &format, &num,
						&bytes, (uint8_t **)&data);

		if (status != Success) {
			continue;
		}

		for (unsigned long i = 0; i < num; ++i) {
			res.emplace_back(data[i]);
		}

		XFree(data);
	}

	return res;
}

std::string getWindowName(Window window)
{
	auto display = disp();
	if (!display || !window) {
		return "";
	}
	std::string windowTitle;
	char *name;
	int status = XFetchName(display, window, &name);
	if (status >= Success && name != nullptr) {
		std::string str(name);
		windowTitle = str;
		XFree(name);
	} else {
		XTextProperty xtp_new_name;
		if (XGetWMName(display, window, &xtp_new_name) != 0 &&
		    xtp_new_name.value != nullptr) {
			std::string str((const char *)xtp_new_name.value);
			windowTitle = str;
			XFree(xtp_new_name.value);
		}
	}

	return windowTitle;
}

static std::vector<WindowInfo>
convertGnomeWindows(const std::vector<GnomeWindow> &windows)
{
	std::vector<WindowInfo> result;
	result.reserve(windows.size());
	for (const auto &window : windows) {
		if (window.title.empty()) {
			continue;
		}
		WindowInfo info;
		info.title = window.title;
		info.focused = window.focused;
		info.fullscreen = window.fullscreen;
		info.maximized = window.maximized;
		info.x = window.x;
		info.y = window.y;
		info.width = window.width;
		info.height = window.height;
		result.emplace_back(std::move(info));
	}
	return result;
}

std::vector<WindowInfo> GetWindows(const WindowQueryOptions &options)
{
	if (GnomeWayland) {
		const auto windows =
			getGnomeWindows(options.geometry || options.maximized);
		if (windows) {
			return convertGnomeWindows(*windows);
		}
	}

	const std::string foregroundTitle = GetCurrentWindowTitle();
	const auto topLevel = getTopLevelWindows();
	auto display = disp();

	std::vector<WindowInfo> result;
	result.reserve(topLevel.size());

	for (auto window : topLevel) {
		auto name = getWindowName(window);
		if (name.empty()) {
			continue;
		}

		WindowInfo info;
		info.title = name;

		if (options.focus) {
			info.focused = (name == foregroundTitle);
		}

		if (options.fullscreen || options.maximized) {
			QStringList states = getStates(window);
			if (options.fullscreen) {
				info.fullscreen = states.contains(
					"_NET_WM_STATE_FULLSCREEN");
			}
			if (options.maximized) {
				info.maximized =
					states.contains(
						"_NET_WM_STATE_MAXIMIZED_VERT") &&
					states.contains(
						"_NET_WM_STATE_MAXIMIZED_HORZ");
			}
		}

		if (options.geometry && display) {
			XWindowAttributes attrs;
			if (XGetWindowAttributes(display, window, &attrs)) {
				int x = 0;
				int y = 0;
				Window child;
				XTranslateCoordinates(
					display, window,
					DefaultRootWindow(display), 0, 0, &x,
					&y, &child);
				info.x = x;
				info.y = y;
				info.width = attrs.width;
				info.height = attrs.height;
			}
		}

		// windowClass and text not implemented on Linux
		result.emplace_back(std::move(info));
	}

	// When KWin compat is active, native Wayland windows are not tracked by
	// X11 and therefore do not appear in the list above. Merge in any window
	// reported by KWin that is not already present (matched by title) so that
	// title and focus conditions work for native Wayland windows.
	if (KWin) {
		for (const auto &[pid, title] :
		     FocusNotifier::getWindowList()) {
			bool found = false;
			for (const auto &info : result) {
				if (info.title == title) {
					found = true;
					break;
				}
			}
			if (!found) {
				WindowInfo waylandWindow;
				waylandWindow.title = title;
				waylandWindow.focused =
					(title == foregroundTitle);
				result.emplace_back(std::move(waylandWindow));
			}
		}
	}

	return result;
}

static GnomeWindow
getFocusedGnomeWindow(const std::vector<GnomeWindow> &windows)
{
	for (const auto &window : windows) {
		if (window.focused) {
			return window;
		}
	}
	return {};
}

int getActiveWindow(Window *&window)
{
	if (!ewmhIsSupported()) {
		return -1;
	}

	Atom active = XInternAtom(disp(), "_NET_ACTIVE_WINDOW", true);
	Atom actualType;
	int format;
	unsigned long num, bytes;

	auto rootWindow = DefaultRootWindow(disp());
	if (!rootWindow) {
		return -2;
	}

	return XGetWindowProperty(disp(), rootWindow, active, 0L, ~0L, false,
				  AnyPropertyType, &actualType, &format, &num,
				  &bytes, (uint8_t **)&window);
}

std::string GetCurrentWindowTitle()
{
	if (KWin) {
		return FocusNotifier::getActiveWindowTitle();
	}
	if (GnomeWayland) {
		if (const auto windows = getGnomeWindows()) {
			return getFocusedGnomeWindow(*windows).title;
		}
	}

	Window *data = 0;
	if (getActiveWindow(data) != Success || !data) {
		return {};
	}
	if (!data[0]) {
		XFree(data);
		return {};
	}

	auto name = getWindowName(data[0]);
	XFree(data);
	return name;
}

long getForegroundProcessPid()
{
	if (KWin) {
		return FocusNotifier::getActiveWindowPID();
	}
	if (GnomeWayland) {
		if (const auto windows = getGnomeWindows()) {
			return getFocusedGnomeWindow(*windows).pid;
		}
	}

	Window *window;
	if (getActiveWindow(window) != Success || !window || !*window) {
		return -1;
	}
	Atom atom, actual_type;
	int actual_format;
	unsigned long nitems;
	unsigned long bytes_after;
	unsigned char *prop;
	long long pid;
	atom = XInternAtom(disp(), "_NET_WM_PID", True);
	auto status = XGetWindowProperty(disp(), *window, atom, 0, 1024, False,
					 XA_CARDINAL, &actual_type,
					 &actual_format, &nitems, &bytes_after,
					 &prop);
	XFree(window);
	if (status != 0) {
		return -2;
	}
	if (!prop) {
		return -3;
	}

	pid = *((long *)prop);
	XFree(prop);

	return pid;
}

std::string getProcNameFromPid(long pid)
{
	std::string path = "/proc/" + std::to_string(pid) + "/comm";
	std::ifstream t(path);
	std::stringstream buffer;
	buffer << t.rdbuf();
	std::string name = buffer.str();
	if (!name.empty() && name[name.length() - 1] == '\n') {
		name.erase(name.length() - 1);
	}
	return name;
}

std::string GetForegroundProcessName()
{
	auto pid = getForegroundProcessPid();
	return getProcNameFromPid(pid);
}

static std::string getProcessPathFromPid(long pid)
{
	std::string linkPath = "/proc/" + std::to_string(pid) + "/exe";
	char buf[PATH_MAX];
	ssize_t len = readlink(linkPath.c_str(), buf, sizeof(buf) - 1);
	if (len <= 0) {
		return {};
	}
	buf[len] = '\0';
	return buf;
}

std::string GetForegroundProcessPath()
{
	auto pid = getForegroundProcessPid();
	if (pid <= 0) {
		return {};
	}
	return getProcessPathFromPid(pid);
}

static std::vector<long> getPids()
{
	std::vector<long> pids;
	DIR *procDir = opendir("/proc");
	if (!procDir) {
		return pids;
	}

	struct dirent *entry;
	while ((entry = readdir(procDir)) != nullptr) {
		bool isPid = (entry->d_name[0] != '\0');
		for (const char *c = entry->d_name; *c; c++) {
			if (!isdigit(*c)) {
				isPid = false;
				break;
			}
		}
		if (isPid) {
			pids.emplace_back(std::stol(entry->d_name));
		}
	}
	closedir(procDir);
	return pids;
}

QStringList GetProcessList()
{
	QStringList processes;
	for (const auto pid : getPids()) {
		const auto name =
			QString::fromStdString(getProcNameFromPid(pid));
		if (!name.isEmpty() && !processes.contains(name)) {
			processes << name;
		}
	}
	return processes;
}

QStringList GetProcessPathsFromName(const QString &name)
{
	QStringList paths;
	const std::string nameStr = name.toStdString();
	for (const auto pid : getPids()) {
		if (getProcNameFromPid(pid) != nameStr) {
			continue;
		}

		std::string path = getProcessPathFromPid(pid);
		if (path.empty()) {
			continue;
		}
		QString qPath = QString::fromStdString(path);
		if (!paths.contains(qPath)) {
			paths.append(qPath);
		}
	}
	return paths;
}

bool IsInFocus(const QString &executable)
{
	const auto current = GetForegroundProcessName();

	// True if executable switch equals current window
	bool equals = (executable.toStdString() == current);
	// True if executable switch matches current window
	bool matches = QString::fromStdString(current).contains(
		QRegularExpression(executable));

	return (equals || matches);
}

int SecondsSinceLastInput()
{
	if (!canGetIdleTime) {
		return 0;
	}

	auto display = disp();
	if (!display) {
		return 0;
	}

	auto window = DefaultRootWindow(display);
	if (!window) {
		return 0;
	}

	time_t idle_time;
	auto mit_info = allocSSFunc();

	auto status = querySSFunc(display, window, mit_info);
	idle_time = (mit_info->idle) / 1000;
	XFree(mit_info);

	return status != 0 ? idle_time : 0;
}

static void initXss()
{
	libXssHandle = new QLibrary("libXss", nullptr);
	allocSSFunc = (XScreenSaverAllocInfoFunc)libXssHandle->resolve(
		"XScreenSaverAllocInfo");
	querySSFunc = (XScreenSaverQueryInfoFunc)libXssHandle->resolve(
		"XScreenSaverQueryInfo");
	int _;
	canGetIdleTime = allocSSFunc && querySSFunc &&
			 XQueryExtension(disp(), ScreenSaverName, &_, &_, &_);
}

int ignoreXerror(Display *d, XErrorEvent *e)
{
	return 0;
}

static bool warnAboutWindowDetectionUnavailable = true;

static bool setupWindowDetectionWarningPersistence = []() {
	AddSaveStep([](obs_data_t *obj) {
		obs_data_set_bool(obj, "warnAboutFlatpakWindowDetection",
				  warnAboutWindowDetectionUnavailable);
	});
	AddLoadStep([](obs_data_t *obj) {
		obs_data_set_default_bool(
			obj, "warnAboutFlatpakWindowDetection", true);
		warnAboutWindowDetectionUnavailable = obs_data_get_bool(
			obj, "warnAboutFlatpakWindowDetection");
	});
	return true;
}();

static void showWindowDetectionWarning(const char *messageId,
				       const char *command)
{
	auto mainWindow =
		static_cast<QWidget *>(obs_frontend_get_main_window());
	QMessageBox msgBox(QMessageBox::Warning,
			   obs_module_text("AdvSceneSwitcher.pluginName"),
			   obs_module_text(messageId), QMessageBox::Ok,
			   mainWindow);

	if (command) {
		auto commandLineEdit = new QLineEdit(command, &msgBox);
		commandLineEdit->setReadOnly(true);
		commandLineEdit->setFont(
			QFontDatabase::systemFont(QFontDatabase::FixedFont));
		commandLineEdit->setCursorPosition(0);
		auto layout = qobject_cast<QGridLayout *>(msgBox.layout());
		if (layout) {
			layout->addWidget(commandLineEdit, layout->rowCount(),
					  0, 1, layout->columnCount());
		}
	}

	auto checkbox = new QCheckBox(obs_module_text(
		"AdvSceneSwitcher.flatpakWindowDetectionWarning.doNotShowAgain"));
	msgBox.setCheckBox(checkbox);
	msgBox.exec();
	warnAboutWindowDetectionUnavailable = !checkbox->isChecked();
}

static void checkGnomeWindowDetection()
{
	// Delay the check as the extension might not be loaded yet if OBS is
	// started automatically on login
	AddFinishedLoadingStep([]() {
		if (getGnomeWindows()) {
			blog(LOG_INFO,
			     "using GNOME \"Window Calls\" extension");
			return;
		}

		blog(LOG_WARNING,
		     "window detection limited to XWayland windows: GNOME "
		     "\"Window Calls\" extension is not available");

		if (!warnAboutWindowDetectionUnavailable) {
			return;
		}
		if (qEnvironmentVariableIsSet("FLATPAK_ID")) {
			showWindowDetectionWarning(
				"AdvSceneSwitcher.gnome.flatpakExtensionWarning",
				"flatpak override --user --talk-name=org.gnome.Shell com.obsproject.Studio");
			return;
		}
		showWindowDetectionWarning(
			"AdvSceneSwitcher.gnome.extensionWarning",
			"https://extensions.gnome.org/extension/4724/window-calls/");
	});
}

static void handleWindowDetectionUnavailable(bool hasX11)
{
	if (GnomeWayland) {
		checkGnomeWindowDetection();
		return;
	}

	if (hasX11 || KWin) {
		return;
	}

	if (!qEnvironmentVariableIsSet("FLATPAK_ID")) {
		return;
	}

	const bool onKDE = qEnvironmentVariable("XDG_CURRENT_DESKTOP")
				   .contains("KDE", Qt::CaseInsensitive);
	const char *messageId =
		onKDE ? "AdvSceneSwitcher.kwin.flatpakPermissionWarning"
		      : "AdvSceneSwitcher.wayland.flatpakPermissionWarning";
	const char *command =
		onKDE ? "flatpak override --user --talk-name=org.kde.KWin com.obsproject.Studio"
		      : nullptr;

	blog(LOG_WARNING,
	     "window detection unavailable: OBS Flatpak sandbox has no X11 "
	     "access on this Wayland session and %s",
	     onKDE ? "the KWin D-Bus compat call was blocked (missing "
		     "'org.kde.KWin' talk-name permission)"
		   : "no compatible native Wayland integration exists for "
		     "this desktop");

	AddFinishedLoadingStep([messageId, command]() {
		if (!warnAboutWindowDetectionUnavailable) {
			return;
		}
		showWindowDetectionWarning(messageId, command);
	});
}

void PlatformInit()
{
	const bool kwinAvailable = isKWinAvailable();
	KWin = kwinAvailable && registerKWinDBusListener(&notifier) &&
	       startKWinScript(KWinScriptObjectPath);
	if (KWin) {
		blog(LOG_INFO, "using KWin compat");
	} else {
		blog(LOG_INFO, "not using KWin compat");
	}
	GnomeWayland = !KWin && isGnomeWaylandSession();

	auto display = disp();
	handleWindowDetectionUnavailable(display != nullptr);
	if (!display) {
		return;
	}

	initXss();
	XSetErrorHandler(ignoreXerror);
}

static void cleanupHelper(QLibrary *lib)
{
	if (lib) {
		delete lib;
		lib = nullptr;
	}
}

void PlatformCleanup()
{
	cleanupHelper(libXssHandle);
	cleanupDisplay();
	XSetErrorHandler(NULL);
	if (KWin && !KWinScriptObjectPath.isEmpty())
		stopKWinScript(KWinScriptObjectPath);
}

} // namespace advss
