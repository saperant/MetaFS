#include "TestMain.hpp"

#include "core/entities/Item.hpp"
#include "core/entities/Json.hpp"
#include "core/entities/Query.hpp"

using namespace metafs;

TEST(json_parse_roundtrip) {
    std::string src =
        R"({"name":"AA.txt","size":15,"tags":["red","blue"],"meta":{"a":1}})";
    Json j = Json::parse(src);
    CHECK_EQ(j.get("name").asString(), std::string("AA.txt"));
    CHECK_EQ(j.get("size").asInt(), int64_t(15));
    CHECK_EQ(j.get("tags").array().size(), size_t(2));
    CHECK_EQ(j.get("meta").get("a").asInt(), int64_t(1));
    std::string dumped = j.dump();
    Json j2 = Json::parse(dumped);
    CHECK(j == j2);
}

TEST(json_path_access) {
    Json j = Json::parse(R"({"image":{"width":512}})");
    CHECK_EQ(j.getPath("image.width").asInt(), int64_t(512));
    j.setPath("image.height", 384);
    CHECK_EQ(j.getPath("image.height").asInt(), int64_t(384));
    j.removePath("image.height");
    CHECK(j.getPath("image.height").isNull());
}

TEST(json_merge_patch) {
    Json j = Json::parse(R"({"a":1,"b":{"c":2},"d":"x"})");
    Json patch = Json::parse(R"({"b":{"e":3},"a":null})");
    j.merge(patch);
    CHECK(j.get("a").isNull());
    CHECK_EQ(j.get("b").get("c").asInt(), int64_t(2));
    CHECK_EQ(j.get("b").get("e").asInt(), int64_t(3));
    CHECK_EQ(j.get("d").asString(), std::string("x"));
}

TEST(json_unicode_escape) {
    Json j = Json::parse(R"({"s":"caf\u00e9"})");
    CHECK_EQ(j.get("s").asString(), std::string("caf\xc3\xa9"));
    std::string dumped = j.dump();
    Json j2 = Json::parse(dumped);
    CHECK(j == j2);
}

TEST(query_eq) {
    Json meta = Json::parse(R"({"name":"AA.txt","size":15})");
    Query q = Query::parse(R"({"name":"AA.txt"})");
    CHECK(q.matches(meta));
    Query q2 = Query::parse(R"({"name":"BB.txt"})");
    CHECK(!q2.matches(meta));
}

TEST(query_operators) {
    Json meta = Json::parse(
        R"({"name":"photo.jpg","mime":"image/jpeg","image":{"width":512}})");
    CHECK(Query::parse(R"({"size":{"$gt":10}})").matches(meta) == false);
    CHECK(Query::parse(R"({"image.width":{"$gt":500}})").matches(meta));
    CHECK(Query::parse(
               R"({"image.width":{"$gte":500,"$lte":1000}})")
               .matches(meta));
    CHECK(Query::parse(R"({"missing":{"$exists":0}})").matches(meta));
    CHECK(!Query::parse(R"({"missing":{"$exists":1}})").matches(meta));
    CHECK(Query::parse(R"({"mime":{"$ne":"text/plain"}})").matches(meta));
    CHECK(Query::parse(R"({"$and":[{"mime":"image/jpeg"},{"image.width":{"$gt":100}}]})").matches(meta));
    CHECK(Query::parse(R"({"$or":[{"mime":"text/plain"},{"image.width":{"$gt":100}}]})").matches(meta));
    CHECK(Query::parse(R"({"$not":{"mime":"text/plain"}})").matches(meta));
}

TEST(query_regex) {
    Json meta = Json::parse(R"({"name":"Sherlock.txt"})");
    CHECK(Query::parse(R"({"name":{"$regex":"sherlock","$options":"i"}})")
               .matches(meta));
    CHECK(!Query::parse(R"({"name":{"$regex":"^sherlock"}})").matches(meta));
}

