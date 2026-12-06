// A small JSON value, parser and writer for the set file (phase 1). The host's bridge scanner is not enough here: a
// .tpset is nested (tracks, scenes, clips, a grid), and it has to be written back exactly enough to round-trip.
//
// MIT-only dependencies (docs/IF-SOLD.md): this is the app's own code, no library. It is deliberately small: the
// values a set needs (null, bool, number, string, array, object), a depth limit, and errors that say where. It is
// not a general-purpose parser for the engine's song text.
#ifndef TP_SESSION_JSON_H
#define TP_SESSION_JSON_H

#include <string>
#include <utility>
#include <vector>

namespace tp {
namespace json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
  Type type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<Value> array;
  std::vector<std::pair<std::string, Value>> object;   // insertion order, as written and read

  Value() = default;
  static Value null();
  static Value of(bool v);
  static Value of(double v);
  static Value of(int v) { return of((double)v); }
  static Value of(std::string v);
  static Value arrayOf();
  static Value objectOf();

  bool isNull() const { return type == Type::Null; }
  bool isBool() const { return type == Type::Bool; }
  bool isNumber() const { return type == Type::Number; }
  bool isString() const { return type == Type::String; }
  bool isArray() const { return type == Type::Array; }
  bool isObject() const { return type == Type::Object; }

  // Object lookup; nullptr when this is not an object or the key is absent.
  const Value* find(const char* key) const;
  Value* find(const char* key);
  void set(const std::string& key, Value value);

  // Reads with a default when the value is missing or of another type (a set never fails to load over a field it
  // can default). Object::set is the writer's side.
  double num(double fallback) const;
  bool flag(bool fallback) const;
  std::string text(const std::string& fallback) const;
};

// Parses `text`; false leaves `out` untouched and, with `error`, says what and at which byte. A NUL is not required.
bool parse(const std::string& text, Value* out, std::string* error = nullptr);

// Compact when indent < 0; otherwise pretty-printed with that many spaces per level. Deterministic: object keys
// keep their insertion order.
std::string write(const Value& value, int indent = -1);

}  // namespace json
}  // namespace tp
#endif
