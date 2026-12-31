#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

class BUJson
{
public:
    enum class Type
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object
    };
    using Member = std::pair<std::string, BUJson>;

    BUJson() = default;
    BUJson(bool value) : type(Type::Bool), number(value) {}
    BUJson(double value) : type(Type::Number), number(value) {}
    BUJson(float value) : type(Type::Number), number(value), isFloat(true) {}
    BUJson(int value) : type(Type::Number), number(value) {}
    BUJson(uint32_t value) : type(Type::Number), number(value) {}
    BUJson(uint64_t value) : type(Type::Number), number(static_cast<double>(value)) {}
    BUJson(std::string value) : type(Type::String), text(std::move(value)) {}
    BUJson(const char* value) : type(Type::String), text(value) {}
    static BUJson Array(std::vector<BUJson> items = {})
    {
        BUJson json;
        json.type = Type::Array;
        json.items = std::move(items);
        return json;
    }
    static BUJson Object(std::vector<Member> members = {})
    {
        BUJson json;
        json.type = Type::Object;
        json.members = std::move(members);
        return json;
    }

    Type GetType() const { return type; }
    bool IsNull() const { return type == Type::Null; }
    bool IsString() const { return type == Type::String; }

    bool AsBool() const { return Expect(Type::Bool).number != 0; }
    double AsNumber() const { return Expect(Type::Number).number; }
    float AsFloat() const { return static_cast<float>(AsNumber()); }
    uint32_t AsIndex() const
    {
        const double value = AsNumber();
        if (!(value >= 0) || value > UINT32_MAX || value != std::floor(value))
            throw std::runtime_error("JSON: expected a whole number.");
        return static_cast<uint32_t>(value);
    }
    const std::string& AsString() const { return Expect(Type::String).text; }
    const std::vector<BUJson>& Items() const { return Expect(Type::Array).items; }
    const std::vector<Member>& Members() const { return Expect(Type::Object).members; }

    const BUJson* Find(const std::string& name) const
    {
        for (const Member& member : Expect(Type::Object).members)
            if (member.first == name)
                return &member.second;
        return nullptr;
    }
    const BUJson& operator[](const std::string& name) const
    {
        if (const BUJson* found = Find(name))
            return *found;
        throw std::runtime_error("JSON: \"" + name + "\" is missing.");
    }
    BUJson& Set(const std::string& name, BUJson value)
    {
        members.emplace_back(name, std::move(value));
        return *this;
    }
    BUJson& Add(BUJson value)
    {
        items.push_back(std::move(value));
        return *this;
    }

    std::string Write(bool pretty = false) const
    {
        std::string out;
        WriteTo(out, pretty, 0);
        if (pretty)
            out += '\n';
        return out;
    }
    static BUJson Parse(const std::string& source)
    {
        Parser parser{source};
        if (source.compare(0, 3, "\xEF\xBB\xBF") == 0)
            parser.at = 3;
        BUJson json = parser.Value(0);
        parser.Space();
        if (parser.at != source.size())
            parser.Fail("text after the end");
        return json;
    }

