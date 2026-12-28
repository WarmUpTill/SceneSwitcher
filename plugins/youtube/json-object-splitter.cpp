#include "json-object-splitter.hpp"

namespace advss {

void JsonObjectSplitter::Feed(
	const char *data, size_t size,
	const std::function<void(const std::string &)> &onObject)
{
	for (size_t i = 0; i < size; i++) {
		const char c = data[i];
		if (_depth == 0) {
			if (c == '{') {
				_depth = 1;
				_current = c;
			}
			continue;
		}

		_current += c;

		if (_inString) {
			if (_escaped) {
				_escaped = false;
			} else if (c == '\\') {
				_escaped = true;
			} else if (c == '"') {
				_inString = false;
			}
			continue;
		}

		if (c == '"') {
			_inString = true;
		} else if (c == '{') {
			_depth++;
		} else if (c == '}') {
			_depth--;
			if (_depth == 0) {
				onObject(_current);
				_current.clear();
			}
		}
	}
}

} // namespace advss
