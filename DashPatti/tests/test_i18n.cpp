#include <doctest/doctest.h>

#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "net/json_lite.hpp"

using namespace dash;

TEST_CASE("i18n: the English and the Nepali tables have the same keys") {
    // The test may run from the repository root or from a build directory.
    const char* candidates[] = {"tools/strings.json", "../tools/strings.json",
                                "../../tools/strings.json"};
    std::ifstream in;
    for (const char* path : candidates) {
        in.open(path);
        if (in) break;
        in.clear();
    }
    REQUIRE(in);
    std::stringstream buf;
    buf << in.rdbuf();
    json::Value root = json::parse(buf.str());

    json::Object en = root.get("en").asObject();
    json::Object ne = root.get("ne").asObject();
    REQUIRE(en.size() > 40);
    CHECK(en.size() == ne.size());

    std::set<std::string> enKeys;
    for (const auto& kv : en) enKeys.insert(kv.first);
    for (const auto& kv : ne) {
        CHECK(enKeys.count(kv.first) == 1);
        CHECK(!kv.second.asString().empty());
    }
}
