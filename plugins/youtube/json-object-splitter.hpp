#pragma once
#include <cstddef>
#include <functional>
#include <string>

namespace advss {

// The REST stream framing is undocumented, so accept any separator
class JsonObjectSplitter {
public:
	void Feed(const char *data, size_t size,
		  const std::function<void(const std::string &)> &onObject);

private:
	std::string _current;
	int _depth = 0;
	bool _inString = false;
	bool _escaped = false;
};

} // namespace advss
