#include "catch.hpp"

#include <json-object-splitter.hpp>

#include <string>
#include <vector>

static std::vector<std::string> split(const std::vector<std::string> &chunks)
{
	advss::JsonObjectSplitter splitter;
	std::vector<std::string> objects;
	for (const auto &chunk : chunks) {
		splitter.Feed(chunk.data(), chunk.size(),
			      [&objects](const std::string &object) {
				      objects.push_back(object);
			      });
	}
	return objects;
}

TEST_CASE("JSON array framing", "[youtube-json-object-splitter]")
{
	const auto objects = split({"[{\"a\":1}\n,{\"b\":{\"c\":[1,2]}}\n]"});
	REQUIRE(objects.size() == 2);
	REQUIRE(objects[0] == "{\"a\":1}");
	REQUIRE(objects[1] == "{\"b\":{\"c\":[1,2]}}");
}

TEST_CASE("Server-sent events framing", "[youtube-json-object-splitter]")
{
	const auto objects = split({"data: {\"a\":1}\n\ndata: {\"b\":2}\n\n"});
	REQUIRE(objects.size() == 2);
	REQUIRE(objects[0] == "{\"a\":1}");
	REQUIRE(objects[1] == "{\"b\":2}");
}

TEST_CASE("Objects split across chunks", "[youtube-json-object-splitter]")
{
	const auto objects = split({"[{\"a\":", "\"x\"}", ",{\"b\"", ":2}]"});
	REQUIRE(objects.size() == 2);
	REQUIRE(objects[0] == "{\"a\":\"x\"}");
	REQUIRE(objects[1] == "{\"b\":2}");
}

TEST_CASE("Braces and quotes in strings", "[youtube-json-object-splitter]")
{
	const auto objects = split({"{\"a\":\"}{\\\"\\\\\"}", "{\"b\":\"{\"}"});
	REQUIRE(objects.size() == 2);
	REQUIRE(objects[0] == "{\"a\":\"}{\\\"\\\\\"}");
	REQUIRE(objects[1] == "{\"b\":\"{\"}");
}