TEST(query_rejects_unknown_operator) {
    Json meta = Json::parse(R"({"a":1})");
    bool threw = false;
    try {
        bool r = Query::parse(R"({"a":{"$bogus":1}})").matches(meta);
        (void)r;
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(item_tags) {
    Json meta = Json::makeObject();
    meta.set("name", "x.jpg");
    Item item(meta);
    item.addTag("red");
    item.addTag("blue");
    item.addTag("red");  // duplicate ignored
    CHECK_EQ(item.tags().array().size(), size_t(2));
    item.removeTag("red");
    CHECK_EQ(item.tags().array().size(), size_t(1));
    CHECK_EQ(item.tags().array()[0].asString(), std::string("blue"));
}

TEST(json_dump_escapes_and_control_characters) {
    Json j = Json::makeObject();
    j.set("esc", std::string("quote\" back\\slash \b\f\n\r\t end"));
    j.set("ctrl", std::string("a" "\x01" "b"));
    j.set("nul", Json());  // null
    j.set("flag", true);   // bool
    j.set("frac", 1.5);    // non-integer number
    std::string dumped = j.dump();
    Json back = Json::parse(dumped);
    CHECK(back == j);
    CHECK(dumped.find("\\u0001") != std::string::npos);
    CHECK(dumped.find("\\\"") != std::string::npos);
    CHECK(dumped.find("\\\\") != std::string::npos);
    CHECK(dumped.find("\\n") != std::string::npos);
    CHECK(dumped.find("1.5") != std::string::npos);
    CHECK(dumped.find("true") != std::string::npos);
    CHECK(dumped.find("null") != std::string::npos);
}

TEST(json_parse_error_paths) {
    auto throws = [](const char* text) {
        try {
            Json::parse(text);
            return false;
        } catch (...) {
            return true;
        }
    };
    CHECK(throws("[1,2"));                  // truncated array
    CHECK(throws("{\"s\":\"abc"));         // unterminated string
    CHECK(throws("{\"s\":\"a\\"));         // unterminated escape
    CHECK(throws("{\"s\":\"\\q\"}"));       // unknown escape
    CHECK(throws("{\"s\":\"\\u00\"}"));     // short unicode escape
    CHECK(throws("{\"s\":\"\\uZZZZ\"}"));   // bad unicode hex
    CHECK(throws("{\"a\":tru}"));           // bad literal
    // one-, two- and three-byte unicode escapes decode to UTF-8
    CHECK_EQ(Json::parse(R"({"s":"A"})").get("s").asString(),
             std::string("A"));
    CHECK_EQ(Json::parse(R"({"s":"caf\u00e9 z\u00e9ro"})").get("s").asString(),
             std::string("caf\xc3\xa9 z\xc3\xa9ro"));
    CHECK_EQ(Json::parse(R"({"s":"\u20ac"})").get("s").asString(),
             std::string("\xe2\x82\xac"));
}

TEST(query_boolean_logic_operators) {
    Json meta = Json::parse(R"({"size":15,"name":"a.txt"})");
    CHECK(Query::parse(R"({"$and":[{"size":15},{"name":"a.txt"}]})")
               .matches(meta));
    CHECK(!Query::parse(R"({"$and":[{"size":15},{"name":"z"}]})")
                .matches(meta));
    CHECK(Query::parse(R"({"$or":[{"size":1},{"name":"a.txt"}]})")
               .matches(meta));
    CHECK(!Query::parse(R"({"$or":[{"size":1},{"name":"z"}]})")
                .matches(meta));
    CHECK(Query::parse(R"({"$nor":[{"size":1}]})").matches(meta));
    CHECK(!Query::parse(R"({"$nor":[{"size":15}]})").matches(meta));
    CHECK(Query::parse(R"({"$not":{"size":1}})").matches(meta));
    CHECK(!Query::parse(R"({"$not":{"size":15}})").matches(meta));

    auto throws = [&meta](const char* q) {
        try {
            Query::parse(q).matches(meta);
            return false;
        } catch (const Error&) {
            return true;
        }
    };
    CHECK(throws("[1,2]"));                 // query must be an object
    CHECK(throws("{\"$and\":{\"size\":15}}"));   // $and requires an array
    CHECK(throws("{\"$or\":{\"size\":15}}"));    // $or requires an array
    CHECK(throws("{\"$nor\":{\"size\":15}}"));   // $nor requires an array
    CHECK(throws("{\"$bogus\":{\"size\":15}}"));  // unknown operator
    CHECK(throws("{\"$exists\":true}"));    // misplaced operator
    CHECK(throws("{\"size\":{\"$bogus\":1}}"));  // unknown comparison op
}

TEST(query_exists_in_and_array_containment) {
    Json meta = Json::parse(R"({"size":15,"tags":["red","blue"]})");
    CHECK(Query::parse(R"({"size":{"$exists":true}})").matches(meta));
    CHECK(Query::parse(R"({"missing":{"$exists":false}})").matches(meta));
    CHECK(!Query::parse(R"({"size":{"$exists":false}})").matches(meta));
    CHECK(Query::parse(R"({"size":{"$in":[15,20]}})").matches(meta));
    CHECK(!Query::parse(R"({"size":{"$in":[1,2]}})").matches(meta));
    bool threw = false;
    try {
        Query::parse(R"({"size":{"$in":15}})").matches(meta);
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
    // scalar condition against an array value: containment
    CHECK(Query::parse(R"({"tags":"red"})").matches(meta));
    CHECK(!Query::parse(R"({"tags":"green"})").matches(meta));
    // regex never matches a missing key
    CHECK(!Query::parse(R"({"missing":{"$regex":"x"}})").matches(meta));
}

TEST(query_type_coercion_in_comparisons) {
    Json meta =
        Json::parse(R"({"size":15,"year":"2024","flag":true,"empty":null})");
    // number == numeric string, in both directions
    CHECK(Query::parse(R"({"size":"15"})").matches(meta));
    CHECK(Query::parse(R"({"year":2024})").matches(meta));
    // non-numeric strings never equal a number (and must not throw)
    CHECK(!Query::parse(R"({"size":"abc"})").matches(meta));
    CHECK(!Query::parse(R"({"year":"abc"})").matches(meta));
    // null and bool comparisons
    CHECK(Query::parse(R"({"empty":{"$gte":null}})").matches(meta));
    CHECK(Query::parse(R"({"empty":{"$lte":null}})").matches(meta));
    CHECK(Query::parse(R"({"flag":{"$gte":false}})").matches(meta));
    CHECK(Query::parse(R"({"flag":{"$lte":true}})").matches(meta));
    CHECK(Query::parse(R"({"flag":{"$lt":true}})").matches(meta) == false);
    // string vs number comparison coerces the string
    CHECK(Query::parse(R"({"year":{"$gt":"100"}})").matches(meta));
    CHECK(Query::parse(R"({"year":{"$lt":"3000"}})").matches(meta));
    CHECK(Query::parse(R"({"year":{"$gt":"3000"}})").matches(meta) == false);
}

int main() { return metatest::runAll("entities"); }
