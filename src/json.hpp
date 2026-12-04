// Minimal ordered JSON value used as the app's dynamic "dict" type.
// Objects keep insertion order (like Python dicts) and have a hash index.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace json {

class Value;
using Array = std::vector<Value>;

class Object {
public:
    Object() = default;
    Object(std::initializer_list<std::pair<std::string, Value>> init);

    size_t size() const { return keys_.size(); }
    bool empty() const { return keys_.empty(); }
    bool contains(const std::string& key) const { return find(key) != npos; }

    const Value* get_ptr(const std::string& key) const;
    Value* get_ptr(const std::string& key);
    Value& operator[](const std::string& key);  // insert null if missing
    void set(const std::string& key, Value v);
    bool erase(const std::string& key);

    const std::vector<std::string>& keys() const { return keys_; }
    const Value& value_at(size_t i) const;
    Value& value_at(size_t i);

    template <class F> void for_each(F&& fn) const;
    template <class F> void for_each(F&& fn);

private:
    static constexpr size_t npos = static_cast<size_t>(-1);
    size_t find(const std::string& key) const;
    void reindex();

    std::vector<std::string> keys_;
    std::vector<Value> values_;
    std::unordered_map<std::string, size_t> index_;
};

class Value {
public:
    using Storage = std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object>;

    Value() : v_(nullptr) {}
    Value(std::nullptr_t) : v_(nullptr) {}
    Value(bool b) : v_(b) {}
    Value(int i) : v_(static_cast<int64_t>(i)) {}
    Value(long i) : v_(static_cast<int64_t>(i)) {}
    Value(long long i) : v_(static_cast<int64_t>(i)) {}
    Value(unsigned i) : v_(static_cast<int64_t>(i)) {}
    Value(unsigned long long i) : v_(static_cast<int64_t>(i)) {}
    Value(double d) : v_(d) {}
    Value(const char* s) : v_(std::string(s)) {}
    Value(std::string s) : v_(std::move(s)) {}
    Value(Array a) : v_(std::move(a)) {}
    Value(Object o) : v_(std::move(o)) {}

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(v_); }
    bool is_bool() const { return std::holds_alternative<bool>(v_); }
    bool is_int() const { return std::holds_alternative<int64_t>(v_); }
    bool is_double() const { return std::holds_alternative<double>(v_); }
    bool is_number() const { return is_int() || is_double(); }
    bool is_string() const { return std::holds_alternative<std::string>(v_); }
    bool is_array() const { return std::holds_alternative<Array>(v_); }
    bool is_object() const { return std::holds_alternative<Object>(v_); }

    // Python truthiness.
    bool truthy() const {
        switch (v_.index()) {
            case 0: return false;
            case 1: return std::get<bool>(v_);
            case 2: return std::get<int64_t>(v_) != 0;
            case 3: return std::get<double>(v_) != 0.0;
            case 4: return !std::get<std::string>(v_).empty();
            case 5: return !std::get<Array>(v_).empty();
            default: return !std::get<Object>(v_).empty();
        }
    }

    const std::string& str() const {
        static const std::string empty;
        return is_string() ? std::get<std::string>(v_) : empty;
    }
    int64_t as_int(int64_t def = 0) const {
        if (is_int()) return std::get<int64_t>(v_);
        if (is_double()) return static_cast<int64_t>(std::get<double>(v_));
        if (is_bool()) return std::get<bool>(v_) ? 1 : 0;
        return def;
    }
    double as_double(double def = 0.0) const {
        if (is_double()) return std::get<double>(v_);
        if (is_int()) return static_cast<double>(std::get<int64_t>(v_));
        return def;
    }

    Array& arr() & { if (!is_array()) v_ = Array{}; return std::get<Array>(v_); }
    const Array& arr() const& { static const Array empty; return is_array() ? std::get<Array>(v_) : empty; }
    // On a temporary (e.g. `for (auto& x : f().arr())`) return by value, so the
    // range-for keeps the data alive instead of dangling into a dead Value.
    Array arr() && { return is_array() ? std::move(std::get<Array>(v_)) : Array{}; }
    Object& obj() & { if (!is_object()) v_ = Object{}; return std::get<Object>(v_); }
    const Object& obj() const& { static const Object empty; return is_object() ? std::get<Object>(v_) : empty; }
    Object obj() && { return is_object() ? std::move(std::get<Object>(v_)) : Object{}; }

    // Object access. get() never inserts and returns null when missing.
    const Value& get(const std::string& key) const {
        static const Value null_value;
        if (!is_object()) return null_value;
        const Value* p = std::get<Object>(v_).get_ptr(key);
        return p ? *p : null_value;
    }
    bool contains(const std::string& key) const { return is_object() && std::get<Object>(v_).contains(key); }
    Value& operator[](const std::string& key) { return obj()[key]; }
    Value& operator[](const char* key) { return obj()[std::string(key)]; }
    void set(const std::string& key, Value v) { obj().set(key, std::move(v)); }
    bool erase(const std::string& key) { return is_object() && std::get<Object>(v_).erase(key); }

    void push_back(Value v) { arr().push_back(std::move(v)); }
    size_t size() const {
        if (is_array()) return std::get<Array>(v_).size();
        if (is_object()) return std::get<Object>(v_).size();
        if (is_string()) return std::get<std::string>(v_).size();
        return 0;
    }

    bool operator==(const Value& other) const;
    bool operator!=(const Value& other) const { return !(*this == other); }

    std::string dump(int indent = -1) const;

