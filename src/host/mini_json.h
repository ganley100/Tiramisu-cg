// tiramisu/src/host/mini_json.h
// A small, strict JSON reader (RFC 8259) for service responses the host
// parses on every platform, including the Linux test build: GOG's content
// system and account API. Header-only, no exceptions; parse() returns false
// on malformed input. Gate: tests/test_gog.cpp.
#ifndef TIRAMISU_MINI_JSON_H
#define TIRAMISU_MINI_JSON_H

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace longan {
namespace json {

struct member;
struct value {
  enum kind_t { null_t, bool_t, number_t, string_t, array_t, object_t } kind = null_t;
  bool b = false;
  double num = 0;
  std::string str;  // string_t; also the raw text of number_t
  std::vector<value> arr;
  std::vector<member> obj;  // object members in document order

  bool is_null() const { return kind == null_t; }
  bool is_object() const { return kind == object_t; }
  bool is_array() const { return kind == array_t; }
  bool is_string() const { return kind == string_t; }
  bool is_number() const { return kind == number_t; }

  // Member lookup; a missing key (or a non-object) yields a shared null.
  const value& operator[](const char* key) const;
  const value& operator[](size_t i) const;
  size_t size() const;
  bool has(const char* key) const;
  // Lenient getters: numbers given as strings ("12345") read as numbers and
  // vice versa, since GOG mixes both for ids.
  std::string as_string(const std::string& dflt = "") const;
  uint64_t as_u64(uint64_t dflt = 0) const;
  double as_double(double dflt = 0) const;
  bool as_bool(bool dflt = false) const;

  static const value& null_value();
};
struct member {
  std::string first;
  value second;
};

inline const value& value::null_value() {
  static const value v;
  return v;
}
inline const value& value::operator[](const char* key) const {
  if (kind == object_t)
    for (const auto& kv : obj)
      if (kv.first == key) return kv.second;
  return null_value();
}
inline const value& value::operator[](size_t i) const {
  return (kind == array_t && i < arr.size()) ? arr[i] : null_value();
}
inline size_t value::size() const {
  return kind == array_t ? arr.size() : kind == object_t ? obj.size() : 0;
}
inline bool value::has(const char* key) const {
  if (kind != object_t) return false;
  for (const auto& kv : obj)
    if (kv.first == key) return true;
  return false;
}
inline std::string value::as_string(const std::string& dflt) const {
  if (kind == string_t || kind == number_t) return str;
  if (kind == bool_t) return b ? "true" : "false";
  return dflt;
}
inline uint64_t value::as_u64(uint64_t dflt) const {
  if (kind == number_t || kind == string_t) {
    if (str.empty()) return dflt;
    char* end = nullptr;
    const unsigned long long v = strtoull(str.c_str(), &end, 10);
    return (end && end != str.c_str()) ? (uint64_t)v : dflt;
  }
  return dflt;
}
inline double value::as_double(double dflt) const {
  if (kind == number_t) return num;
  if (kind == string_t && !str.empty()) return strtod(str.c_str(), nullptr);
  return dflt;
}
inline bool value::as_bool(bool dflt) const {
  if (kind == bool_t) return b;
  if (kind == number_t) return num != 0;
  return dflt;
}

namespace detail {

struct reader {
  const char* p;
  const char* end;
  int depth = 0;

  void ws() {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
  }
  bool lit(const char* s) {
    const char* q = p;
    for (; *s; ++s, ++q)
      if (q >= end || *q != *s) return false;
    p = q;
    return true;
  }
  static void put_utf8(std::string& o, uint32_t c) {
    if (c < 0x80) o.push_back((char)c);
    else if (c < 0x800) { o.push_back((char)(0xC0 | (c >> 6))); o.push_back((char)(0x80 | (c & 0x3F))); }
    else if (c < 0x10000) {
      o.push_back((char)(0xE0 | (c >> 12)));
      o.push_back((char)(0x80 | ((c >> 6) & 0x3F)));
      o.push_back((char)(0x80 | (c & 0x3F)));
    } else {
      o.push_back((char)(0xF0 | (c >> 18)));
      o.push_back((char)(0x80 | ((c >> 12) & 0x3F)));
      o.push_back((char)(0x80 | ((c >> 6) & 0x3F)));
      o.push_back((char)(0x80 | (c & 0x3F)));
    }
  }
  bool hex4(uint32_t* out) {
    if (end - p < 4) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = *p++;
      v <<= 4;
      if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
      else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
      else return false;
    }
    *out = v;
    return true;
  }
  bool string(std::string* out) {
    if (p >= end || *p != '"') return false;
    ++p;
    out->clear();
    while (p < end) {
      const char c = *p++;
      if (c == '"') return true;
      if ((unsigned char)c < 0x20) return false;
      if (c != '\\') { out->push_back(c); continue; }
      if (p >= end) return false;
      const char e = *p++;
      switch (e) {
        case '"': out->push_back('"'); break;
        case '\\': out->push_back('\\'); break;
        case '/': out->push_back('/'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'n': out->push_back('\n'); break;
        case 'r': out->push_back('\r'); break;
        case 't': out->push_back('\t'); break;
        case 'u': {
          uint32_t cp = 0;
          if (!hex4(&cp)) return false;
          if (cp >= 0xD800 && cp < 0xDC00) {  // surrogate pair
            uint32_t lo = 0;
            if (end - p < 6 || p[0] != '\\' || p[1] != 'u') return false;
            p += 2;
            if (!hex4(&lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          }
          put_utf8(*out, cp);
          break;
        }
        default: return false;
      }
    }
    return false;
  }
  bool number(value* v) {
    const char* s = p;
    if (p < end && *p == '-') ++p;
    if (p >= end || !(*p >= '0' && *p <= '9')) return false;
    while (p < end && *p >= '0' && *p <= '9') ++p;
    if (p < end && *p == '.') { ++p; while (p < end && *p >= '0' && *p <= '9') ++p; }
    if (p < end && (*p == 'e' || *p == 'E')) {
      ++p;
      if (p < end && (*p == '+' || *p == '-')) ++p;
      while (p < end && *p >= '0' && *p <= '9') ++p;
    }
    v->kind = value::number_t;
    v->str.assign(s, p);
    v->num = strtod(v->str.c_str(), nullptr);
    return true;
  }
  bool parse(value* v) {
    if (++depth > 256) return false;
    ws();
    if (p >= end) return false;
    bool ok = true;
    const char c = *p;
    if (c == '{') {
      ++p;
      v->kind = value::object_t;
      ws();
      if (p < end && *p == '}') { ++p; --depth; return true; }
      while (ok) {
        ws();
        std::string k;
        if (!string(&k)) return false;
        ws();
        if (p >= end || *p != ':') return false;
        ++p;
        value child;
        if (!parse(&child)) return false;
        v->obj.push_back(member{std::move(k), std::move(child)});
        ws();
        if (p < end && *p == ',') { ++p; continue; }
        if (p < end && *p == '}') { ++p; break; }
        return false;
      }
    } else if (c == '[') {
      ++p;
      v->kind = value::array_t;
      ws();
      if (p < end && *p == ']') { ++p; --depth; return true; }
      while (ok) {
        value child;
        if (!parse(&child)) return false;
        v->arr.push_back(std::move(child));
        ws();
        if (p < end && *p == ',') { ++p; continue; }
        if (p < end && *p == ']') { ++p; break; }
        return false;
      }
    } else if (c == '"') {
      v->kind = value::string_t;
      if (!string(&v->str)) return false;
    } else if (lit("true")) { v->kind = value::bool_t; v->b = true; }
    else if (lit("false")) { v->kind = value::bool_t; v->b = false; }
    else if (lit("null")) { v->kind = value::null_t; }
    else if (!number(v)) return false;
    --depth;
    return true;
  }
};

}  // namespace detail

// Parses `text` into *out; false on any syntax error or trailing garbage.
inline bool parse(const std::string& text, value* out) {
  detail::reader r{text.data(), text.data() + text.size()};
  value v;
  if (!r.parse(&v)) return false;
  r.ws();
  if (r.p != r.end) return false;
  *out = std::move(v);
  return true;
}

}  // namespace json
}  // namespace longan

#endif
