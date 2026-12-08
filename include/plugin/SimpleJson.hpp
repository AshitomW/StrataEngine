#pragma once

#include <cctype>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace strata {

struct JsonValue;
using JsonObject = std::map<std::string, JsonValue>;
using JsonArray = std::vector<JsonValue>;

struct JsonValue {
    std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject> data{nullptr};

    bool isNull() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool isBool() const { return std::holds_alternative<bool>(data); }
    bool isNumber() const { return std::holds_alternative<double>(data); }
    bool isString() const { return std::holds_alternative<std::string>(data); }
    bool isArray() const { return std::holds_alternative<JsonArray>(data); }
    bool isObject() const { return std::holds_alternative<JsonObject>(data); }

    bool asBool(bool def = false) const {
        return isBool() ? std::get<bool>(data) : def;
    }
    double asNumber(double def = 0.0) const {
        return isNumber() ? std::get<double>(data) : def;
    }
    float asFloat(float def = 0.0f) const {
        return isNumber() ? static_cast<float>(std::get<double>(data)) : def;
    }
    int asInt(int def = 0) const {
        return isNumber() ? static_cast<int>(std::get<double>(data)) : def;
    }
    std::string asString(const std::string& def = "") const {
        return isString() ? std::get<std::string>(data) : def;
    }
    const JsonArray& asArray() const {
        static const JsonArray empty;
        return isArray() ? std::get<JsonArray>(data) : empty;
    }
    const JsonObject& asObject() const {
        static const JsonObject empty;
        return isObject() ? std::get<JsonObject>(data) : empty;
    }
    const JsonValue& get(const std::string& key) const {
        static const JsonValue nullVal;
        if (!isObject()) return nullVal;
        const auto& obj = std::get<JsonObject>(data);
        auto it = obj.find(key);
        return (it != obj.end()) ? it->second : nullVal;
    }
};

class SimpleJsonParser {
public:
    static JsonValue parse(const std::string& src) {
        SimpleJsonParser p(src);
        p.skipWs();
        JsonValue val = p.parseValue();
        p.skipWs();
        return val;
    }

private:
    explicit SimpleJsonParser(const std::string& s) : m_src(s) {}

    void skipWs() {
        while (m_pos < m_src.size() && std::isspace(static_cast<unsigned char>(m_src[m_pos]))) {
            ++m_pos;
        }
    }

    char peek() const { return m_pos < m_src.size() ? m_src[m_pos] : '\0'; }
    char get() { return m_pos < m_src.size() ? m_src[m_pos++] : '\0'; }

    JsonValue parseValue() {
        skipWs();
        char c = peek();
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return JsonValue{parseString()};
        if (c == 't' && m_src.compare(m_pos, 4, "true") == 0) { m_pos += 4; return JsonValue{true}; }
        if (c == 'f' && m_src.compare(m_pos, 5, "false") == 0) { m_pos += 5; return JsonValue{false}; }
        if (c == 'n' && m_src.compare(m_pos, 4, "null") == 0) { m_pos += 4; return JsonValue{nullptr}; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parseNumber();
        throw std::runtime_error("Invalid JSON token");
    }

    std::string parseString() {
        if (get() != '"') throw std::runtime_error("Expected '\"'");
        std::string out;
        while (m_pos < m_src.size()) {
            char c = get();
            if (c == '"') return out;
            if (c == '\\') {
                char e = get();
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("Unterminated JSON string");
    }

    JsonValue parseNumber() {
        const char* start = m_src.c_str() + m_pos;
        char* end = nullptr;
        double v = std::strtod(start, &end);
        if (end == start) throw std::runtime_error("Invalid JSON number");
        m_pos = static_cast<size_t>(end - m_src.c_str());
        return JsonValue{v};
    }

    JsonValue parseArray() {
        get(); // '['
        JsonArray arr;
        skipWs();
        if (peek() == ']') { get(); return JsonValue{std::move(arr)}; }
        while (true) {
            arr.push_back(parseValue());
            skipWs();
            char c = get();
            if (c == ']') break;
            if (c != ',') throw std::runtime_error("Expected ',' or ']' in JSON array");
        }
        return JsonValue{std::move(arr)};
    }

    JsonValue parseObject() {
        get(); // '{'
        JsonObject obj;
        skipWs();
        if (peek() == '}') { get(); return JsonValue{std::move(obj)}; }
        while (true) {
            skipWs();
            std::string key = parseString();
            skipWs();
            if (get() != ':') throw std::runtime_error("Expected ':' in JSON object");
            obj[std::move(key)] = parseValue();
            skipWs();
            char c = get();
            if (c == '}') break;
            if (c != ',') throw std::runtime_error("Expected ',' or '}' in JSON object");
        }
        return JsonValue{std::move(obj)};
    }

    const std::string& m_src;
    size_t m_pos = 0;
};

} // namespace strata

