#pragma once
// 资产层私有 JSON 解析器（P0 无第三方 JSON 依赖）：对象/数组/数字/字符串/布尔/null。
#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace stratum::asset::json {

struct Value {
  enum class Type { Null, Bool, Number, String, Array, Object };

  Type type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<Value> array;
  std::map<std::string, Value> object;

  bool IsNull() const { return type == Type::Null; }
  bool IsNumber() const { return type == Type::Number; }
  bool IsString() const { return type == Type::String; }
  bool IsArray() const { return type == Type::Array; }
  bool IsObject() const { return type == Type::Object; }

  const Value* Find(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
  }

  double NumberOr(double fallback) const { return type == Type::Number ? number : fallback; }
  bool BoolOr(bool fallback) const { return type == Type::Bool ? boolean : fallback; }
  std::string StringOr(const std::string& fallback) const { return type == Type::String ? string : fallback; }
};

class Parser {
 public:
  explicit Parser(const std::string& text) : m_text(text) {}

  bool Parse(Value* out, std::string* error) {
    SkipSpace();
    if (!ParseValue(out, 0)) {
      Fail(error);
      return false;
    }
    SkipSpace();
    if (m_pos != m_text.size()) {
      m_message = "trailing characters";
      Fail(error);
      return false;
    }
    return true;
  }

