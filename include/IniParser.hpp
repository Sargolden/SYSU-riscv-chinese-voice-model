#pragma once

#include <string>
#include <map>
#include <fstream>
#include <cstring>
#include <cctype>
#include <stdexcept>

/**
 * @brief 轻量级 INI 配置文件解析器
 *
 * 零外部依赖，手写解析，支持：
 * - [section] 节
 * - key = value 键值对
 * - # 和 ; 注释
 * - 首尾空白自动裁剪
 *
 * 用法：
 * @code
 *   IniParser ini;
 *   if (ini.load("config/default.ini")) {
 *       int asr_threads = ini.getInt("asr", "threads", 2);
 *       std::string model = ini.get("models", "llm");
 *   }
 * @endcode
 */
class IniParser {
public:
    IniParser() = default;

    bool load(const std::string& path) {
        std::ifstream f(path);
        if (!f) return false;

        data_.clear();
        std::string line, section;

        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty()) continue;
            if (line[0] == '#' || line[0] == ';') continue;

            // [section]
            if (line[0] == '[' && line.back() == ']') {
                section = trim(line.substr(1, line.size() - 2));
                continue;
            }

            // key = value
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;

            std::string key = trim(line.substr(0, eq));
            std::string val = trim(line.substr(eq + 1));
            if (!key.empty() && !section.empty()) {
                data_[section][key] = val;
            }
        }
        return true;
    }

    std::string get(const std::string& section, const std::string& key,
                    const std::string& default_val = "") const {
        auto si = data_.find(section);
        if (si == data_.end()) return default_val;
        auto ki = si->second.find(key);
        if (ki == si->second.end()) return default_val;
        return ki->second;
    }

    int getInt(const std::string& section, const std::string& key, int default_val = 0) const {
        std::string s = get(section, key);
        if (s.empty()) return default_val;
        try {
            size_t used = 0;
            const int value = std::stoi(s, &used);
            if (used != s.size()) throw std::invalid_argument("trailing characters");
            return value;
        } catch (const std::exception&) {
            throw std::invalid_argument("Invalid integer: [" + section + "] " + key + "=" + s);
        }
    }

    float getFloat(const std::string& section, const std::string& key, float default_val = 0.0f) const {
        std::string s = get(section, key);
        if (s.empty()) return default_val;
        try {
            size_t used = 0;
            const float value = std::stof(s, &used);
            if (used != s.size()) throw std::invalid_argument("trailing characters");
            return value;
        } catch (const std::exception&) {
            throw std::invalid_argument("Invalid number: [" + section + "] " + key + "=" + s);
        }
    }

    bool hasSection(const std::string& section) const {
        return data_.find(section) != data_.end();
    }

    bool hasKey(const std::string& section, const std::string& key) const {
        auto si = data_.find(section);
        if (si == data_.end()) return false;
        return si->second.find(key) != si->second.end();
    }

private:
    std::map<std::string, std::map<std::string, std::string>> data_;

    static std::string trim(const std::string& s) {
        if (s.empty()) return s;
        size_t l = 0, r = s.size();
        while (l < r && std::isspace(static_cast<unsigned char>(s[l]))) ++l;
        while (r > l && std::isspace(static_cast<unsigned char>(s[r - 1]))) --r;
        return s.substr(l, r - l);
    }
};
