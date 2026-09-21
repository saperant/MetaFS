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

int main() { return metatest::runAll("entities"); }
