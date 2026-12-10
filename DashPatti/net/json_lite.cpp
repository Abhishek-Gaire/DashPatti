#include "json_lite.hpp"

#include <cmath>
#include <cstdio>
#include <sstream>

namespace dash {
namespace json {
namespace {

struct Parser {
    const std::string& s;
    size_t i = 0;

    void skip() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }
    bool eat(char c) {
        skip();
        if (i < s.size() && s[i] == c) { ++i; return true; }
        return false;
    }
    Value parseValue() {
        skip();
        if (i >= s.size()) return Value::makeNull();
        char c = s[i];
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return Value::makeString(parseString());
        if (s.compare(i, 4, "true") == 0) { i += 4; return Value::makeBool(true); }
        if (s.compare(i, 5, "false") == 0) { i += 5; return Value::makeBool(false); }
        if (s.compare(i, 4, "null") == 0) { i += 4; return Value::makeNull(); }
        return Value::makeNumber(parseNumber());
    }
    Value parseObject() {
        Object o;
        eat('{');
        skip();
        if (eat('}')) return Value::makeObject(o);
        while (i < s.size()) {
            skip();
            std::string key = parseString();
            eat(':');
            o[key] = parseValue();
            skip();
            if (eat(',')) continue;
            eat('}');
            break;
        }
        return Value::makeObject(o);
    }
    Value parseArray() {
        Array a;
        eat('[');
        skip();
        if (eat(']')) return Value::makeArray(a);
        while (i < s.size()) {
            a.push_back(parseValue());
            skip();
            if (eat(',')) continue;
            eat(']');
            break;
        }
        return Value::makeArray(a);
    }
    std::string parseString() {
        std::string out;
        skip();
        if (i < s.size() && s[i] == '"') ++i;
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) {
                ++i;
                char e = s[i++];
                switch (e) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'b': out += '\b'; break;
                    case 'u': {
                        // keep it simple: copy the escape as-is
                        out += "\\u";
                        for (int k = 0; k < 4 && i < s.size(); ++k) out += s[i++];
                        break;
                    }
                    default: out += e; break;
                }
            } else {
                out += s[i++];
            }
        }
        if (i < s.size()) ++i;  // closing quote
        return out;
    }
    double parseNumber() {
        skip();
        size_t start = i;
        while (i < s.size() && (isdigit(static_cast<unsigned char>(s[i])) || s[i] == '-' || s[i] == '+' ||
                                s[i] == '.' || s[i] == 'e' || s[i] == 'E')) {
            ++i;
        }
        return std::stod(s.substr(start, i - start));
    }
};

void dumpString(const std::string& v, std::string& out) {
    out += '"';
    for (char c : v) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += c;
        }
    }
    out += '"';
}

void dumpValue(const Value& v, std::string& out) {
    switch (v.type) {
        case Value::Type::Null: out += "null"; break;
        case Value::Type::Bool: out += v.boolean ? "true" : "false"; break;
        case Value::Type::Number: {
            char buf[32];
            snprintf(buf, sizeof(buf), "%g", v.number);
            out += buf;
            break;
        }
        case Value::Type::String: dumpString(v.text, out); break;
        case Value::Type::Array: {
            out += '[';
            bool first = true;
            if (v.array) {
                for (const Value& e : *v.array) {
                    if (!first) out += ',';
                    first = false;
                    dumpValue(e, out);
                }
            }
            out += ']';
            break;
        }
        case Value::Type::Object: {
            out += '{';
            bool first = true;
            if (v.object) {
                for (const auto& kv : *v.object) {
                    if (!first) out += ',';
                    first = false;
                    dumpString(kv.first, out);
                    out += ':';
                    dumpValue(kv.second, out);
                }
            }
            out += '}';
            break;
        }
    }
}

}  // namespace

Value parse(const std::string& text) {
    Parser p{text, 0};
    return p.parseValue();
}

std::string dump(const Value& value) {
    std::string out;
    dumpValue(value, out);
    return out;
}

}  // namespace json
}  // namespace dash
