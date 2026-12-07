#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tp {
namespace json {
namespace {

constexpr int kMaxDepth = 64;

bool isDigit(char c) { return c >= '0' && c <= '9'; }

struct Parser {
  const std::string& text;
  size_t i = 0;
  std::string error;

  explicit Parser(const std::string& t) : text(t) {}

  bool fail(const char* what) {
    if (error.empty()) {
      char b[128];
      std::snprintf(b, sizeof b, "%s at byte %zu", what, i);
      error = b;
    }
    return false;
  }

  void skip() {
    while (i < text.size()) {
      const char c = text[i];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        i++;
        continue;
      }
      break;
    }
  }

  bool literal(const char* word) {
    const size_t n = std::strlen(word);
    if (text.compare(i, n, word) != 0) return fail("expected a JSON literal");
    i += n;
    return true;
  }

  bool hex4(unsigned* out) {
    if (i + 4 > text.size()) return fail("a short \\u escape");
    unsigned v = 0;
    for (int k = 0; k < 4; k++) {
      const char c = text[i++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
      else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
      else return fail("a bad \\u escape");
    }
    *out = v;
    return true;
  }

  static void utf8(unsigned cp, std::string* out) {
    if (cp < 0x80) {
      *out += (char)cp;
    } else if (cp < 0x800) {
      *out += (char)(0xC0 | (cp >> 6));
      *out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      *out += (char)(0xE0 | (cp >> 12));
      *out += (char)(0x80 | ((cp >> 6) & 0x3F));
      *out += (char)(0x80 | (cp & 0x3F));
    } else {
      *out += (char)(0xF0 | (cp >> 18));
      *out += (char)(0x80 | ((cp >> 12) & 0x3F));
      *out += (char)(0x80 | ((cp >> 6) & 0x3F));
      *out += (char)(0x80 | (cp & 0x3F));
    }
  }

  bool string(std::string* out) {
    if (i >= text.size() || text[i] != '"') return fail("expected a string");
    i++;
    out->clear();
    while (i < text.size()) {
      const unsigned char c = (unsigned char)text[i++];
      if (c == '"') return true;
      if (c < 0x20) return fail("a control character in a string");
      if (c != '\\') {
        *out += (char)c;
        continue;
      }
      if (i >= text.size()) return fail("a short escape");
      const char e = text[i++];
      switch (e) {
        case '"': *out += '"'; break;
        case '\\': *out += '\\'; break;
        case '/': *out += '/'; break;
        case 'b': *out += '\b'; break;
        case 'f': *out += '\f'; break;
        case 'n': *out += '\n'; break;
        case 'r': *out += '\r'; break;
        case 't': *out += '\t'; break;
        case 'u': {
          unsigned cp = 0;
          if (!hex4(&cp)) return false;
          // A surrogate pair is two \\u escapes; anything else is encoded as one code point.
          if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= text.size() && text[i] == '\\' && text[i + 1] == 'u') {
            const size_t save = i;
            i += 2;
            unsigned low = 0;
            if (hex4(&low) && low >= 0xDC00 && low <= 0xDFFF) {
              cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
            } else {
              i = save;   // not a pair: keep the high surrogate on its own
            }
          }
          utf8(cp, out);
          break;
        }
        default: return fail("an unknown escape");
      }
    }
    return fail("a string with no closing quote");
  }

