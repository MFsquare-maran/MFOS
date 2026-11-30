#include "IniFile.h"
#include <cstdlib>
#include <cstdio>
#include <cmath>

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

int IniFile::find(const std::string& key) const {
    for (size_t i = 0; i < items_.size(); i++) if (items_[i].first == key) return (int)i;
    return -1;
}

int IniFile::parse(const std::string& text) {
    int bad = 0;
    std::string section;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = trim(text.substr(pos, e - pos));
        pos = e + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            size_t c = line.find(']');
            if (c == std::string::npos) { bad++; continue; }
            section = lower(trim(line.substr(1, c - 1)));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos || section.empty()) { bad++; continue; }
        std::string k = lower(trim(line.substr(0, eq)));
        std::string v = trim(line.substr(eq + 1));
        if (k.empty()) { bad++; continue; }
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
        set(section + "." + k, v);
    }
    return bad;
}

std::string IniFile::serialize() const {
    std::string out;
    std::vector<std::string> done;
    for (const auto& it : items_) {
        size_t d = it.first.find('.');
        std::string sec = d == std::string::npos ? "" : it.first.substr(0, d);
        bool seen = false;
        for (const auto& s : done) if (s == sec) seen = true;
        if (seen) continue;
        done.push_back(sec);
        if (!out.empty()) out += "\n";
        out += "[" + sec + "]\n";
        for (const auto& jt : items_) {
            size_t d2 = jt.first.find('.');
            std::string s2 = d2 == std::string::npos ? "" : jt.first.substr(0, d2);
            if (s2 != sec) continue;
            out += jt.first.substr(d2 + 1) + " = " + jt.second + "\n";
        }
    }
    return out;
}

bool IniFile::has(const std::string& key) const { return find(lower(key)) >= 0; }

std::string IniFile::get(const std::string& key, const std::string& def) const {
    int i = find(lower(key));
    return i < 0 ? def : items_[i].second;
}

double IniFile::getNum(const std::string& key, double def) const {
    int i = find(lower(key));
    if (i < 0) return def;
    const char* s = items_[i].second.c_str();
    char* end = nullptr;
    double v = std::strtod(s, &end);
    if (end == s || *end != '\0' || !std::isfinite(v)) return def;
    return v;
}

void IniFile::set(const std::string& key, const std::string& value) {
    std::string k = lower(key);
    int i = find(k);
    if (i >= 0) items_[i].second = value; else items_.push_back({k, value});
}

void IniFile::setNum(const std::string& key, double value) {
    char b[40];
    snprintf(b, sizeof b, "%.6g", value);
    set(key, b);
}

void IniFile::remove(const std::string& key) {
    int i = find(lower(key));
    if (i >= 0) items_.erase(items_.begin() + i);
}
