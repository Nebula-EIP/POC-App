/**
 * @file translator.cpp
 * @brief Implementation of the Translator class,
 * which provides internationalization (i18n)
 *
 * @author Created by NathanBezard
 * @date Created on 28-11-2026
 */


#include "i18n/translator.hpp"

#include <algorithm>
#include <fstream>

namespace i18n {

namespace {

std::string Trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    const auto last = s.find_last_not_of(" \t");
    return std::string(s.substr(first, last - first + 1));
}

std::string ParseValue(std::string value) {
    value = Trim(value);
    if (value.size() >= 2 && value.front() == '"') {
        // Double quotes: find the closing quote, handle escapes.
        std::string out;
        for (std::size_t i = 1; i < value.size(); ++i) {
            const char c = value[i];
            if (c == '\\' && i + 1 < value.size()) {
                const char n = value[++i];
                out += (n == 'n') ? '\n' : (n == 't') ? '\t' : n;
            } else if (c == '"') {
                break;
            } else {
                out += c;
            }
        }
        return out;
    }
    if (value.size() >= 2 && value.front() == '\'') {
        const auto end = value.find('\'', 1);
        return value.substr(1, end == std::string::npos ? end : end - 1);
    }
    // Plain scalar: drop a trailing " # comment".
    if (const auto hash = value.find(" #"); hash != std::string::npos) {
        value = Trim(value.substr(0, hash));
    }
    return value;
}

}  // namespace

Translator &Translator::GetInstance() {
    static Translator instance;
    return instance;
}

// Supports nested keys by indentation:
//   menu:
//     file: "Fichier"      -> "menu.file"
bool Translator::ParseFile(const std::filesystem::path &path, Table &out) {
    std::ifstream file(path);
    if (!file) return false;

    std::vector<std::pair<std::size_t, std::string>> parents;
    std::string line;
    bool first_line = true;
    while (std::getline(file, line)) {
        if (first_line && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        first_line = false;
        if (!line.empty() && line.back() == '\r') line.pop_back();

        const auto indent = line.find_first_not_of(' ');
        if (indent == std::string::npos || line[indent] == '#') continue;

        const auto colon = line.find(':', indent);
        if (colon == std::string::npos) continue;

        std::string key = Trim(line.substr(indent, colon - indent));
        const std::string value = Trim(line.substr(colon + 1));

        while (!parents.empty() && parents.back().first >= indent) {
            parents.pop_back();
        }
        if (value.empty()) {
            parents.emplace_back(indent, std::move(key));
            continue;
        }
        std::string full;
        for (const auto &[level, name] : parents) {
            (void)level;
            full += name + '.';
        }
        full += key;
        out[full] = ParseValue(value);
    }
    return true;
}

std::size_t Translator::LoadDirectory(const std::filesystem::path &folder) {
    tables_.clear();
    languages_.clear();

    std::error_code error;
    for (const auto &entry :
         std::filesystem::directory_iterator(folder, error)) {
        if (!entry.is_regular_file()) continue;
        const auto ext = entry.path().extension().string();
        if (ext != ".yaml" && ext != ".yml") continue;

        Table table;
        if (!ParseFile(entry.path(), table)) continue;

        const std::string code = entry.path().stem().string();
        const auto name = table.find("meta.name");
        languages_.push_back(
            {code, name != table.end() ? name->second : code});
        tables_[code] = std::move(table);
    }
    std::sort(languages_.begin(), languages_.end(),
              [](const auto &a, const auto &b) { return a.code_ < b.code_; });

    if (!tables_.contains(current_)) {
        if (tables_.contains(fallback_)) {
            current_ = fallback_;
        } else if (!languages_.empty()) {
            current_ = languages_.front().code_;
        }
    }
    return languages_.size();
}

bool Translator::SetLanguage(const std::string &code) {
    if (!tables_.contains(code)) return false;
    current_ = code;
    return true;
}

const std::string *Translator::Find(const std::string &lang,
                                    std::string_view key) const {
    const auto table = tables_.find(lang);
    if (table == tables_.end()) return nullptr;
    const auto it = table->second.find(std::string(key));
    return it == table->second.end() ? nullptr : &it->second;
}

std::string Translator::Translate(std::string_view key) const {
    if (const auto *text = Find(current_, key)) return *text;
    if (const auto *text = Find(fallback_, key)) return *text;
    return std::string(key);  // Missing key: visible in the UI, easy to spot.
}

}  // namespace i18n