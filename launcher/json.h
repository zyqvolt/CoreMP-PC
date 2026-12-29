#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace saol::json {

struct Number { std::string_view text; };
struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value, std::less<>>;
struct Value : std::variant<std::nullptr_t, bool, Number, std::string, Array, Object> {
    using variant::variant;
};

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    Value parse()
    {
        auto result = value(0);
        whitespace();
        if (!input_.empty())
            fail();
        return result;
    }

private:
    std::string_view input_;

    [[noreturn]] static void fail() { throw std::runtime_error("Invalid open.mp JSON response."); }
    char peek() const { return input_.empty() ? '\0' : input_.front(); }

    bool consume(char expected)
    {
        if (input_.empty() || input_.front() != expected)
            return false;
        input_.remove_prefix(1);
        return true;
    }

    void expect(char expected)
    {
        if (!consume(expected))
            fail();
    }

    void literal(std::string_view expected)
    {
        if (input_.substr(0, expected.size()) != expected)
            fail();
        input_.remove_prefix(expected.size());
    }

    void whitespace()
    {
        while (peek() == ' ' || peek() == '\n' || peek() == '\r' || peek() == '\t')
            input_.remove_prefix(1);
    }

    Value value(unsigned depth)
    {
        if (depth > 32)
            fail();
        whitespace();
        switch (peek()) {
        case '"': return string();
        case 't': literal("true"); return true;
        case 'f': literal("false"); return false;
        case 'n': literal("null"); return nullptr;
        case '[': {
            Array items;
            expect('[');
            whitespace();
            if (!consume(']')) {
                do {
                    items.push_back(value(depth + 1));
                    whitespace();
                } while (consume(','));
                expect(']');
            }
            return items;
        }
        case '{': {
            Object fields;
            expect('{');
            whitespace();
            if (!consume('}')) {
                do {
                    whitespace();
                    auto key = string();
                    whitespace();
                    expect(':');
                    fields.insert_or_assign(std::move(key), value(depth + 1));
                    whitespace();
                } while (consume(','));
                expect('}');
            }
            return fields;
        }
        default: return number();
        }
    }

    static bool digit(char c) { return c >= '0' && c <= '9'; }

    void digits()
    {
        if (!digit(peek()))
            fail();
        do {
            input_.remove_prefix(1);
        } while (digit(peek()));
    }

    Number number()
    {
        const auto start = input_;
        consume('-');
        if (!consume('0'))
            digits();
        if (consume('.'))
            digits();
        if (consume('e') || consume('E')) {
            if (!consume('+'))
                consume('-');
            digits();
        }
        return {start.substr(0, start.size() - input_.size())};
    }

    uint32_t hex4()
    {
        uint32_t result = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = peek();
            unsigned digitValue;
            if (digit(c))
                digitValue = c - '0';
            else if (c >= 'a' && c <= 'f')
                digitValue = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                digitValue = c - 'A' + 10;
            else
                fail();
            input_.remove_prefix(1);
            result = (result << 4) | digitValue;
        }
        return result;
    }

    static void appendUtf8(std::string& result, uint32_t cp)
    {
        if (cp < 0x80) {
            result += static_cast<char>(cp);
        } else {
            const int continuation = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            const unsigned leading[] = {0, 0xc0, 0xe0, 0xf0};
            result += static_cast<char>(leading[continuation] | (cp >> (continuation * 6)));
            for (int shift = (continuation - 1) * 6; shift >= 0; shift -= 6)
                result += static_cast<char>(0x80 | ((cp >> shift) & 0x3f));
        }
    }

    void appendRaw(std::string& result, unsigned char first)
    {
        if (first < 0x80) {
            result += static_cast<char>(first);
            return;
        }
        const int count = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (first < 0xc2 || first > 0xf4 || input_.size() < static_cast<size_t>(count))
            fail();
        uint32_t cp = first & (0x7f >> (count + 1));
        for (int i = 0; i < count; ++i) {
            const auto next = static_cast<unsigned char>(input_[i]);
            if ((next & 0xc0) != 0x80)
                fail();
            cp = (cp << 6) | (next & 0x3f);
        }
        const uint32_t minimum[] = {0, 0x80, 0x800, 0x10000};
        if (cp < minimum[count] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            fail();
        result += static_cast<char>(first);
        result.append(input_.substr(0, count));
        input_.remove_prefix(count);
    }

    std::string string()
    {
        expect('"');
        std::string result;
        while (!consume('"')) {
            const auto c = static_cast<unsigned char>(peek());
            if (c < 0x20)
                fail();
            input_.remove_prefix(1);
            if (c != '\\') {
                appendRaw(result, c);
                continue;
            }
            const char escape = peek();
            if (!escape)
                fail();
            input_.remove_prefix(1);
            switch (escape) {
            case '"': case '\\': case '/': result += escape; break;
            case 'b': result += '\b'; break;
            case 'f': result += '\f'; break;
            case 'n': result += '\n'; break;
            case 'r': result += '\r'; break;
            case 't': result += '\t'; break;
            case 'u': {
                uint32_t cp = hex4();
                if (cp >= 0xd800 && cp <= 0xdbff) {
                    literal("\\u");
                    const uint32_t low = hex4();
                    if (low < 0xdc00 || low > 0xdfff)
                        fail();
                    cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
                } else if (cp >= 0xdc00 && cp <= 0xdfff) {
                    fail();
                }
                appendUtf8(result, cp);
                break;
            }
            default: fail();
            }
        }
        return result;
    }
};

}
