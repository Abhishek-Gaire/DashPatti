#pragma once
// A very small JSON reader/writer - enough for settings.json and stats.json
// without pulling in a dependency.
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace dash {
namespace json {

struct Value;
using Object = std::map<std::string, Value>;
using Array = std::vector<Value>;

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::shared_ptr<Array> array;
    std::shared_ptr<Object> object;

    static Value makeNull() { return Value{}; }
    static Value makeBool(bool b) { Value v; v.type = Type::Bool; v.boolean = b; return v; }
    static Value makeNumber(double d) { Value v; v.type = Type::Number; v.number = d; return v; }
    static Value makeString(const std::string& s) { Value v; v.type = Type::String; v.text = s; return v; }
    static Value makeArray(const Array& a) { Value v; v.type = Type::Array; v.array = std::make_shared<Array>(a); return v; }
    static Value makeObject(const Object& o) { Value v; v.type = Type::Object; v.object = std::make_shared<Object>(o); return v; }

    bool has(const std::string& key) const {
        return type == Type::Object && object && object->count(key) > 0;
    }
    const Value& get(const std::string& key) const {
        static const Value kNull;
        if (!has(key)) return kNull;
        return object->at(key);
    }
    int asInt(int fallback = 0) const { return type == Type::Number ? static_cast<int>(number) : fallback; }
    double asDouble(double fallback = 0.0) const { return type == Type::Number ? number : fallback; }
    bool asBool(bool fallback = false) const { return type == Type::Bool ? boolean : fallback; }
    std::string asString(const std::string& fallback = "") const { return type == Type::String ? text : fallback; }
    Array asArray() const {
        static const Array kEmpty;
        return (type == Type::Array && array) ? *array : kEmpty;
    }
    Object asObject() const {
        static const Object kEmpty;
        return (type == Type::Object && object) ? *object : kEmpty;
    }
};

Value parse(const std::string& text);
std::string dump(const Value& value);

}  // namespace json
}  // namespace dash