  // JSON's number grammar (RFC 8259), read off the bytes and scaled with std::pow instead of strtod. Not strtod: that
  // reads the process locale's decimal point, so on a machine where it is a comma `131.5` stops at the dot and the file
  // cannot be read there at all. These bytes give the same number in every locale, and in every program run in one.
  bool number(double* out) {
    bool negative = false;
    if (i < text.size() && text[i] == '-') {
      negative = true;
      i++;
    }
    const size_t intStart = i;
    long double mantissa = 0.0L;
    int kept = 0;   // digits in `mantissa`: a long double keeps 19 of them exactly
    long exponent = 0;
    while (i < text.size() && isDigit(text[i])) {
      const int d = text[i] - '0';
      if (kept > 0 || d != 0) {   // a leading zero adds a place, not a digit
        if (kept < 19) {
          mantissa = mantissa * 10.0L + (long double)d;
          kept++;
        } else {
          exponent++;             // a digit past the precision: only its place matters
        }
      }
      i++;
    }
    if (i == intStart) return fail("expected a number");
    if (i - intStart > 1 && text[intStart] == '0') return fail("a number with a leading zero");
    if (i < text.size() && text[i] == '.') {
      i++;
      const size_t fracStart = i;
      while (i < text.size() && isDigit(text[i])) {
        const int d = text[i] - '0';
        exponent--;   // every fraction digit moves the point
        if ((kept > 0 || d != 0) && kept < 19) {
          mantissa = mantissa * 10.0L + (long double)d;
          kept++;
        }
        i++;
      }
      if (i == fracStart) return fail("a decimal point with no digits after it");
    }
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
      i++;
      bool expNegative = false;
      if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
        expNegative = text[i] == '-';
        i++;
      }
      const size_t expStart = i;
      long e = 0;
      while (i < text.size() && isDigit(text[i])) {
        if (e < 100000) e = e * 10 + (text[i] - '0');
        i++;
      }
      if (i == expStart) return fail("an exponent with no digits");
      exponent += expNegative ? -e : e;
    }
    // Clamped so a huge exponent cannot overflow the long double into a signal: it becomes 0, or a refusal below.
    if (exponent > 5000) exponent = 5000;
    if (exponent < -5000) exponent = -5000;
    long double value = mantissa;
    if (exponent != 0) value *= std::pow(10.0L, (long double)exponent);
    const double d = (double)(negative ? -value : value);
    if (!std::isfinite(d)) return fail("a number that is not finite");
    *out = d;
    return true;
  }

  bool value(Value* out, int depth) {
    if (depth > kMaxDepth) return fail("nested too deeply");
    skip();
    if (i >= text.size()) return fail("expected a value");
    const char c = text[i];
    if (c == 'n') {
      if (!literal("null")) return false;
      *out = Value::null();
      return true;
    }
    if (c == 't') {
      if (!literal("true")) return false;
      *out = Value::of(true);
      return true;
    }
    if (c == 'f') {
      if (!literal("false")) return false;
      *out = Value::of(false);
      return true;
    }
    if (c == '"') {
      Value v;
      v.type = Type::String;
      if (!string(&v.string)) return false;
      *out = std::move(v);
      return true;
    }
    if (c == '[') {
      i++;
      Value v = Value::arrayOf();
      skip();
      if (i < text.size() && text[i] == ']') {
        i++;
        *out = std::move(v);
        return true;
      }
      for (;;) {
        Value item;
        if (!value(&item, depth + 1)) return false;
        v.array.push_back(std::move(item));
        skip();
        if (i >= text.size()) return fail("an array with no closing bracket");
        if (text[i] == ',') { i++; continue; }
        if (text[i] == ']') { i++; break; }
        return fail("expected ',' or ']'");
      }
      *out = std::move(v);
      return true;
    }
    if (c == '{') {
      i++;
      Value v = Value::objectOf();
      skip();
      if (i < text.size() && text[i] == '}') {
        i++;
        *out = std::move(v);
        return true;
      }
      for (;;) {
        skip();
        std::string key;
        if (!string(&key)) return false;
        skip();
        if (i >= text.size() || text[i] != ':') return fail("expected ':'");
        i++;
        Value item;
        if (!value(&item, depth + 1)) return false;
        v.object.emplace_back(std::move(key), std::move(item));
        skip();
        if (i >= text.size()) return fail("an object with no closing brace");
        if (text[i] == ',') { i++; continue; }
        if (text[i] == '}') { i++; break; }
        return fail("expected ',' or '}'");
      }
      *out = std::move(v);
      return true;
    }
    if (c == '-' || isDigit(c)) {
      double d = 0.0;
      if (!number(&d)) return false;
      *out = Value::of(d);
      return true;
    }
    return fail("expected a value");
  }
};

void quote(const std::string& s, std::string* out) {
  *out += '"';
  for (unsigned char c : s) {
    switch (c) {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\b': *out += "\\b"; break;
      case '\f': *out += "\\f"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          std::snprintf(b, sizeof b, "\\u%04x", (unsigned)c);
          *out += b;
        } else {
          *out += (char)c;
        }
    }
  }
  *out += '"';
}