private:
    void dump_to(std::string& out, int indent, int depth) const;
    Storage v_;
};

// ---------------------------------------------------------------- Object impl

inline Object::Object(std::initializer_list<std::pair<std::string, Value>> init) {
    for (auto& kv : init) set(kv.first, kv.second);
}

inline size_t Object::find(const std::string& key) const {
    if (keys_.size() < 12) {
        for (size_t i = 0; i < keys_.size(); ++i)
            if (keys_[i] == key) return i;
        return npos;
    }
    auto it = index_.find(key);
    return it == index_.end() ? npos : it->second;
}

inline void Object::reindex() {
    index_.clear();
    if (keys_.size() >= 12) {
        index_.reserve(keys_.size());
        for (size_t i = 0; i < keys_.size(); ++i) index_[keys_[i]] = i;
    }
}

inline const Value* Object::get_ptr(const std::string& key) const {
    size_t i = find(key);
    return i == npos ? nullptr : &values_[i];
}
inline Value* Object::get_ptr(const std::string& key) {
    size_t i = find(key);
    return i == npos ? nullptr : &values_[i];
}
inline Value& Object::operator[](const std::string& key) {
    size_t i = find(key);
    if (i != npos) return values_[i];
    keys_.push_back(key);
    values_.emplace_back();
    if (keys_.size() == 12) reindex();
    else if (keys_.size() > 12) index_[key] = keys_.size() - 1;
    return values_.back();
}
inline void Object::set(const std::string& key, Value v) { (*this)[key] = std::move(v); }
inline bool Object::erase(const std::string& key) {
    size_t i = find(key);
    if (i == npos) return false;
    keys_.erase(keys_.begin() + static_cast<long>(i));
    values_.erase(values_.begin() + static_cast<long>(i));
    reindex();
    return true;
}
inline const Value& Object::value_at(size_t i) const { return values_[i]; }
inline Value& Object::value_at(size_t i) { return values_[i]; }

template <class F> void Object::for_each(F&& fn) const {
    for (size_t i = 0; i < keys_.size(); ++i) fn(keys_[i], values_[i]);
}
template <class F> void Object::for_each(F&& fn) {
    for (size_t i = 0; i < keys_.size(); ++i) fn(keys_[i], values_[i]);
}

// ----------------------------------------------------------------- equality

inline bool Value::operator==(const Value& other) const {
    if (is_number() && other.is_number()) return as_double() == other.as_double();
    if (v_.index() != other.v_.index()) return false;
    switch (v_.index()) {
        case 0: return true;
        case 1: return std::get<bool>(v_) == std::get<bool>(other.v_);
        case 4: return std::get<std::string>(v_) == std::get<std::string>(other.v_);
        case 5: return std::get<Array>(v_) == std::get<Array>(other.v_);
        case 6: {
            const Object& a = std::get<Object>(v_);
            const Object& b = std::get<Object>(other.v_);
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                const Value* bv = b.get_ptr(a.keys()[i]);
                if (!bv || !(a.value_at(i) == *bv)) return false;
            }
            return true;
        }
        default: return false;
    }
}

// --------------------------------------------------------------------- dump

inline void escape_string(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

inline void Value::dump_to(std::string& out, int indent, int depth) const {
    auto newline = [&](int d) {
        if (indent < 0) return;
        out.push_back('\n');
        out.append(static_cast<size_t>(indent * d), ' ');
    };
    switch (v_.index()) {
        case 0: out += "null"; break;
        case 1: out += std::get<bool>(v_) ? "true" : "false"; break;
        case 2: out += std::to_string(std::get<int64_t>(v_)); break;
        case 3: {
            double d = std::get<double>(v_);
            if (!std::isfinite(d)) { out += "null"; break; }
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.17g", d);
            std::string s = buf;
            // Shortest round-trip representation.
            for (int prec = 1; prec <= 17; ++prec) {
                std::snprintf(buf, sizeof buf, "%.*g", prec, d);
                if (std::strtod(buf, nullptr) == d) { s = buf; break; }
            }
            if (s.find_first_of(".eEn") == std::string::npos) s += ".0";
            out += s;
            break;
        }
        case 4: escape_string(out, std::get<std::string>(v_)); break;
        case 5: {
            const Array& a = std::get<Array>(v_);
            if (a.empty()) { out += "[]"; break; }
            out.push_back('[');
            for (size_t i = 0; i < a.size(); ++i) {
                if (i) out.push_back(',');
                newline(depth + 1);
                a[i].dump_to(out, indent, depth + 1);
            }
            newline(depth);
            out.push_back(']');
            break;
        }
        default: {
            const Object& o = std::get<Object>(v_);
            if (o.empty()) { out += "{}"; break; }
            out.push_back('{');
            for (size_t i = 0; i < o.size(); ++i) {
                if (i) out.push_back(',');
                newline(depth + 1);
                escape_string(out, o.keys()[i]);
                out += indent < 0 ? ":" : ": ";
                o.value_at(i).dump_to(out, indent, depth + 1);
            }
            newline(depth);
            out.push_back('}');
        }
    }
}

inline std::string Value::dump(int indent) const {
    std::string out;
    dump_to(out, indent, 0);
    return out;
}

// -------------------------------------------------------------------- parse

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text) {}

    Value parse_document() {
        skip_bom();
        Value v = parse_value(0);
        skip_ws();
        if (i_ != s_.size()) fail("trailing characters");
        return v;
    }

