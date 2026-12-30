#pragma once

#include <optional>
#include <string>
#include <vector>

namespace advss {

struct GnomeWindow {
	unsigned int id = 0;
	int pid = -1;
	std::string title;
	bool focused = false;
	bool fullscreen = false;

	// Only set if details were requested
	bool maximized = false;
	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
};

bool isGnomeWaylandSession();

// GNOME does not offer a window list to regular applications, so this relies on
// the "Window Calls" GNOME Shell extension.
// Returns an empty optional if the extension cannot be reached.
std::optional<std::vector<GnomeWindow>> getGnomeWindows(bool details = false);

} // namespace advss