void number(double d, std::string* out) {
  if (d == 0.0) {   // also -0: a set has no use for the sign
    *out += '0';
    return;
  }
  char b[40];
  if (d == std::floor(d) && std::fabs(d) < 9.0e15) {
    std::snprintf(b, sizeof b, "%.0f", d);
  } else {
    std::snprintf(b, sizeof b, "%.17g", d);
  }
  // printf also reads the locale's decimal point: in a comma locale this would write `131,5`, which is not JSON and
  // nothing (not even this app) could read back. A JSON number has only digits and '.', so a comma can only be that.
  for (char* c = b; *c; c++)
    if (*c == ',') *c = '.';
  *out += b;
}

void indentLine(int indent, int level, std::string* out) {
  if (indent < 0) return;
  *out += '\n';
  out->append((size_t)(indent * level), ' ');
}

void emit(const Value& v, int indent, int level, std::string* out) {
  switch (v.type) {
    case Type::Null: *out += "null"; return;
    case Type::Bool: *out += v.boolean ? "true" : "false"; return;
    case Type::Number: number(v.number, out); return;
    case Type::String: quote(v.string, out); return;
    case Type::Array: {
      *out += '[';
      if (v.array.empty()) { *out += ']'; return; }
      for (size_t i = 0; i < v.array.size(); i++) {
        if (i) *out += ',';
        indentLine(indent, level + 1, out);
        emit(v.array[i], indent, level + 1, out);
      }
      indentLine(indent, level, out);
      *out += ']';
      return;
    }
    case Type::Object: {
      *out += '{';
      if (v.object.empty()) { *out += '}'; return; }
      for (size_t i = 0; i < v.object.size(); i++) {
        if (i) *out += ',';
        indentLine(indent, level + 1, out);
        quote(v.object[i].first, out);
        *out += ':';
        if (indent >= 0) *out += ' ';
        emit(v.object[i].second, indent, level + 1, out);
      }
      indentLine(indent, level, out);
      *out += '}';
      return;
    }
  }
}

}  // namespace

Value Value::null() { return Value(); }

Value Value::of(bool v) {
  Value r;
  r.type = Type::Bool;
  r.boolean = v;
  return r;
}

Value Value::of(double v) {
  Value r;
  r.type = Type::Number;
  r.number = v;
  return r;
}

Value Value::of(std::string v) {
  Value r;
  r.type = Type::String;
  r.string = std::move(v);
  return r;
}

Value Value::arrayOf() {
  Value r;
  r.type = Type::Array;
  return r;
}

Value Value::objectOf() {
  Value r;
  r.type = Type::Object;
  return r;
}

const Value* Value::find(const char* key) const {
  if (type != Type::Object) return nullptr;
  for (const auto& kv : object)
    if (kv.first == key) return &kv.second;
  return nullptr;
}

Value* Value::find(const char* key) {
  if (type != Type::Object) return nullptr;
  for (auto& kv : object)
    if (kv.first == key) return &kv.second;
  return nullptr;
}

void Value::set(const std::string& key, Value value) {
  if (type != Type::Object) {
    type = Type::Object;
    object.clear();
  }
  if (Value* old = find(key.c_str())) {
    *old = std::move(value);
    return;
  }
  object.emplace_back(key, std::move(value));
}

double Value::num(double fallback) const { return type == Type::Number ? number : fallback; }
bool Value::flag(bool fallback) const { return type == Type::Bool ? boolean : fallback; }
std::string Value::text(const std::string& fallback) const { return type == Type::String ? string : fallback; }

bool parse(const std::string& text, Value* out, std::string* error) {
  if (!out) return false;
  Parser p(text);
  // A UTF-8 BOM is not JSON, but Windows editors write one and a set is a person's file: skip it, once, at the start.
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
      (unsigned char)text[2] == 0xBF)
    p.i = 3;
  Value v;
  if (!p.value(&v, 0)) {
    if (error) *error = p.error;
    return false;
  }
  p.skip();
  if (p.i != text.size()) {
    if (error) *error = "trailing text after the JSON value at byte " + std::to_string(p.i);
    return false;
  }
  *out = std::move(v);
  if (error) error->clear();
  return true;
}

std::string write(const Value& value, int indent) {
  std::string out;
  emit(value, indent, 0, &out);
  if (indent >= 0) out += '\n';
  return out;
}

}  // namespace json
}  // namespace tp