private:
    [[noreturn]] void fail(const char* msg) { throw std::runtime_error(std::string("JSON parse error: ") + msg); }

    void skip_bom() {
        if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF)
            i_ = 3;
    }
    void skip_ws() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r')) ++i_;
    }
    bool consume(const char* lit) {
        size_t n = std::char_traits<char>::length(lit);
        if (s_.compare(i_, n, lit) == 0) { i_ += n; return true; }
        return false;
    }

    Value parse_value(int depth) {
        if (depth > 512) fail("nesting too deep");
        skip_ws();
        if (i_ >= s_.size()) fail("unexpected end");
        char c = s_[i_];
        if (c == '{') return parse_object(depth);
        if (c == '[') return parse_array(depth);
        if (c == '"') return Value(parse_string());
        if (consume("true")) return Value(true);
        if (consume("false")) return Value(false);
        if (consume("null")) return Value(nullptr);
        if (consume("NaN")) return Value(std::nan(""));
        if (consume("Infinity")) return Value(HUGE_VAL);
        if (consume("-Infinity")) return Value(-HUGE_VAL);
        return parse_number();
    }

    Value parse_number() {
        size_t start = i_;
        bool is_float = false;
        if (s_[i_] == '-') ++i_;
        while (i_ < s_.size()) {
            char c = s_[i_];
            if (c >= '0' && c <= '9') { ++i_; continue; }
            if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') { is_float = true; ++i_; continue; }
            break;
        }
        if (start == i_) fail("invalid value");
        std::string token = s_.substr(start, i_ - start);
        if (!is_float) {
            try { return Value(static_cast<int64_t>(std::stoll(token))); } catch (...) {}
        }
        return Value(std::strtod(token.c_str(), nullptr));
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    uint32_t parse_hex4() {
        if (i_ + 4 > s_.size()) fail("bad unicode escape");
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s_[i_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else fail("bad unicode escape");
        }
        return v;
    }

    std::string parse_string() {
        ++i_;  // opening quote
        std::string out;
        while (true) {
            if (i_ >= s_.size()) fail("unterminated string");
            char c = s_[i_++];
            if (c == '"') break;
            if (c != '\\') { out.push_back(c); continue; }
            if (i_ >= s_.size()) fail("bad escape");
            char e = s_[i_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = parse_hex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF && i_ + 6 <= s_.size() && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
                        size_t save = i_;
                        i_ += 2;
                        uint32_t lo = parse_hex4();
                        if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else i_ = save;
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: fail("bad escape");
            }
        }
        return out;
    }

    Value parse_array(int depth) {
        ++i_;
        Array a;
        skip_ws();
        if (i_ < s_.size() && s_[i_] == ']') { ++i_; return Value(std::move(a)); }
        while (true) {
            a.push_back(parse_value(depth + 1));
            skip_ws();
            if (i_ >= s_.size()) fail("unterminated array");
            if (s_[i_] == ',') { ++i_; continue; }
            if (s_[i_] == ']') { ++i_; break; }
            fail("expected , or ]");
        }
        return Value(std::move(a));
    }

    Value parse_object(int depth) {
        ++i_;
        Value result{Object{}};
        Object& o = result.obj();
        skip_ws();
        if (i_ < s_.size() && s_[i_] == '}') { ++i_; return result; }
        while (true) {
            skip_ws();
            if (i_ >= s_.size() || s_[i_] != '"') fail("expected key");
            std::string key = parse_string();
            skip_ws();
            if (i_ >= s_.size() || s_[i_] != ':') fail("expected :");
            ++i_;
            o.set(key, parse_value(depth + 1));
            skip_ws();
            if (i_ >= s_.size()) fail("unterminated object");
            if (s_[i_] == ',') { ++i_; continue; }
            if (s_[i_] == '}') { ++i_; break; }
            fail("expected , or }");
        }
        return result;
    }

    const std::string& s_;
    size_t i_ = 0;
};

inline Value parse(const std::string& text) { return Parser(text).parse_document(); }

}  // namespace json

using json::Array;
using json::Object;
using json::Value;
