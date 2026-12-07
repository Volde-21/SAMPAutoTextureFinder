#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace satf::str {

inline bool IsSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

inline char ToLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline std::string_view Trim(std::string_view s)
{
    while (!s.empty() && IsSpace(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back()))
        s.remove_suffix(1);
    return s;
}

inline std::string Lower(std::string_view s)
{
    std::string result(s);
    for (char& c : result)
        c = ToLower(c);
    return result;
}

inline bool EqualsI(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (ToLower(a[i]) != ToLower(b[i]))
            return false;
    }
    return true;
}

inline bool EndsWithI(std::string_view s, std::string_view suffix)
{
    return s.size() >= suffix.size() && EqualsI(s.substr(s.size() - suffix.size()), suffix);
}

// Memecah baris berdasarkan spasi/tab/koma (format .ide dan .dat GTA).
inline std::vector<std::string_view> SplitFields(std::string_view line)
{
    std::vector<std::string_view> fields;
    size_t pos = 0;
    while (pos < line.size())
    {
        while (pos < line.size() && (IsSpace(line[pos]) || line[pos] == ','))
            ++pos;
        const size_t start = pos;
        while (pos < line.size() && !IsSpace(line[pos]) && line[pos] != ',')
            ++pos;
        if (pos > start)
            fields.push_back(line.substr(start, pos - start));
    }
    return fields;
}

// Memanggil fn(std::string_view line) untuk setiap baris (CRLF/LF), tanpa komentar '#'.
template <typename Fn>
void ForEachLine(std::string_view text, Fn&& fn)
{
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos)
            end = text.size();

        std::string_view line = text.substr(pos, end - pos);
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos)
            line = line.substr(0, hash);
        line = Trim(line);
        if (!line.empty())
            fn(line);

        pos = end + 1;
    }
}

inline std::string NormalizeSlashes(std::string_view path)
{
    std::string result(path);
    for (char& c : result)
    {
        if (c == '/')
            c = '\\';
    }
    return result;
}

inline std::string FileName(std::string_view path)
{
    const size_t slash = path.find_last_of("\\/");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

inline std::string FileStem(std::string_view path)
{
    std::string name = FileName(path);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0)
        name.resize(dot);
    return name;
}

inline bool IsAbsolutePath(std::string_view path)
{
    return (path.size() >= 2 && path[1] == ':') || (path.size() >= 2 && path[0] == '\\' && path[1] == '\\');
}

} // namespace satf::str
