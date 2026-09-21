#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace metafs {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json() : type_(Type::Null) {}
    Json(std::nullptr_t) : type_(Type::Null) {}
    Json(bool v) : type_(Type::Bool), bool_(v) {}
    Json(int v) : type_(Type::Number), num_(v) {}
    Json(int64_t v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(size_t v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(double v) : type_(Type::Number), num_(v) {}
    Json(const char* v) : type_(Type::String), str_(v) {}
    Json(std::string v) : type_(Type::String), str_(std::move(v)) {}

    static Json makeArray() {
        Json j;
        j.type_ = Type::Array;
        j.arr_ = std::make_shared<Array>();
        return j;
    }
    static Json makeObject() {
        Json j;
        j.type_ = Type::Object;
        j.obj_ = std::make_shared<Object>();
        return j;
    }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    bool asBool(bool dflt = false) const {
        if (type_ == Type::Bool) return bool_;
        if (type_ == Type::Number) return num_ != 0;
        return dflt;
    }
    double asNumber(double dflt = 0) const {
        return type_ == Type::Number ? num_ : dflt;
    }
    int64_t asInt(int64_t dflt = 0) const {
        if (type_ != Type::Number) return dflt;
        if (num_ >= 0) return static_cast<int64_t>(num_ + 0.5);
        return static_cast<int64_t>(num_ - 0.5);
    }
    const std::string& asString() const { return str_; }
    std::string asString(const std::string& dflt) const {
        return type_ == Type::String ? str_ : dflt;
    }

    Array& array() {
        ensure(Type::Array);
        if (!arr_) arr_ = std::make_shared<Array>();
        return *arr_;
    }
    const Array& array() const {
        static const Array empty;
        return type_ == Type::Array && arr_ ? *arr_ : empty;
    }

    Object& object() {
        ensure(Type::Object);
        if (!obj_) obj_ = std::make_shared<Object>();
        return *obj_;
    }
    const Object& object() const {
        static const Object empty;
        return type_ == Type::Object && obj_ ? *obj_ : empty;
    }

    bool contains(const std::string& key) const {
        return type_ == Type::Object && obj_ && obj_->count(key) > 0;
    }
    Json get(const std::string& key) const {
        if (type_ != Type::Object || !obj_) return Json();
        auto it = obj_->find(key);
        return it == obj_->end() ? Json() : it->second;
    }
    void set(const std::string& key, Json v) {
        ensure(Type::Object);
        if (!obj_) obj_ = std::make_shared<Object>();
        (*obj_)[key] = std::move(v);
    }
    void remove(const std::string& key) {
        if (type_ == Type::Object && obj_) obj_->erase(key);
    }

    void push(Json v) {
        ensure(Type::Array);
        if (!arr_) arr_ = std::make_shared<Array>();
        arr_->push_back(std::move(v));
    }
    size_t size() const {
        if (type_ == Type::Array && arr_) return arr_->size();
        if (type_ == Type::Object && obj_) return obj_->size();
        return 0;
    }

    // Dot-notation path access: get("image.width"), set("a.b.c", v).
    Json getPath(const std::string& dotted) const;
    void setPath(const std::string& dotted, Json v);
    void removePath(const std::string& dotted);

    // Merge patch object into this (recursive for objects, replace otherwise).
    void merge(const Json& patch);

    bool operator==(const Json& o) const;
    bool operator!=(const Json& o) const { return !(*this == o); }

    std::string dump() const;
    std::string dumpPretty() const;

    static bool parse(const std::string& text, Json& out);
    static Json parse(const std::string& text);  // throws std::runtime_error
    static Json parseFile(const std::string& path);

    // String formatting helpers shared by frontends.
    static std::string numberToString(double v);

private:
    void ensure(Type t) {
        if (type_ != t) {
            type_ = t;
            bool_ = false;
            num_ = 0;
            str_.clear();
            arr_.reset();
            obj_.reset();
            if (t == Type::Array) arr_ = std::make_shared<Array>();
            if (t == Type::Object) obj_ = std::make_shared<Object>();
        }
    }

    Type type_;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::shared_ptr<Array> arr_;
    std::shared_ptr<Object> obj_;
};

std::string dumpJson(const Json& j);
std::string dumpJsonPretty(const Json& j);

} // namespace metafs