 private:
  void SkipSpace() {
    while (m_pos < m_text.size()) {
      const char c = m_text[m_pos];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        ++m_pos;
      } else {
        break;
      }
    }
  }

  bool Fail(std::string* error) {
    if (error != nullptr) {
      *error = m_message + " at byte " + std::to_string(m_pos);
    }
    return false;
  }

  bool ParseValue(Value* out, int depth) {
    if (depth > 64) {
      m_message = "nesting too deep";
      return false;
    }
    if (m_pos >= m_text.size()) {
      m_message = "unexpected end";
      return false;
    }
    switch (m_text[m_pos]) {
      case '{': return ParseObject(out, depth);
      case '[': return ParseArray(out, depth);
      case '"': {
        out->type = Value::Type::String;
        return ParseString(&out->string);
      }
      case 't':
        if (m_text.compare(m_pos, 4, "true") == 0) {
          out->type = Value::Type::Bool;
          out->boolean = true;
          m_pos += 4;
          return true;
        }
        break;
      case 'f':
        if (m_text.compare(m_pos, 5, "false") == 0) {
          out->type = Value::Type::Bool;
          out->boolean = false;
          m_pos += 5;
          return true;
        }
        break;
      case 'n':
        if (m_text.compare(m_pos, 4, "null") == 0) {
          out->type = Value::Type::Null;
          m_pos += 4;
          return true;
        }
        break;
      default: break;
    }
    if (m_text[m_pos] == '-' || std::isdigit(static_cast<unsigned char>(m_text[m_pos])) != 0) {
      return ParseNumber(out);
    }
    m_message = "unexpected token";
    return false;
  }

  bool ParseNumber(Value* out) {
    const char* begin = m_text.c_str() + m_pos;
    char* end = nullptr;
    const double value = std::strtod(begin, &end);
    if (end == begin) {
      m_message = "bad number";
      return false;
    }
    m_pos += static_cast<std::size_t>(end - begin);
    out->type = Value::Type::Number;
    out->number = value;
    return true;
  }

  static bool ReadHex4(const std::string& text, std::size_t pos, unsigned* out) {
    if (pos + 4 > text.size()) return false;
    unsigned value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
      const char c = text[pos + i];
      value <<= 4;
      if (c >= '0' && c <= '9') {
        value |= static_cast<unsigned>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        value |= static_cast<unsigned>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        value |= static_cast<unsigned>(c - 'A' + 10);
      } else {
        return false;
      }
    }
    *out = value;
    return true;
  }

  static void AppendUtf8(std::string* out, unsigned codepoint) {
    if (codepoint <= 0x7Fu) {
      out->push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FFu) {
      out->push_back(static_cast<char>(0xC0u | (codepoint >> 6)));
      out->push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
    } else if (codepoint <= 0xFFFFu) {
      out->push_back(static_cast<char>(0xE0u | (codepoint >> 12)));
      out->push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
      out->push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
    } else {
      out->push_back(static_cast<char>(0xF0u | (codepoint >> 18)));
      out->push_back(static_cast<char>(0x80u | ((codepoint >> 12) & 0x3Fu)));
      out->push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
      out->push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
    }
  }

  bool ParseString(std::string* out) {
    ++m_pos;  // opening quote
    out->clear();
    while (m_pos < m_text.size()) {
      const char c = m_text[m_pos++];
      if (c == '"') return true;
      if (c != '\\') {
        out->push_back(c);
        continue;
      }
      if (m_pos >= m_text.size()) break;
      const char esc = m_text[m_pos++];
      switch (esc) {
        case '"': out->push_back('"'); break;
        case '\\': out->push_back('\\'); break;
        case '/': out->push_back('/'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'n': out->push_back('\n'); break;
        case 'r': out->push_back('\r'); break;
        case 't': out->push_back('\t'); break;
        case 'u': {
          unsigned codepoint = 0;
          if (!ReadHex4(m_text, m_pos, &codepoint)) {
            m_message = "bad \\u escape";
            return false;
          }
          m_pos += 4;
          if (codepoint >= 0xD800u && codepoint <= 0xDBFFu && m_pos + 6 <= m_text.size() &&
              m_text[m_pos] == '\\' && m_text[m_pos + 1] == 'u') {
            unsigned low = 0;
            if (ReadHex4(m_text, m_pos + 2, &low) && low >= 0xDC00u && low <= 0xDFFFu) {
              codepoint = 0x10000u + ((codepoint - 0xD800u) << 10) + (low - 0xDC00u);
              m_pos += 6;
            }
          }
          AppendUtf8(out, codepoint);
          break;
        }
        default:
          m_message = "bad escape";
          return false;
      }
    }
    m_message = "unterminated string";
    return false;
  }

  bool ParseArray(Value* out, int depth) {
    ++m_pos;  // '['
    out->type = Value::Type::Array;
    out->array.clear();
    SkipSpace();
    if (m_pos < m_text.size() && m_text[m_pos] == ']') {
      ++m_pos;
      return true;
    }
    while (true) {
      Value element;
      if (!ParseValue(&element, depth + 1)) return false;
      out->array.push_back(std::move(element));
      SkipSpace();
      if (m_pos >= m_text.size()) {
        m_message = "unterminated array";
        return false;
      }
      const char c = m_text[m_pos++];
      if (c == ']') return true;
      if (c != ',') {
        m_message = "expected ',' or ']'";
        return false;
      }
      SkipSpace();
    }
  }

  bool ParseObject(Value* out, int depth) {
    ++m_pos;  // '{'
    out->type = Value::Type::Object;
    out->object.clear();
    SkipSpace();
    if (m_pos < m_text.size() && m_text[m_pos] == '}') {
      ++m_pos;
      return true;
    }
    while (true) {
      SkipSpace();
      if (m_pos >= m_text.size() || m_text[m_pos] != '"') {
        m_message = "expected object key";
        return false;
      }
      std::string key;
      if (!ParseString(&key)) return false;
      SkipSpace();
      if (m_pos >= m_text.size() || m_text[m_pos] != ':') {
        m_message = "expected ':'";
        return false;
      }
      ++m_pos;
      SkipSpace();
      Value value;
      if (!ParseValue(&value, depth + 1)) return false;
      out->object.emplace(std::move(key), std::move(value));
      SkipSpace();
      if (m_pos >= m_text.size()) {
        m_message = "unterminated object";
        return false;
      }
      const char c = m_text[m_pos++];
      if (c == '}') return true;
      if (c != ',') {
        m_message = "expected ',' or '}'";
        return false;
      }
    }
  }

  const std::string& m_text;
  std::size_t m_pos = 0;
  std::string m_message;
};

inline bool Parse(const std::string& text, Value* out, std::string* error) {
  Parser parser(text);
  return parser.Parse(out, error);
}

}  // namespace stratum::asset::json