private:
    struct Parser
    {
        const std::string& source;
        size_t at = 0;

        [[noreturn]] void Fail(const char* what) const
        {
            size_t line = 1;
            for (size_t i = 0; i < at && i < source.size(); ++i)
                line += source[i] == '\n';
            throw std::runtime_error("JSON: " + std::string(what) + " in line " + std::to_string(line) + ".");
        }
        void Space()
        {
            while (at < source.size() &&
                   (source[at] == ' ' || source[at] == '\n' || source[at] == '\r' || source[at] == '\t'))
                ++at;
        }
        bool Take(char c)
        {
            Space();
            if (at >= source.size() || source[at] != c)
                return false;
            ++at;
            return true;
        }
        bool Word(const char* word)
        {
            const size_t length = std::char_traits<char>::length(word);
            if (source.compare(at, length, word) != 0)
                return false;
            at += length;
            return true;
        }
        uint32_t Hex4()
        {
            uint32_t code = 0;
            const char* const begin = source.data() + at;
            if (source.size() - at < 4 || std::from_chars(begin, begin + 4, code, 16).ptr != begin + 4)
                Fail("a wrong \\u");
            at += 4;
            return code;
        }
        std::string String()
        {
            std::string out;
            for (;;)
            {
                if (at >= source.size() || static_cast<unsigned char>(source[at]) < 0x20)
                    Fail("a text without end");
                const char c = source[at++];
                if (c == '"')
                    return out;
                if (c != '\\')
                {
                    out += c;
                    continue;
                }
                if (at >= source.size())
                    Fail("a text without end");
                const char escaped = source[at++];
                static const std::string from = "\"\\/bfnrt", to = "\"\\/\b\f\n\r\t";
                if (const size_t index = from.find(escaped); index != std::string::npos)
                    out += to[index];
                else if (escaped == 'u')
                {
                    uint32_t code = Hex4();
                    if (code >= 0xD800 && code < 0xDC00 && Word("\\u"))
                        code = 0x10000 + ((code - 0xD800) << 10) + (Hex4() - 0xDC00);
                    if (code < 0x80)
                        out += char(code);
                    else if (code < 0x800)
                        out += {char(0xC0 | code >> 6), char(0x80 | (code & 63))};
                    else if (code < 0x10000)
                        out += {char(0xE0 | code >> 12), char(0x80 | (code >> 6 & 63)), char(0x80 | (code & 63))};
                    else
                        out += {char(0xF0 | (code >> 18 & 7)), char(0x80 | (code >> 12 & 63)),
                                char(0x80 | (code >> 6 & 63)), char(0x80 | (code & 63))};
                }
                else
                    Fail("a wrong escape");
            }
        }
        BUJson Value(int depth)
        {
            if (depth > 64)
                Fail("too many levels");
            Space();
            if (Take('{'))
            {
                BUJson json = Object();
                if (Take('}'))
                    return json;
                do
                {
                    if (!Take('"'))
                        Fail("a name is missing");
                    std::string name = String();
                    if (!Take(':'))
                        Fail("a : is missing");
                    json.members.emplace_back(std::move(name), Value(depth + 1));
                } while (Take(','));
                if (!Take('}'))
                    Fail("a } or , is missing");
                return json;
            }
            if (Take('['))
            {
                BUJson json = Array();
                if (Take(']'))
                    return json;
                do
                    json.items.push_back(Value(depth + 1));
                while (Take(','));
                if (!Take(']'))
                    Fail("a ] or , is missing");
                return json;
            }
            if (Take('"'))
                return BUJson(String());
            if (Word("true"))
                return BUJson(true);
            if (Word("false"))
                return BUJson(false);
            if (Word("null"))
                return BUJson();
            return BUJson(Number());
        }
        double Number()
        {
            double value = 0;
#ifdef __cpp_lib_to_chars
            const auto result = std::from_chars(source.data() + at, source.data() + source.size(), value);
            const bool isValid = result.ec == std::errc();
            const size_t end = static_cast<size_t>(result.ptr - source.data());
#else
            // The library of macOS reads only integers with from_chars
            const std::string text = source.substr(at, source.find_first_not_of("+-.0123456789eE", at) - at);
            char* stop = nullptr;
            value = std::strtod(text.c_str(), &stop);
            const bool isValid = stop != text.c_str() && text[0] != '+';
            const size_t end = at + static_cast<size_t>(stop - text.c_str());
#endif
            if (!isValid || !std::isfinite(value))
                Fail("a wrong value");
            at = end;
            return value;
        }
    };

    const BUJson& Expect(Type wanted) const
    {
        static const char* const names[] = {"nothing", "true or false", "a number", "a text", "a list", "an object"};
        if (type != wanted)
            throw std::runtime_error(std::string("JSON: expected ") + names[int(wanted)] + ", found " +
                                     names[int(type)] + ".");
        return *this;
    }
    static void WriteString(std::string& out, const std::string& text)
    {
        out += '"';
        for (const char c : text)
        {
            if (c == '"' || c == '\\')
                out += {'\\', c};
            else if (static_cast<unsigned char>(c) < 0x20)
            {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", unsigned(c));
                out += escaped;
            }
            else
                out += c;
        }
        out += '"';
    }
    void WriteTo(std::string& out, bool pretty, int depth) const
    {
        const auto line = [&](int indent)
        {
            if (pretty)
                out.append(1, '\n').append(size_t(indent) * 2, ' ');
        };
        switch (type)
        {
        case Type::Null: out += "null"; return;
        case Type::Bool: out += number != 0 ? "true" : "false"; return;
        case Type::Number:
        {
            if (!std::isfinite(number))
                throw std::runtime_error("JSON can't hold a number that is not finite.");
            if (number == 0)
            {
                out += '0';
                return;
            }
            char digits[40];
            if (!isFloat && number == std::floor(number) && std::abs(number) < 1e15)
            {
                out.append(digits, std::to_chars(digits, digits + sizeof(digits), static_cast<int64_t>(number)).ptr);
                return;
            }
            const auto end = isFloat ? std::to_chars(digits, digits + sizeof(digits), static_cast<float>(number)).ptr
                                     : std::to_chars(digits, digits + sizeof(digits), number).ptr;
            out.append(digits, end);
            return;
        }
        case Type::String: WriteString(out, text); return;
        case Type::Array:
        {
            bool isPlain = true;
            for (const BUJson& item : items)
                isPlain &= item.type < Type::Array;
            out += '[';
            for (size_t i = 0; i < items.size(); ++i)
            {
                if (i)
                    out += pretty && isPlain ? ", " : ",";
                if (!isPlain)
                    line(depth + 1);
                items[i].WriteTo(out, pretty, depth + 1);
            }
            if (!isPlain)
                line(depth);
            out += ']';
            return;
        }
        case Type::Object:
            out += '{';
            for (size_t i = 0; i < members.size(); ++i)
            {
                if (i)
                    out += ',';
                line(depth + 1);
                WriteString(out, members[i].first);
                out += pretty ? ": " : ":";
                members[i].second.WriteTo(out, pretty, depth + 1);
            }
            if (!members.empty())
                line(depth);
            out += '}';
            return;
        }
    }

    Type type = Type::Null;
    double number = 0;
    bool isFloat = false;
    std::string text;
    std::vector<BUJson> items;
    std::vector<Member> members;
};
